#include <Arduino.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include "esp_task_wdt.h"
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// CONFIGURATION
#define STATUS_PIN 2
#define SENSOR_PIN 4

const char CORRECT_PIN[] = "1234";

const unsigned long UPTIME_INTERVAL = 1000;
const unsigned long LOCKOUT_DURATION = 30000;
const unsigned long ALARM_DURATION = 10000;
const unsigned long SENSOR_DEBOUNCE = 50;

const uint8_t MAX_PIN_ATTEMPTS = 3;
const uint8_t EVENT_QUEUE_SIZE = 8;
const uint8_t HISTORY_SIZE = 10;
const uint8_t INPUT_BUFFER_SIZE = 32;

// FINITE STATE MACHINE
enum SystemState {
    DISARMED,
    ARMED,
    ALARM_TRIGGERED
};

SystemState currentState = DISARMED;

// STATISTICS COUNTERS
uint32_t totalIntrusionEvents = 0;
uint32_t totalAlarmActivations = 0;
uint32_t totalFailedPinAttempts = 0;

// NON-VOLATILE STORAGE
Preferences preferences;
bool nvsReady = false;

// ALARM TIMER
unsigned long alarmStartTime = 0;
bool alarmWaitingForSensorClear = false;

// INTRUSION SENSOR
bool lastSensorReading = HIGH;
bool stableSensorState = HIGH;
unsigned long lastDebounceTime = 0;

// FREERTOS SENSOR QUEUE
QueueHandle_t sensorQueue = nullptr;

// EVENT SYSTEM
struct SystemEvent {
    SystemState state;
    unsigned long timestamp;
    bool previousSession;
};

struct StoredSystemEvent {
    uint8_t state;
    uint32_t timestamp;
};

struct PersistentEventHistory {
    uint8_t historyIndex;
    uint8_t historyCount;
    StoredSystemEvent events[HISTORY_SIZE];
};

SystemEvent eventQueue[EVENT_QUEUE_SIZE];

uint8_t queueHead = 0;
uint8_t queueTail = 0;
uint8_t queueCount = 0;

SystemEvent eventHistory[HISTORY_SIZE];

uint8_t historyIndex = 0;
uint8_t historyCount = 0;

// SERIAL INPUT
char inputBuffer[INPUT_BUFFER_SIZE];
uint8_t inputIndex = 0;
bool inputOverflow = false;

// PIN AUTHENTICATION
uint8_t failedPinAttempts = 0;
bool systemLocked = false;
unsigned long lockoutStartTime = 0;

// TIMING
unsigned long lastUptimePrint = 0;

// WATCHDOG
const uint32_t WATCHDOG_TIMEOUT_MS = 10000;
bool watchdogReady = false;

// BLUETOOTH LOW ENERGY
const char BLE_DEVICE_NAME[] = "ESP32_SECURITY_SYSTEM";

const char BLE_SERVICE_UUID[] =
    "12345678-1234-1234-1234-1234567890AB";

const char BLE_COMMAND_UUID[] =
    "12345678-1234-1234-1234-1234567890AC";

const char BLE_RESPONSE_UUID[] =
    "12345678-1234-1234-1234-1234567890AD";

const uint16_t BLE_RESPONSE_BUFFER_SIZE = 1024;
const uint16_t BLE_MAX_NOTIFICATION_SIZE = 180;

NimBLECharacteristic* bleResponseCharacteristic = nullptr;

bool bleConnected = false;

char bleCommandBuffer[INPUT_BUFFER_SIZE];
bool bleCommandPending = false;

char bleResponseBuffer[BLE_RESPONSE_BUFFER_SIZE];
uint16_t bleResponseLength = 0;

portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;

// SERIAL AND BLE OUTPUT
class DualOutput : public Print {

public:

    size_t write(uint8_t character) override {

        Serial.write(character);

        if (bleConnected &&
            bleResponseLength < BLE_RESPONSE_BUFFER_SIZE) {

            bleResponseBuffer[bleResponseLength++] = character;
        }

        return 1;
    }
};

DualOutput systemOutput;

// FUNCTION DECLARATIONS
void processSerialInput();
void processCommand(char* commandLine);

void printHelp();
void printStatus();
void printEventHistory();
void printUptime();

bool authenticatePIN(const char* enteredPIN);
bool isValidPINFormat(const char* pin);
bool isLockoutActive();

