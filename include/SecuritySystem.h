
#ifndef SECURITY_SYSTEM_H
#define SECURITY_SYSTEM_H

#include <Arduino.h>
#include <stdint.h>

#include "SecurityLogic.h"
#include "SensorManager.h"
#include "EventLogger.h"
#include "BLEManager.h"
#include "StorageManager.h"
#include "SystemDiagnostics.h"

class SecuritySystem {
public:
    bool begin();
    void update();

    SystemState getState() const;

private:
    // Command processing
    void processSerialInput();
    void processCommand(char* command);
    void processBLEInput();

    // Security and authentication
    bool authenticatePIN(const char* enteredPIN);
    bool isValidPINFormat(const char* pin);
    bool isLockoutActive();
    bool changePIN(const char* oldPIN, const char* newPIN);
    void resetStatistics();

    // State machine
    bool transitionTo(SystemState newState);
    void processAlarmTimer();
    void processIntrusion(bool sensorActive);

    // Hardware
    void updateGPIO();

    // Output
    void printStatus();
    void printHelp();
    void printEventLog();
    void printDiagnostics();

    // Persistent statistics
    void saveStatistics();

    // Managers
    SecurityLogic securityLogic;
    SensorManager sensorManager;
    EventLogger eventLogger;
    BLEManager bleManager;
    StorageManager storageManager;
    SystemDiagnostics diagnostics;

    // Persistent statistics
    StorageStatistics statistics = {};

    // Alarm configuration
    static constexpr uint32_t ALARM_DURATION = 10000;
    unsigned long alarmStartTime = 0;
    bool alarmWaitingForSensorClear = false;

    // Hardware pins
    static constexpr uint8_t STATUS_PIN = 2;

    // Sensor state
    bool sensorActive = false;

    // Serial input buffer
    static constexpr uint8_t INPUT_BUFFER_SIZE = 48;
    char serialInputBuffer[INPUT_BUFFER_SIZE] = {};
    uint8_t serialInputIndex = 0;

    // Uptime
    unsigned long lastUptimePrint = 0;
};

#endif
