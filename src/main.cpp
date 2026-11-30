#include <Arduino.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include "esp_task_wdt.h"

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

// ALARM TIMER
unsigned long alarmStartTime = 0;
bool alarmWaitingForSensorClear = false;

// INTRUSION SENSOR
bool lastSensorReading = HIGH;
bool stableSensorState = HIGH;
unsigned long lastDebounceTime = 0;

// EVENT SYSTEM
struct SystemEvent {
    SystemState state;
    unsigned long timestamp;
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
void processIntrusionSensor();

bool enqueueEvent(SystemState state);
bool dequeueEvent(SystemEvent& event);

void processPendingEvents();
void addToHistory(const SystemEvent& event);

void printStateName(SystemState state);
void printTimestamp(unsigned long timestamp);

char* getNextToken(char*& cursor);
void resetStatistics();

void setupWatchdog();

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

        Serial.print("Watchdog configuration failed. Error: ");
        Serial.println((int)result);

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

        Serial.print("Watchdog subscription failed. Error: ");
        Serial.println((int)result);

        watchdogReady = false;

        return;
    }

    Serial.println("Task Watchdog: ACTIVE");
    Serial.println("Watchdog timeout: 10 seconds");
}

// SETUP
void setup() {

    Serial.begin(115200);

    setupWatchdog();

    pinMode(STATUS_PIN, OUTPUT);
    pinMode(SENSOR_PIN, INPUT_PULLUP);

    lastSensorReading = digitalRead(SENSOR_PIN);
    stableSensorState = lastSensorReading;
    lastDebounceTime = millis();

    currentState = DISARMED;

    updateGPIO();

    lastUptimePrint = millis();

    Serial.println();
    Serial.println("==============================");
    Serial.println("   ESP32 SECURITY SYSTEM");
    Serial.println("==============================");

    Serial.println("System initialized!");

    Serial.println("Intrusion sensor: GPIO4");
    Serial.println("Sensor status: READY");

    printHelp();

    Serial.println("Current system state: DISARMED");
    Serial.println("GPIO2 output: LOW");
    Serial.println();
}

// MAIN LOOP
void loop() {

    processSerialInput();

    processIntrusionSensor();

    processAlarmTimer();

    processPendingEvents();

    unsigned long currentTime = millis();

    if (currentTime - lastUptimePrint >= UPTIME_INTERVAL) {

        lastUptimePrint = currentTime;

        printUptime();
    }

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

                Serial.println("Error: command is too long!");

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
            Serial.println("Usage: HELP");
            return;
        }

        printHelp();
        return;
    }

    // STATUS
    if (strcmp(command, "STATUS") == 0) {

        if (argument != nullptr) {
            Serial.println("Usage: STATUS");
            return;
        }

        printStatus();
        return;
    }

    // LOG
    if (strcmp(command, "LOG") == 0) {

        if (argument != nullptr) {
            Serial.println("Usage: LOG");
            return;
        }

        printEventHistory();
        return;
    }

    // TRIGGER
    if (strcmp(command, "TRIGGER") == 0) {

        if (argument != nullptr) {
            Serial.println("Usage: TRIGGER");
            return;
        }

        if (currentState == DISARMED) {

            Serial.println(
                "Cannot trigger alarm: system is DISARMED!"
            );

            return;
        }

        if (currentState == ALARM_TRIGGERED) {

            Serial.println("Alarm is already triggered!");

            return;
        }

        Serial.println("Simulated intrusion detected!");

        totalIntrusionEvents++;

        transitionTo(ALARM_TRIGGERED);

        return;
    }

    // RESET STATS
    if (strcmp(command, "RESET") == 0) {

        if (argument == nullptr ||
            strcmp(argument, "STATS") != 0 ||
            thirdArgument == nullptr ||
            fourthArgument != nullptr) {

            Serial.println("Usage: RESET STATS <PIN>");
            return;
        }

        if (isLockoutActive()) {

            unsigned long elapsed = millis() - lockoutStartTime;

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

            Serial.print("System locked. Try again in ");
            Serial.print(remaining);
            Serial.println(" seconds.");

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

            Serial.println("Authentication required!");
            Serial.println("Usage: ARM <PIN> or DISARM <PIN>");

            return;
        }

        if (isLockoutActive()) {

            unsigned long elapsed = millis() - lockoutStartTime;

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

            Serial.print("System locked. Try again in ");
            Serial.print(remaining);
            Serial.println(" seconds.");

            return;
        }

        if (!authenticatePIN(argument)) {
            return;
        }

        if (strcmp(command, "ARM") == 0) {

            if (transitionTo(ARMED) &&
                stableSensorState == LOW) {

                Serial.println("Warning: intrusion sensor is ACTIVE!");
                Serial.println("Physical intrusion detected on GPIO4!");

                totalIntrusionEvents++;

                transitionTo(ALARM_TRIGGERED);
            }

        } else {

            transitionTo(DISARMED);
        }

        return;
    }

    Serial.println("Unknown command! Type HELP for available commands.");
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