bool transitionTo(SystemState newState);
void updateGPIO();

void processAlarmTimer();
void processIntrusionSensor(bool reading);

void sensorTask(void* parameter);

bool enqueueEvent(SystemState state);
bool dequeueEvent(SystemEvent& event);

void processPendingEvents();
void addToHistory(const SystemEvent& event);

void printStateName(SystemState state);
void printTimestamp(unsigned long timestamp);

char* getNextToken(char*& cursor);
void resetStatistics();

void setupWatchdog();

void setupBLE();
void processBLECommand();
void flushBLEResponse();

void setupNVS();
void loadStatistics();
bool saveStatistics();

void loadEventHistory();
bool saveEventHistory();

// NVS INITIALIZATION
void setupNVS() {

    if (!preferences.begin("security", false)) {

        systemOutput.println("NVS initialization failed!");
        nvsReady = false;

        return;
    }

    nvsReady = true;

    loadStatistics();
    loadEventHistory();

    systemOutput.println("NVS initialized!");
    systemOutput.println("Statistics restored from flash memory.");
    systemOutput.println("Event history restored from flash memory.");
}

// LOAD STATISTICS
void loadStatistics() {

    totalIntrusionEvents =
        preferences.getUInt("intrusions", 0);

    totalAlarmActivations =
        preferences.getUInt("alarms", 0);

    totalFailedPinAttempts =
        preferences.getUInt("failedPins", 0);
}

// SAVE STATISTICS
bool saveStatistics() {

    if (!nvsReady) {
        return false;
    }

    size_t result1 =
        preferences.putUInt("intrusions", totalIntrusionEvents);

    size_t result2 =
        preferences.putUInt("alarms", totalAlarmActivations);

    size_t result3 =
        preferences.putUInt("failedPins", totalFailedPinAttempts);

    return result1 > 0 && result2 > 0 && result3 > 0;
}

// LOAD EVENT HISTORY FROM NVS
void loadEventHistory() {

    if (!nvsReady) {
        return;
    }

    size_t storedSize =
        preferences.getBytesLength("history");

    if (storedSize != sizeof(PersistentEventHistory)) {

        historyIndex = 0;
        historyCount = 0;

        return;
    }

    PersistentEventHistory storedHistory = {};

    size_t bytesRead = preferences.getBytes(
        "history",
        &storedHistory,
        sizeof(storedHistory)
    );

    if (bytesRead != sizeof(PersistentEventHistory)) {

        historyIndex = 0;
        historyCount = 0;

        return;
    }

    if (storedHistory.historyIndex >= HISTORY_SIZE ||
        storedHistory.historyCount > HISTORY_SIZE) {

        historyIndex = 0;
        historyCount = 0;

        return;
    }

    for (uint8_t i = 0; i < HISTORY_SIZE; i++) {

        if (storedHistory.events[i].state > ALARM_TRIGGERED) {

            historyIndex = 0;
            historyCount = 0;

            return;
        }
    }

    historyIndex = storedHistory.historyIndex;
    historyCount = storedHistory.historyCount;

    for (uint8_t i = 0; i < HISTORY_SIZE; i++) {

        eventHistory[i].state =
            (SystemState)storedHistory.events[i].state;

        eventHistory[i].timestamp =
            storedHistory.events[i].timestamp;

        eventHistory[i].previousSession = true;
    }
}


// SAVE EVENT HISTORY TO NVS
bool saveEventHistory() {

    if (!nvsReady) {
        return false;
    }

    PersistentEventHistory storedHistory = {};

    storedHistory.historyIndex = historyIndex;
    storedHistory.historyCount = historyCount;

    for (uint8_t i = 0; i < HISTORY_SIZE; i++) {

        storedHistory.events[i].state =
            (uint8_t)eventHistory[i].state;

        storedHistory.events[i].timestamp =
            (uint32_t)eventHistory[i].timestamp;
    }

    size_t bytesWritten = preferences.putBytes(
        "history",
        &storedHistory,
        sizeof(storedHistory)
    );

    return bytesWritten == sizeof(storedHistory);
}

