
#include "SecuritySystem.h"

#include <ctype.h>
#include <string.h>

// ============================================================
// OUTPUT
// ============================================================

namespace {

BLEManager* bleOutputManager = nullptr;

class DualOutput : public Print {
public:
    size_t write(uint8_t character) override {
        Serial.write(character);

        if (bleOutputManager != nullptr &&
            bleOutputManager->isConnected()) {
            bleOutputManager->write(character);
        }

        return 1;
    }
};

DualOutput systemOutput;

char* getNextToken(char*& cursor) {
    while (*cursor != '\0' &&
           isspace(static_cast<unsigned char>(*cursor))) {
        cursor++;
    }

    if (*cursor == '\0') {
        return nullptr;
    }

    char* token = cursor;

    while (*cursor != '\0' &&
           !isspace(static_cast<unsigned char>(*cursor))) {
        cursor++;
    }

    if (*cursor != '\0') {
        *cursor = '\0';
        cursor++;
    }

    return token;
}

void convertToUppercase(char* text) {
    if (text == nullptr) {
        return;
    }

    for (uint8_t i = 0; text[i] != '\0'; i++) {
        text[i] = static_cast<char>(
            toupper(static_cast<unsigned char>(text[i]))
        );
    }
}

void printStateName(Print& output, SystemState state) {
    switch (state) {
        case DISARMED:
            output.print("DISARMED");
            break;

        case ARMED:
            output.print("ARMED");
            break;

        case ALARM_TRIGGERED:
            output.print("ALARM_TRIGGERED");
            break;

        default:
            output.print("UNKNOWN");
            break;
    }
}

} // namespace

// Definition of the static PIN array.
constexpr char SecuritySystem::SYSTEM_PIN[];

// ============================================================
// INITIALIZATION
// ============================================================

bool SecuritySystem::begin() {
    Serial.println();
    Serial.println("==============================");
    Serial.println("   ESP32 SECURITY SYSTEM");
    Serial.println("==============================");

    bleOutputManager = &bleManager;

    // Initialize status LED.
    pinMode(STATUS_PIN, OUTPUT);
    digitalWrite(STATUS_PIN, LOW);

    // Restore statistics and event history from NVS.
    if (!eventLogger.begin(storageManager, statistics)) {
        systemOutput.println("Warning: NVS initialization failed!");
    } else {
        systemOutput.println("NVS initialized!");
        systemOutput.println("Statistics restored from flash memory.");
        systemOutput.println("Event history restored from flash memory.");
    }

    // Initialize intrusion sensor and FreeRTOS task.
    if (!sensorManager.begin(4, 50, 10)) {
        systemOutput.println("Sensor initialization FAILED!");
        return false;
    }

    systemOutput.println("Sensor queue: READY");
    systemOutput.println("FreeRTOS SensorTask: STARTED");

    sensorActive = sensorManager.isActive();

    // Initialize watchdog.
    if (!diagnostics.begin(10000)) {
        systemOutput.println("Warning: Watchdog initialization failed!");
    }

    // Initialize BLE.
    if (!bleManager.begin()) {
        systemOutput.println("Warning: BLE initialization failed!");
    }

    currentState = DISARMED;
    updateGPIO();

    lastUptimePrint = millis();

    systemOutput.println();
    systemOutput.println("System initialized!");
    systemOutput.println("Intrusion sensor: GPIO4");
    systemOutput.println("Sensor status: READY");

    printHelp();

    systemOutput.println("Current system state: DISARMED");
    systemOutput.println("GPIO2 output: LOW");
    systemOutput.println();

    return true;
}

// ============================================================
// MAIN UPDATE
// ============================================================

void SecuritySystem::update() {
    // Process commands from Serial.
    processSerialInput();

    // Process commands received over BLE.
    processBLEInput();

    // Process sensor readings.
    bool previousSensorState = sensorActive;

    sensorManager.update(sensorActive);

    // Process only a transition from inactive to active.
    if (!previousSensorState && sensorActive) {
        processIntrusion(true);
    }

    // Process alarm timer.
    processAlarmTimer();

    // Process pending state-change events.
    eventLogger.processPendingEvents(systemOutput);

    // Print uptime every second.
    unsigned long currentTime = millis();

    if (currentTime - lastUptimePrint >= 1000) {
        lastUptimePrint = currentTime;

        unsigned long uptimeSeconds = currentTime / 1000;

        unsigned long hours = uptimeSeconds / 3600;
        unsigned long minutes = (uptimeSeconds % 3600) / 60;
        unsigned long seconds = uptimeSeconds % 60;

        systemOutput.print("Uptime: ");

        if (hours < 10) systemOutput.print("0");
        systemOutput.print(hours);

        systemOutput.print(":");

        if (minutes < 10) systemOutput.print("0");
        systemOutput.print(minutes);

        systemOutput.print(":");

        if (seconds < 10) systemOutput.print("0");
        systemOutput.println(seconds);
    }

    // Send pending BLE responses.
    bleManager.flushResponse();

    // Feed the watchdog.
    diagnostics.feedWatchdog();
}