// PIN AUTHENTICATION
bool authenticatePIN(const char* enteredPIN) {

    if (!isValidPINFormat(enteredPIN)) {

        Serial.println(
            "Invalid PIN format. PIN must contain exactly 4 digits."
        );

        return false;
    }

    if (strcmp(enteredPIN, CORRECT_PIN) == 0) {

        failedPinAttempts = 0;

        Serial.println("PIN accepted.");

        return true;
    }

    failedPinAttempts++;
    totalFailedPinAttempts++;

    Serial.println("Incorrect PIN!");

    if (failedPinAttempts >= MAX_PIN_ATTEMPTS) {

        systemLocked = true;

        lockoutStartTime = millis();

        failedPinAttempts = 0;

        Serial.println("Too many incorrect PIN attempts!");
        Serial.println("System locked for 30 seconds.");

    } else {

        Serial.print("Attempts remaining: ");
        Serial.println(MAX_PIN_ATTEMPTS - failedPinAttempts);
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

        Serial.println(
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

    Serial.println();
    Serial.println("System statistics successfully reset!");

    Serial.println("Total intrusion events: 0");
    Serial.println("Total alarm activations: 0");
    Serial.println("Total failed PIN attempts: 0");

    Serial.println();
}

// FINITE STATE MACHINE
bool transitionTo(SystemState newState) {

    if (newState == currentState) {

        Serial.print("System already ");
        printStateName(currentState);
        Serial.println("!");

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

        Serial.println("Error: invalid state transition!");

        return false;
    }

    currentState = newState;

    if (newState == ALARM_TRIGGERED) {

        alarmStartTime = millis();

        alarmWaitingForSensorClear = false;

        totalAlarmActivations++;

        Serial.println("Alarm activated!");
        Serial.println(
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

            Serial.println();
            Serial.println("Alarm duration expired!");
            Serial.println(
                "Intrusion sensor is still ACTIVE!"
            );
            Serial.println(
                "Alarm remains active until the sensor is cleared."
            );

            alarmWaitingForSensorClear = true;
        }

        return;
    }

    Serial.println();
    Serial.println("Alarm duration expired!");
    Serial.println("Intrusion sensor is INACTIVE.");
    Serial.println("Automatically returning to ARMED state.");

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
void processIntrusionSensor() {

    bool reading = digitalRead(SENSOR_PIN);

    if (reading != lastSensorReading) {

        lastDebounceTime = millis();

        lastSensorReading = reading;
    }

    if (millis() - lastDebounceTime >= SENSOR_DEBOUNCE) {

        if (reading != stableSensorState) {

            stableSensorState = reading;

            if (stableSensorState == LOW) {

                if (currentState == ARMED) {

                    Serial.println();
                    Serial.println(
                        "Physical intrusion detected on GPIO4!"
                    );

                    totalIntrusionEvents++;

                    transitionTo(ALARM_TRIGGERED);
                }
            }
        }
    }
}

// EVENT QUEUE
bool enqueueEvent(SystemState state) {

    if (queueCount >= EVENT_QUEUE_SIZE) {

        Serial.println("Error: event queue is full!");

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

        Serial.print("[");
        printTimestamp(event.timestamp);
        Serial.print("] STATE CHANGED: ");

        printStateName(event.state);

        Serial.println();
    }
}

// EVENT HISTORY
void addToHistory(const SystemEvent& event) {

    eventHistory[historyIndex] = event;

    historyIndex = (historyIndex + 1) % HISTORY_SIZE;

    if (historyCount < HISTORY_SIZE) {
        historyCount++;
    }
}

void printEventHistory() {

    Serial.println();
    Serial.println("========== EVENT HISTORY ==========");

    if (historyCount == 0) {

        Serial.println("No events recorded.");

    } else {

        uint8_t oldestIndex =
            (historyIndex + HISTORY_SIZE - historyCount) % HISTORY_SIZE;

        for (uint8_t i = 0; i < historyCount; i++) {

            uint8_t index =
                (oldestIndex + i) % HISTORY_SIZE;

            Serial.print("[");
            printTimestamp(eventHistory[index].timestamp);
            Serial.print("] STATE CHANGED: ");

            printStateName(eventHistory[index].state);

            Serial.println();
        }
    }

    Serial.println("===================================");
    Serial.println();
}
// STATE NAME
void printStateName(SystemState state) {

    switch (state) {

        case DISARMED:
            Serial.print("DISARMED");
            break;

        case ARMED:
            Serial.print("ARMED");
            break;

        case ALARM_TRIGGERED:
            Serial.print("ALARM_TRIGGERED");
            break;

        default:
            Serial.print("UNKNOWN");
            break;
    }
}

// SYSTEM STATUS
void printStatus() {

    Serial.println();
    Serial.println("========== SYSTEM STATUS ==========");

    Serial.print("System state: ");
    printStateName(currentState);
    Serial.println();

    Serial.print("GPIO2 output: ");

    if (digitalRead(STATUS_PIN) == HIGH) {
        Serial.println("HIGH");
    } else {
        Serial.println("LOW");
    }

    Serial.print("GPIO4 sensor: ");

    if (digitalRead(SENSOR_PIN) == HIGH) {
        Serial.println("INACTIVE (HIGH)");
    } else {
        Serial.println("ACTIVE (LOW)");
    }

    if (currentState == ALARM_TRIGGERED) {

        unsigned long elapsed = millis() - alarmStartTime;

        unsigned long remaining = 0;

        if (elapsed < ALARM_DURATION) {
            remaining =
                (ALARM_DURATION - elapsed + 999) / 1000;
        }

        Serial.print("Alarm time remaining: ");
        Serial.print(remaining);
        Serial.println(" seconds");

        if (alarmWaitingForSensorClear ||
            stableSensorState == LOW) {

            Serial.println(
                "Alarm reset: WAITING FOR SENSOR CLEAR"
            );
        }
    }

    Serial.println();
    Serial.println("========== SYSTEM STATISTICS ==========");

    Serial.print("Total intrusion events: ");
    Serial.println((unsigned long)totalIntrusionEvents);

    Serial.print("Total alarm activations: ");
    Serial.println((unsigned long)totalAlarmActivations);

    Serial.print("Total failed PIN attempts: ");
    Serial.println((unsigned long)totalFailedPinAttempts);

    Serial.println("=======================================");

    Serial.println();

    Serial.print("Consecutive failed PIN attempts: ");
    Serial.println(failedPinAttempts);

    if (systemLocked) {

        unsigned long elapsed = millis() - lockoutStartTime;

        if (elapsed >= LOCKOUT_DURATION) {

            Serial.println("PIN lockout: INACTIVE");

        } else {

            unsigned long remaining =
                (LOCKOUT_DURATION - elapsed + 999) / 1000;

            Serial.print("PIN lockout: ACTIVE (");
            Serial.print(remaining);
            Serial.println(" seconds remaining)");
        }

    } else {

        Serial.println("PIN lockout: INACTIVE");
    }

    Serial.println("===================================");
    Serial.println();
}

// HELP
void printHelp() {

    Serial.println();
    Serial.println("========== AVAILABLE COMMANDS ==========");

    Serial.println("ARM <PIN>         - Activate the security system");
    Serial.println("DISARM <PIN>      - Deactivate the security system");
    Serial.println("TRIGGER           - Simulate an intrusion event");
    Serial.println("STATUS            - Display current system status");
    Serial.println("LOG               - Display event history");
    Serial.println("RESET STATS <PIN> - Reset system statistics");
    Serial.println("HELP              - Display available commands");

    Serial.println("========================================");
    Serial.println();
}

// UPTIME
void printUptime() {

    unsigned long uptimeSeconds = millis() / 1000;

    unsigned long hours = uptimeSeconds / 3600;
    unsigned long minutes = (uptimeSeconds % 3600) / 60;
    unsigned long seconds = uptimeSeconds % 60;

    Serial.print("Uptime: ");

    if (hours < 10) Serial.print("0");
    Serial.print(hours);

    Serial.print(":");

    if (minutes < 10) Serial.print("0");
    Serial.print(minutes);

    Serial.print(":");

    if (seconds < 10) Serial.print("0");
    Serial.println(seconds);
}

// TIMESTAMP
void printTimestamp(unsigned long timestamp) {

    unsigned long hours = timestamp / 3600;
    unsigned long minutes = (timestamp % 3600) / 60;
    unsigned long seconds = timestamp % 60;

    if (hours < 10) Serial.print("0");
    Serial.print(hours);

    Serial.print(":");

    if (minutes < 10) Serial.print("0");
    Serial.print(minutes);

    Serial.print(":");

    if (seconds < 10) Serial.print("0");
    Serial.print(seconds);
}