// WATCHDOG SETUP
void setupWatchdog() {

    esp_task_wdt_config_t watchdogConfig = {};

    watchdogConfig.timeout_ms = WATCHDOG_TIMEOUT_MS;

    // Watchdog monitors the Arduino loop task.
    watchdogConfig.idle_core_mask = 0;

    // Reset ESP32 if the watchdog timeout occurs.
    watchdogConfig.trigger_panic = true;

    esp_err_t result = esp_task_wdt_init(&watchdogConfig);

    if (result == ESP_ERR_INVALID_STATE) {

        // TWDT is already initialized by ESP-IDF.
        // Reconfigure it with our timeout.
        result = esp_task_wdt_reconfigure(&watchdogConfig);
    }

    if (result != ESP_OK) {

       systemOutput.print("Watchdog configuration failed. Error: ");
       systemOutput.println((int)result);

        watchdogReady = false;

        return;
    }

    // Subscribe the current task (Arduino loopTask).
    result = esp_task_wdt_add(NULL);

    if (result == ESP_ERR_INVALID_STATE) {

        // The current task is already subscribed.
        watchdogReady = true;

    } else if (result == ESP_OK) {

        watchdogReady = true;

    } else {

       systemOutput.print("Watchdog subscription failed. Error: ");
       systemOutput.println((int)result);

        watchdogReady = false;

        return;
    }

   systemOutput.println("Task Watchdog: ACTIVE");
   systemOutput.println("Watchdog timeout: 10 seconds");
}

// SETUP
void setup() {

    Serial.begin(115200);

    setupNVS();

    setupWatchdog();

    setupBLE();

    pinMode(STATUS_PIN, OUTPUT);
    pinMode(SENSOR_PIN, INPUT_PULLUP);

    // Initialize sensor state before starting the FreeRTOS task.
    lastSensorReading = digitalRead(SENSOR_PIN);
    stableSensorState = lastSensorReading;
    lastDebounceTime = millis();

    // Create a queue that stores the latest sensor reading.
    sensorQueue = xQueueCreate(1, sizeof(bool));

    if (sensorQueue == nullptr) {

        systemOutput.println("Sensor queue creation FAILED!");

    } else {

        // Seed the queue with the initial sensor reading.
        xQueueOverwrite(sensorQueue, &lastSensorReading);

        // Create FreeRTOS sensor task.
        BaseType_t sensorTaskCreated = xTaskCreatePinnedToCore(
            sensorTask,
            "SensorTask",
            4096,
            nullptr,
            2,
            nullptr,
            1
        );

        if (sensorTaskCreated == pdPASS) {
            systemOutput.println("Sensor queue: READY");
            systemOutput.println("FreeRTOS SensorTask: STARTED");
        } else {
            systemOutput.println("FreeRTOS SensorTask: FAILED");
        }
    }

    currentState = DISARMED;

    updateGPIO();

    lastUptimePrint = millis();

   systemOutput.println();
   systemOutput.println("==============================");
   systemOutput.println("   ESP32 SECURITY SYSTEM");
   systemOutput.println("==============================");

   systemOutput.println("System initialized!");

   systemOutput.println("Intrusion sensor: GPIO4");
   systemOutput.println("Sensor status: READY");

    printHelp();

   systemOutput.println("Current system state: DISARMED");
   systemOutput.println("GPIO2 output: LOW");
   systemOutput.println();
}

// MAIN LOOP
void loop() {

    processSerialInput();

    processBLECommand();

    // Process the latest sensor reading from the FreeRTOS queue.
    bool sensorReading;

    if (sensorQueue != nullptr &&
        xQueueReceive(sensorQueue, &sensorReading, 0) == pdPASS) {

        processIntrusionSensor(sensorReading);
    }

    processAlarmTimer();

    processPendingEvents();

    unsigned long currentTime = millis();

    if (currentTime - lastUptimePrint >= UPTIME_INTERVAL) {

        lastUptimePrint = currentTime;

        printUptime();
    }

    flushBLEResponse();

    // Feed the watchdog while the loop is running normally.
    if (watchdogReady) {
        esp_task_wdt_reset();
    }
}

