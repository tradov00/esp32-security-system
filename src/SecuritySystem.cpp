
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

        // Restore previously saved PIN.
        char storedPIN[SecurityLogic::PIN_LENGTH + 1] = {};

        if (storageManager.loadPIN(
                storedPIN,
                sizeof(storedPIN))) {

            if (securityLogic.setPIN(storedPIN)) {
                systemOutput.println("Saved PIN restored from flash memory.");
            } else {
                systemOutput.println(
                    "Warning: saved PIN could not be applied."
                );
            }
        } else {
            systemOutput.println(
                "No valid saved PIN found. Using default PIN."
            );
        }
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
        systemOutput.print(seconds);

        systemOutput.println();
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
    char* fifthArgument = getNextToken(cursor);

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

    // CHANGE PIN
    if (strcmp(command, "CHANGE") == 0) {
        if (argument == nullptr ||
            strcmp(argument, "PIN") != 0 ||
            thirdArgument == nullptr ||
            fourthArgument == nullptr ||
            fifthArgument != nullptr) {

            systemOutput.println(
                "Usage: CHANGE PIN <OLD_PIN> <NEW_PIN>"
            );

            return;
        }

        changePIN(thirdArgument, fourthArgument);
        return;
    }

    // TRIGGER
    if (strcmp(command, "TRIGGER") == 0) {
        if (argument != nullptr) {
            systemOutput.println("Usage: TRIGGER");
            return;
        }

        if (securityLogic.getState() == DISARMED) {
            systemOutput.println(
                "Cannot trigger alarm: system is DISARMED!"
            );
            return;
        }

        if (securityLogic.getState() == ALARM_TRIGGERED) {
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
            fourthArgument != nullptr ||
            fifthArgument != nullptr) {

            systemOutput.println("Usage: RESET STATS <PIN>");
            return;
        }

        if (isLockoutActive()) {
            unsigned long remaining =
                securityLogic.getLockoutRemainingSeconds(millis());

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
            fourthArgument != nullptr ||
            fifthArgument != nullptr) {

            systemOutput.println("Authentication required!");
            systemOutput.println(
                "Usage: ARM <PIN> or DISARM <PIN>"
            );

            return;
        }

        if (isLockoutActive()) {
            unsigned long remaining =
                securityLogic.getLockoutRemainingSeconds(millis());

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
    PINResult result = securityLogic.authenticatePIN(
        enteredPIN,
        millis()
    );

    switch (result) {
        case PINResult::ACCEPTED:
            systemOutput.println("PIN accepted.");
            return true;

        case PINResult::INVALID_FORMAT:
            systemOutput.println(
                "Invalid PIN format. PIN must contain exactly 4 digits."
            );
            return false;

        case PINResult::LOCKED:
            systemOutput.println(
                "System is locked. Please wait."
            );
            return false;

        case PINResult::INCORRECT:
            statistics.totalFailedPinAttempts++;
            saveStatistics();

            systemOutput.println("Incorrect PIN!");

            if (securityLogic.isLockoutActive(millis())) {
                systemOutput.println("Too many incorrect PIN attempts!");
                systemOutput.println("System locked for 30 seconds.");
            } else {
                systemOutput.print("Attempts remaining: ");
                systemOutput.println(
                    SecurityLogic::MAX_PIN_ATTEMPTS -
                    securityLogic.getFailedAttempts()
                );
            }

            return false;
    }

    return false;
}

// ============================================================
// PIN CHANGE
// ============================================================

bool SecuritySystem::changePIN(
    const char* oldPIN,
    const char* newPIN
) {
    // Check lockout before processing the request.
    if (isLockoutActive()) {
        unsigned long remaining =
            securityLogic.getLockoutRemainingSeconds(millis());

        systemOutput.print("System locked. Try again in ");
        systemOutput.print(remaining);
        systemOutput.println(" seconds.");

        return false;
    }

    // Validate the new PIN before authenticating the old one.
    if (!isValidPINFormat(newPIN)) {
        systemOutput.println(
            "Invalid new PIN. PIN must contain exactly 4 digits."
        );

        return false;
    }

    // Authenticate the current PIN.
    if (!authenticatePIN(oldPIN)) {
        return false;
    }

    // Save the new PIN to NVS before changing the active PIN.
    if (!storageManager.savePIN(newPIN)) {
        systemOutput.println(
            "Error: failed to save new PIN to flash memory."
        );

        systemOutput.println(
            "The current PIN has not been changed."
        );

        return false;
    }

    // Apply the new PIN in memory.
    if (!securityLogic.setPIN(newPIN)) {
        systemOutput.println(
            "Error: failed to apply the new PIN."
        );

        return false;
    }

    systemOutput.println();
    systemOutput.println("PIN successfully changed!");
    systemOutput.println("New PIN saved to flash memory.");
    systemOutput.println("The new PIN will remain active after restart.");
    systemOutput.println();

    return true;
}

bool SecuritySystem::isValidPINFormat(const char* pin) {
    return securityLogic.isValidPINFormat(pin);
}

bool SecuritySystem::isLockoutActive() {
    return securityLogic.isLockoutActive(millis());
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
    SystemState previousState = securityLogic.getState();

    if (newState == previousState) {
        systemOutput.print("System already ");
        printStateName(systemOutput, previousState);
        systemOutput.println("!");

        return false;
    }

    if (!securityLogic.transitionTo(newState)) {
        systemOutput.println("Error: invalid state transition!");
        return false;
    }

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
            static_cast<uint8_t>(newState),
            millis() / 1000)) {

        systemOutput.println("Error: event queue is full!");
    }

    return true;
}

SystemState SecuritySystem::getState() const {
    return securityLogic.getState();
}

// ============================================================
// ALARM TIMER
// ============================================================

void SecuritySystem::processAlarmTimer() {
    if (securityLogic.getState() != ALARM_TRIGGERED) {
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
    if (!active || securityLogic.getState() != ARMED) {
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
        securityLogic.getState() == DISARMED ? LOW : HIGH
    );
}

// ============================================================
// STATUS
// ============================================================

void SecuritySystem::printStatus() {
    systemOutput.println();
    systemOutput.println("========== SYSTEM STATUS ==========");

    systemOutput.print("System state: ");
    printStateName(systemOutput, securityLogic.getState());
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

    if (securityLogic.getState() == ALARM_TRIGGERED) {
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
    systemOutput.println(
        securityLogic.getFailedAttempts()
    );

    if (isLockoutActive()) {
        unsigned long remaining =
            securityLogic.getLockoutRemainingSeconds(millis());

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
        "CHANGE PIN <OLD> <NEW> - Change security PIN"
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