// ============================================================
// SERIAL INPUT
// ============================================================

void SecuritySystem::processSerialInput() {
    static bool inputOverflow = false;

    while (Serial.available() > 0) {
        char incomingChar = Serial.read();

        if (incomingChar == '\r') {
            continue;
        }

        if (incomingChar == '\n') {
            if (inputOverflow) {
                systemOutput.println("Error: command is too long!");
            } else if (serialInputIndex > 0) {
                serialInputBuffer[serialInputIndex] = '\0';
                processCommand(serialInputBuffer);
            }

            serialInputIndex = 0;
            inputOverflow = false;

            continue;
        }

        if (incomingChar == '\b' || incomingChar == 127) {
            if (serialInputIndex > 0) {
                serialInputIndex--;
            }

            continue;
        }

        if (incomingChar >= 32 && incomingChar <= 126) {
            if (serialInputIndex < INPUT_BUFFER_SIZE - 1) {
                serialInputBuffer[serialInputIndex++] = incomingChar;
            } else {
                inputOverflow = true;
            }
        }
    }
}

// ============================================================
// BLE INPUT
// ============================================================

void SecuritySystem::processBLEInput() {
    char command[INPUT_BUFFER_SIZE];

    if (bleManager.readCommand(command, sizeof(command))) {
        systemOutput.println();
        systemOutput.println("BLE command received:");

        processCommand(command);
    }
}

// ============================================================
// COMMAND PROCESSING
// ============================================================

void SecuritySystem::processCommand(char* commandLine) {
    if (commandLine == nullptr) {
        return;
    }

    char* cursor = commandLine;

    char* command = getNextToken(cursor);
    char* argument = getNextToken(cursor);
    char* thirdArgument = getNextToken(cursor);
    char* fourthArgument = getNextToken(cursor);

    if (command == nullptr) {
        return;
    }

    convertToUppercase(command);
    convertToUppercase(argument);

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

        printEventLog();
        return;
    }

    // DIAGNOSTICS
    if (strcmp(command, "DIAGNOSTICS") == 0) {
        if (argument != nullptr) {
            systemOutput.println("Usage: DIAGNOSTICS");
            return;
        }

        printDiagnostics();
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

        statistics.totalIntrusionEvents++;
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
            systemOutput.println(
                "Usage: ARM <PIN> or DISARM <PIN>"
            );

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
                sensorManager.isActive()) {

                systemOutput.println(
                    "Warning: intrusion sensor is ACTIVE!"
                );

                processIntrusion(true);
            }
        } else {
            transitionTo(DISARMED);
        }

        return;
    }

    systemOutput.println(
        "Unknown command! Type HELP for available commands."
    );
}

// ============================================================
// PIN AUTHENTICATION
// ============================================================