// SERIAL INPUT
void processSerialInput() {

    while (Serial.available() > 0) {

        char incomingChar = Serial.read();

        if (incomingChar == '\r') {
            continue;
        }

        if (incomingChar == '\n') {

            if (inputOverflow) {

               systemOutput.println("Error: command is too long!");

            } else if (inputIndex > 0) {

                inputBuffer[inputIndex] = '\0';

                processCommand(inputBuffer);
            }

            inputIndex = 0;
            inputOverflow = false;

            continue;
        }

        if (incomingChar == '\b' || incomingChar == 127) {

            if (inputIndex > 0) {
                inputIndex--;
            }

            continue;
        }

        if (incomingChar >= 32 && incomingChar <= 126) {

            if (inputIndex < INPUT_BUFFER_SIZE - 1) {

                inputBuffer[inputIndex++] = incomingChar;

            } else {

                inputOverflow = true;
            }
        }
    }
}
// COMMAND PROCESSING
void processCommand(char* commandLine) {

    char* cursor = commandLine;

    char* command = getNextToken(cursor);
    char* argument = getNextToken(cursor);
    char* thirdArgument = getNextToken(cursor);
    char* fourthArgument = getNextToken(cursor);

    if (command == nullptr) {
        return;
    }

    // Commands and keywords are case-insensitive.
    for (uint8_t i = 0; command[i] != '\0'; i++) {
        command[i] = toupper((unsigned char)command[i]);
    }

    if (argument != nullptr) {
        for (uint8_t i = 0; argument[i] != '\0'; i++) {
            argument[i] = toupper((unsigned char)argument[i]);
        }
    }

    // HELP
    if (strcmp(command, "HELP") == 0) {

        if (argument != nullptr) {
           systemOutput.println("Usage: HELP");
            return;
        }

        printHelp();
        return;
    }

    // STATUS
    if (strcmp(command, "STATUS") == 0) {

        if (argument != nullptr) {
           systemOutput.println("Usage: STATUS");
            return;
        }

        printStatus();
        return;
    }

    // LOG
    if (strcmp(command, "LOG") == 0) {

        if (argument != nullptr) {
           systemOutput.println("Usage: LOG");
            return;
        }

        printEventHistory();
        return;
    }

    // TRIGGER
    if (strcmp(command, "TRIGGER") == 0) {

        if (argument != nullptr) {
           systemOutput.println("Usage: TRIGGER");
            return;
        }

        if (currentState == DISARMED) {

           systemOutput.println(
                "Cannot trigger alarm: system is DISARMED!"
            );

            return;
        }

        if (currentState == ALARM_TRIGGERED) {

           systemOutput.println("Alarm is already triggered!");

            return;
        }

       systemOutput.println("Simulated intrusion detected!");

        totalIntrusionEvents++;
        saveStatistics();

        transitionTo(ALARM_TRIGGERED);

        return;
    }

    // RESET STATS
    if (strcmp(command, "RESET") == 0) {

        if (argument == nullptr ||
            strcmp(argument, "STATS") != 0 ||
            thirdArgument == nullptr ||
            fourthArgument != nullptr) {

           systemOutput.println("Usage: RESET STATS <PIN>");
            return;
        }

        if (isLockoutActive()) {

            unsigned long elapsed = millis() - lockoutStartTime;

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

           systemOutput.print("System locked. Try again in ");
           systemOutput.print(remaining);
           systemOutput.println(" seconds.");

            return;
        }

        if (!authenticatePIN(thirdArgument)) {
            return;
        }

        resetStatistics();

        return;
    }

    // ARM / DISARM
    if (strcmp(command, "ARM") == 0 ||
        strcmp(command, "DISARM") == 0) {

        if (argument == nullptr ||
            thirdArgument != nullptr ||
            fourthArgument != nullptr) {

           systemOutput.println("Authentication required!");
           systemOutput.println("Usage: ARM <PIN> or DISARM <PIN>");

            return;
        }

        if (isLockoutActive()) {

            unsigned long elapsed = millis() - lockoutStartTime;

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

           systemOutput.print("System locked. Try again in ");
           systemOutput.print(remaining);
           systemOutput.println(" seconds.");

            return;
        }

        if (!authenticatePIN(argument)) {
            return;
        }

        if (strcmp(command, "ARM") == 0) {

            if (transitionTo(ARMED) &&
                stableSensorState == LOW) {

               systemOutput.println("Warning: intrusion sensor is ACTIVE!");
               systemOutput.println("Physical intrusion detected on GPIO4!");

                totalIntrusionEvents++;
                saveStatistics();

                transitionTo(ALARM_TRIGGERED);
            }

        } else {

            transitionTo(DISARMED);
        }

        return;
    }

   systemOutput.println("Unknown command! Type HELP for available commands.");
}

// TOKEN PARSER
char* getNextToken(char*& cursor) {

    while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
        cursor++;
    }

    if (*cursor == '\0') {
        return nullptr;
    }

    char* token = cursor;

    while (*cursor != '\0' && !isspace((unsigned char)*cursor)) {
        cursor++;
    }

    if (*cursor != '\0') {
        *cursor = '\0';
        cursor++;
    }

    return token;
}

// BLE SERVER CALLBACKS
class SecurityBLEServerCallbacks : public NimBLEServerCallbacks {

    void onConnect(
        NimBLEServer* server,
        NimBLEConnInfo& connInfo
    ) override {

        bleConnected = true;

        systemOutput.println();
        systemOutput.println("BLE client connected!");
    }

    void onDisconnect(
        NimBLEServer* server,
        NimBLEConnInfo& connInfo,
        int reason
    ) override {

        bleConnected = false;

        systemOutput.println();
        systemOutput.println("BLE client disconnected!");

        NimBLEDevice::startAdvertising();
    }
};


// BLE COMMAND CALLBACKS
class BLECommandCallbacks : public NimBLECharacteristicCallbacks {

    void onWrite(
        NimBLECharacteristic* characteristic,
        NimBLEConnInfo& connInfo
    ) override {

        std::string value = characteristic->getValue();

        if (value.empty() ||
            value.length() >= INPUT_BUFFER_SIZE) {
            return;
        }

        portENTER_CRITICAL(&bleMux);

        if (!bleCommandPending) {

            memcpy(
                bleCommandBuffer,
                value.data(),
                value.length()
            );

            bleCommandBuffer[value.length()] = '\0';

            bleCommandPending = true;
        }

        portEXIT_CRITICAL(&bleMux);
    }
};

// BLE INITIALIZATION
void setupBLE() {

    NimBLEDevice::init(BLE_DEVICE_NAME);

    NimBLEServer* server = NimBLEDevice::createServer();

    server->setCallbacks(new SecurityBLEServerCallbacks());

    NimBLEService* service =
        server->createService(BLE_SERVICE_UUID);

    // Command characteristic: Android writes commands here.
    NimBLECharacteristic* commandCharacteristic =
        service->createCharacteristic(
            BLE_COMMAND_UUID,
            NIMBLE_PROPERTY::WRITE |
            NIMBLE_PROPERTY::WRITE_NR
        );

    commandCharacteristic->setCallbacks(
        new BLECommandCallbacks()
    );

    // Response characteristic: ESP32 sends notifications here.
    bleResponseCharacteristic =
        service->createCharacteristic(
            BLE_RESPONSE_UUID,
            NIMBLE_PROPERTY::READ |
            NIMBLE_PROPERTY::NOTIFY
        );

    bleResponseCharacteristic->setValue(
        "ESP32 Security System ready"
    );

    NimBLEAdvertising* advertising =
        NimBLEDevice::getAdvertising();

    advertising->addServiceUUID(BLE_SERVICE_UUID);

    advertising->start();

    systemOutput.println("BLE initialized!");
    systemOutput.println("BLE device name: ESP32_SECURITY_SYSTEM");
    systemOutput.println("BLE advertising started!");
}

// BLE COMMAND PROCESSING
void processBLECommand() {

    char command[INPUT_BUFFER_SIZE];

    bool commandAvailable = false;

    portENTER_CRITICAL(&bleMux);

    if (bleCommandPending) {

        strncpy(
            command,
            bleCommandBuffer,
            INPUT_BUFFER_SIZE
        );

        command[INPUT_BUFFER_SIZE - 1] = '\0';

        bleCommandPending = false;

        commandAvailable = true;
    }

    portEXIT_CRITICAL(&bleMux);

    if (commandAvailable) {

        systemOutput.println();
        systemOutput.println("BLE command received:");

        processCommand(command);
    }
}


// BLE RESPONSE NOTIFICATIONS
void flushBLEResponse() {

    if (bleResponseLength == 0) {
        return;
    }

    if (!bleConnected ||
        bleResponseCharacteristic == nullptr) {

        bleResponseLength = 0;
        return;
    }

    uint16_t offset = 0;

    while (offset < bleResponseLength) {

        uint16_t chunkSize =
            bleResponseLength - offset;

        if (chunkSize > BLE_MAX_NOTIFICATION_SIZE) {
            chunkSize = BLE_MAX_NOTIFICATION_SIZE;
        }

        bleResponseCharacteristic->setValue(
            (uint8_t*)(bleResponseBuffer + offset),
            chunkSize
        );

        bleResponseCharacteristic->notify();

        offset += chunkSize;

        delay(10);
    }

    bleResponseLength = 0;
}