bool SecuritySystem::authenticatePIN(const char* enteredPIN) {
    if (!isValidPINFormat(enteredPIN)) {
        systemOutput.println(
            "Invalid PIN format. PIN must contain exactly 4 digits."
        );

        return false;
    }

    if (strcmp(enteredPIN, SYSTEM_PIN) == 0) {
        failedPinAttempts = 0;

        systemOutput.println("PIN accepted.");

        return true;
    }

    failedPinAttempts++;
    statistics.totalFailedPinAttempts++;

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

bool SecuritySystem::isValidPINFormat(const char* pin) {
    if (pin == nullptr || strlen(pin) != 4) {
        return false;
    }

    for (uint8_t i = 0; i < 4; i++) {
        if (!isdigit(static_cast<unsigned char>(pin[i]))) {
            return false;
        }
    }

    return true;
}

bool SecuritySystem::isLockoutActive() {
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

// ============================================================
// STATISTICS
// ============================================================

void SecuritySystem::saveStatistics() {
    if (!storageManager.saveStatistics(statistics)) {
        systemOutput.println("Warning: failed to save statistics!");
    }
}

void SecuritySystem::resetStatistics() {
    statistics.totalIntrusionEvents = 0;
    statistics.totalAlarmActivations = 0;
    statistics.totalFailedPinAttempts = 0;

    saveStatistics();

    systemOutput.println();
    systemOutput.println("System statistics successfully reset!");

    systemOutput.println("Total intrusion events: 0");
    systemOutput.println("Total alarm activations: 0");
    systemOutput.println("Total failed PIN attempts: 0");

    systemOutput.println();
}

// ============================================================
// FINITE STATE MACHINE
// ============================================================

bool SecuritySystem::transitionTo(SystemState newState) {
    if (newState == currentState) {
        systemOutput.print("System already ");
        printStateName(systemOutput, currentState);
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

        statistics.totalAlarmActivations++;
        saveStatistics();

        systemOutput.println("Alarm activated!");
        systemOutput.println(
            "Alarm will reset automatically after 10 seconds."
        );
    }

    updateGPIO();

    if (!eventLogger.enqueueEvent(
            static_cast<uint8_t>(currentState),
            millis() / 1000)) {

        systemOutput.println("Error: event queue is full!");
    }

    return true;
}

SystemState SecuritySystem::getState() const {
    return currentState;
}

// ============================================================
// ALARM TIMER
// ============================================================

void SecuritySystem::processAlarmTimer() {
    if (currentState != ALARM_TRIGGERED) {
        return;
    }

    unsigned long elapsed = millis() - alarmStartTime;

    if (elapsed < ALARM_DURATION) {
        return;
    }

    if (sensorManager.isActive()) {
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

// ============================================================
// INTRUSION SENSOR
// ============================================================

void SecuritySystem::processIntrusion(bool active) {
    if (!active || currentState != ARMED) {
        return;
    }

    systemOutput.println();
    systemOutput.println(
        "Physical intrusion detected on GPIO4!"
    );

    statistics.totalIntrusionEvents++;
    saveStatistics();

    transitionTo(ALARM_TRIGGERED);
}

// ============================================================
// GPIO
// ============================================================

void SecuritySystem::updateGPIO() {
    digitalWrite(
        STATUS_PIN,
        currentState == DISARMED ? LOW : HIGH
    );
}

// ============================================================
// STATUS
// ============================================================

void SecuritySystem::printStatus() {
    systemOutput.println();
    systemOutput.println("========== SYSTEM STATUS ==========");

    systemOutput.print("System state: ");
    printStateName(systemOutput, currentState);
    systemOutput.println();

    systemOutput.print("GPIO2 output: ");
    systemOutput.println(
        digitalRead(STATUS_PIN) == HIGH ? "HIGH" : "LOW"
    );

    systemOutput.print("GPIO4 sensor: ");
    systemOutput.println(
        sensorManager.isActive()
            ? "ACTIVE (LOW)"
            : "INACTIVE (HIGH)"
    );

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
            sensorManager.isActive()) {

            systemOutput.println(
                "Alarm reset: WAITING FOR SENSOR CLEAR"
            );
        }
    }

    systemOutput.println();
    systemOutput.println("========== SYSTEM STATISTICS ==========");

    systemOutput.print("Total intrusion events: ");
    systemOutput.println(
        static_cast<unsigned long>(
            statistics.totalIntrusionEvents
        )
    );

    systemOutput.print("Total alarm activations: ");
    systemOutput.println(
        static_cast<unsigned long>(
            statistics.totalAlarmActivations
        )
    );

    systemOutput.print("Total failed PIN attempts: ");
    systemOutput.println(
        static_cast<unsigned long>(
            statistics.totalFailedPinAttempts
        )
    );

    systemOutput.println("=======================================");
    systemOutput.println();

    systemOutput.print("Consecutive failed PIN attempts: ");
    systemOutput.println(failedPinAttempts);

    if (isLockoutActive()) {
        unsigned long elapsed = millis() - lockoutStartTime;

        unsigned long remaining =
            (LOCKOUT_DURATION - elapsed + 999) / 1000;

        systemOutput.print("PIN lockout: ACTIVE (");
        systemOutput.print(remaining);
        systemOutput.println(" seconds remaining)");
    } else {
        systemOutput.println("PIN lockout: INACTIVE");
    }

    systemOutput.println("===================================");
    systemOutput.println();
}

// ============================================================
// EVENT LOG
// ============================================================

void SecuritySystem::printEventLog() {
    eventLogger.printHistory(systemOutput);
}

// ============================================================
// DIAGNOSTICS
// ============================================================

void SecuritySystem::printDiagnostics() {
    diagnostics.printDiagnostics(systemOutput);
}

// ============================================================
// HELP
// ============================================================

void SecuritySystem::printHelp() {
    systemOutput.println();
    systemOutput.println("========== AVAILABLE COMMANDS ==========");

    systemOutput.println(
        "ARM <PIN>         - Activate the security system"
    );

    systemOutput.println(
        "DISARM <PIN>      - Deactivate the security system"
    );

    systemOutput.println(
        "TRIGGER           - Simulate an intrusion event"
    );

    systemOutput.println(
        "STATUS            - Display current system status"
    );

    systemOutput.println(
        "LOG               - Display event history"
    );

    systemOutput.println(
        "RESET STATS <PIN> - Reset system statistics"
    );

    systemOutput.println(
        "DIAGNOSTICS       - Display system diagnostics"
    );

    systemOutput.println(
        "HELP              - Display available commands"
    );

    systemOutput.println("========================================");
    systemOutput.println();
}