// PIN AUTHENTICATION
bool authenticatePIN(const char* enteredPIN) {

    if (!isValidPINFormat(enteredPIN)) {

       systemOutput.println(
            "Invalid PIN format. PIN must contain exactly 4 digits."
        );

        return false;
    }

    if (strcmp(enteredPIN, CORRECT_PIN) == 0) {

        failedPinAttempts = 0;

       systemOutput.println("PIN accepted.");

        return true;
    }

    failedPinAttempts++;
    totalFailedPinAttempts++;
    saveStatistics();

   systemOutput.println("Incorrect PIN!");

    if (failedPinAttempts >= MAX_PIN_ATTEMPTS) {

        systemLocked = true;

        lockoutStartTime = millis();

        failedPinAttempts = 0;

       systemOutput.println("Too many incorrect PIN attempts!");
       systemOutput.println("System locked for 30 seconds.");

    } else {

       systemOutput.print("Attempts remaining: ");
       systemOutput.println(MAX_PIN_ATTEMPTS - failedPinAttempts);
    }

    return false;
}

// PIN FORMAT VALIDATION
bool isValidPINFormat(const char* pin) {

    if (strlen(pin) != 4) {
        return false;
    }

    for (uint8_t i = 0; i < 4; i++) {

        if (!isdigit((unsigned char)pin[i])) {
            return false;
        }
    }

    return true;
}

// LOCKOUT MANAGEMENT
bool isLockoutActive() {

    if (!systemLocked) {
        return false;
    }

    unsigned long elapsed = millis() - lockoutStartTime;

    if (elapsed >= LOCKOUT_DURATION) {

        systemLocked = false;
        failedPinAttempts = 0;

       systemOutput.println(
            "PIN lockout expired. Commands enabled again."
        );

        return false;
    }

    return true;
}
// RESET STATISTICS
void resetStatistics() {

    totalIntrusionEvents = 0;
    totalAlarmActivations = 0;
    totalFailedPinAttempts = 0;

    saveStatistics();

    systemOutput.println();
    systemOutput.println("System statistics successfully reset!");

    systemOutput.println("Total intrusion events: 0");
    systemOutput.println("Total alarm activations: 0");
    systemOutput.println("Total failed PIN attempts: 0");

    systemOutput.println();
}

// FINITE STATE MACHINE
bool transitionTo(SystemState newState) {

    if (newState == currentState) {

       systemOutput.print("System already ");
        printStateName(currentState);
       systemOutput.println("!");

        return false;
    }

    bool transitionAllowed = false;

    switch (currentState) {

        case DISARMED:

            if (newState == ARMED) {
                transitionAllowed = true;
            }

            break;

        case ARMED:

            if (newState == DISARMED ||
                newState == ALARM_TRIGGERED) {

                transitionAllowed = true;
            }

            break;

        case ALARM_TRIGGERED:

            if (newState == DISARMED ||
                newState == ARMED) {

                transitionAllowed = true;
            }

            break;
    }

    if (!transitionAllowed) {

       systemOutput.println("Error: invalid state transition!");

        return false;
    }

    currentState = newState;

    if (newState == ALARM_TRIGGERED) {

        alarmStartTime = millis();

        alarmWaitingForSensorClear = false;

        totalAlarmActivations++;
        saveStatistics();

       systemOutput.println("Alarm activated!");
       systemOutput.println(
            "Alarm will reset automatically after 10 seconds."
        );
    }

    updateGPIO();

    enqueueEvent(currentState);

    return true;
}

// ALARM TIMER
void processAlarmTimer() {

    if (currentState != ALARM_TRIGGERED) {
        return;
    }

    unsigned long elapsed = millis() - alarmStartTime;

    if (elapsed < ALARM_DURATION) {
        return;
    }

    if (stableSensorState == LOW) {

        if (!alarmWaitingForSensorClear) {

           systemOutput.println();
           systemOutput.println("Alarm duration expired!");
           systemOutput.println(
                "Intrusion sensor is still ACTIVE!"
            );
           systemOutput.println(
                "Alarm remains active until the sensor is cleared."
            );

            alarmWaitingForSensorClear = true;
        }

        return;
    }

   systemOutput.println();
   systemOutput.println("Alarm duration expired!");
   systemOutput.println("Intrusion sensor is INACTIVE.");
   systemOutput.println("Automatically returning to ARMED state.");

    transitionTo(ARMED);
}

// GPIO CONTROL
void updateGPIO() {

    if (currentState == DISARMED) {

        digitalWrite(STATUS_PIN, LOW);

    } else {

        digitalWrite(STATUS_PIN, HIGH);
    }
}

// INTRUSION SENSOR
void processIntrusionSensor(bool reading) {

    if (reading != lastSensorReading) {

        lastDebounceTime = millis();

        lastSensorReading = reading;
    }

    if (millis() - lastDebounceTime >= SENSOR_DEBOUNCE) {

        if (reading != stableSensorState) {

            stableSensorState = reading;

            if (stableSensorState == LOW) {

                if (currentState == ARMED) {

                   systemOutput.println();
                   systemOutput.println(
                        "Physical intrusion detected on GPIO4!"
                    );

                    totalIntrusionEvents++;
                    saveStatistics();

                    transitionTo(ALARM_TRIGGERED);
                }
            }
        }
    }
}

// FREERTOS SENSOR TASK
void sensorTask(void* parameter) {

    while (true) {

        bool reading = digitalRead(SENSOR_PIN);

        if (sensorQueue != nullptr) {
            xQueueOverwrite(sensorQueue, &reading);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// EVENT QUEUE
bool enqueueEvent(SystemState state) {

    if (queueCount >= EVENT_QUEUE_SIZE) {

       systemOutput.println("Error: event queue is full!");

        return false;
    }

    eventQueue[queueTail].state = state;
    eventQueue[queueTail].timestamp = millis() / 1000;

    queueTail = (queueTail + 1) % EVENT_QUEUE_SIZE;

    queueCount++;

    return true;
}

bool dequeueEvent(SystemEvent& event) {

    if (queueCount == 0) {
        return false;
    }

    event = eventQueue[queueHead];

    queueHead = (queueHead + 1) % EVENT_QUEUE_SIZE;

    queueCount--;

    return true;
}

// EVENT PROCESSING
void processPendingEvents() {

    SystemEvent event;

    while (dequeueEvent(event)) {

        addToHistory(event);

       systemOutput.print("[");
        printTimestamp(event.timestamp);
       systemOutput.print("] STATE CHANGED: ");

        printStateName(event.state);

       systemOutput.println();
    }
}

// EVENT HISTORY
void addToHistory(const SystemEvent& event) {

    eventHistory[historyIndex] = event;

    eventHistory[historyIndex].previousSession = false;

    historyIndex = (historyIndex + 1) % HISTORY_SIZE;

    if (historyCount < HISTORY_SIZE) {
        historyCount++;
    }

    saveEventHistory();
}

void printEventHistory() {

    systemOutput.println();
    systemOutput.println("========== EVENT HISTORY ==========");

    if (historyCount == 0) {

        systemOutput.println("No events recorded.");

    } else {

        uint8_t oldestIndex =
            (historyIndex + HISTORY_SIZE - historyCount) % HISTORY_SIZE;

        for (uint8_t i = 0; i < historyCount; i++) {

            uint8_t index =
                (oldestIndex + i) % HISTORY_SIZE;

            systemOutput.print("[");

            if (eventHistory[index].previousSession) {
                systemOutput.print("SAVED SESSION, ");
            } else {
                systemOutput.print("CURRENT SESSION, ");
            }

            printTimestamp(eventHistory[index].timestamp);

            systemOutput.print("] STATE CHANGED: ");

            printStateName(eventHistory[index].state);

            systemOutput.println();
        }
    }

    systemOutput.println("===================================");
    systemOutput.println();
}

// STATE NAME
void printStateName(SystemState state) {

    switch (state) {

        case DISARMED:
           systemOutput.print("DISARMED");
            break;

        case ARMED:
           systemOutput.print("ARMED");
            break;

        case ALARM_TRIGGERED:
           systemOutput.print("ALARM_TRIGGERED");
            break;

        default:
           systemOutput.print("UNKNOWN");
            break;
    }
}

// SYSTEM STATUS
void printStatus() {

   systemOutput.println();
   systemOutput.println("========== SYSTEM STATUS ==========");

   systemOutput.print("System state: ");
    printStateName(currentState);
   systemOutput.println();

   systemOutput.print("GPIO2 output: ");

    if (digitalRead(STATUS_PIN) == HIGH) {
       systemOutput.println("HIGH");
    } else {
       systemOutput.println("LOW");
    }

   systemOutput.print("GPIO4 sensor: ");

    if (digitalRead(SENSOR_PIN) == HIGH) {
       systemOutput.println("INACTIVE (HIGH)");
    } else {
       systemOutput.println("ACTIVE (LOW)");
    }

    if (currentState == ALARM_TRIGGERED) {

        unsigned long elapsed = millis() - alarmStartTime;

        unsigned long remaining = 0;

        if (elapsed < ALARM_DURATION) {
            remaining =
                (ALARM_DURATION - elapsed + 999) / 1000;
        }

       systemOutput.print("Alarm time remaining: ");
       systemOutput.print(remaining);
       systemOutput.println(" seconds");

        if (alarmWaitingForSensorClear ||
            stableSensorState == LOW) {

           systemOutput.println(
                "Alarm reset: WAITING FOR SENSOR CLEAR"
            );
        }
    }

   systemOutput.println();
   systemOutput.println("========== SYSTEM STATISTICS ==========");

   systemOutput.print("Total intrusion events: ");
   systemOutput.println((unsigned long)totalIntrusionEvents);

   systemOutput.print("Total alarm activations: ");
   systemOutput.println((unsigned long)totalAlarmActivations);

   systemOutput.print("Total failed PIN attempts: ");
   systemOutput.println((unsigned long)totalFailedPinAttempts);

   systemOutput.println("=======================================");

   systemOutput.println();

   systemOutput.print("Consecutive failed PIN attempts: ");
   systemOutput.println(failedPinAttempts);

    if (systemLocked) {

        unsigned long elapsed = millis() - lockoutStartTime;

        if (elapsed >= LOCKOUT_DURATION) {

           systemOutput.println("PIN lockout: INACTIVE");

        } else {

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

           systemOutput.print("PIN lockout: ACTIVE (");
           systemOutput.print(remaining);
           systemOutput.println(" seconds remaining)");
        }

    } else {

       systemOutput.println("PIN lockout: INACTIVE");
    }

   systemOutput.println("===================================");
   systemOutput.println();
}

// HELP
void printHelp() {

   systemOutput.println();
   systemOutput.println("========== AVAILABLE COMMANDS ==========");

   systemOutput.println("ARM <PIN>         - Activate the security system");
   systemOutput.println("DISARM <PIN>      - Deactivate the security system");
   systemOutput.println("TRIGGER           - Simulate an intrusion event");
   systemOutput.println("STATUS            - Display current system status");
   systemOutput.println("LOG               - Display event history");
   systemOutput.println("RESET STATS <PIN> - Reset system statistics");
   systemOutput.println("HELP              - Display available commands");

   systemOutput.println("========================================");
   systemOutput.println();
}

// UPTIME
void printUptime() {

    unsigned long uptimeSeconds = millis() / 1000;

    unsigned long hours = uptimeSeconds / 3600;
    unsigned long minutes = (uptimeSeconds % 3600) / 60;
    unsigned long seconds = uptimeSeconds % 60;

   systemOutput.print("Uptime: ");

    if (hours < 10)systemOutput.print("0");
   systemOutput.print(hours);

   systemOutput.print(":");

    if (minutes < 10)systemOutput.print("0");
   systemOutput.print(minutes);

   systemOutput.print(":");

    if (seconds < 10)systemOutput.print("0");
   systemOutput.println(seconds);
}

// TIMESTAMP
void printTimestamp(unsigned long timestamp) {

    unsigned long hours = timestamp / 3600;
    unsigned long minutes = (timestamp % 3600) / 60;
    unsigned long seconds = timestamp % 60;

    if (hours < 10)systemOutput.print("0");
   systemOutput.print(hours);

   systemOutput.print(":");

    if (minutes < 10)systemOutput.print("0");
   systemOutput.print(minutes);

   systemOutput.print(":");

    if (seconds < 10)systemOutput.print("0");
   systemOutput.print(seconds);
}