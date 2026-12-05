#include "SecurityLogic.h"

#include <string.h>

// ============================================================
// CONSTRUCTOR
// ============================================================

SecurityLogic::SecurityLogic() {
    currentState = DISARMED;
    failedPinAttempts = 0;
    systemLocked = false;
    lockoutStartTime = 0;
}

// ============================================================
// FINITE STATE MACHINE
// ============================================================

SystemState SecurityLogic::getState() const {
    return currentState;
}

bool SecurityLogic::transitionTo(SystemState newState) {
    if (newState == currentState) {
        return false;
    }

    bool transitionAllowed = false;

    switch (currentState) {
        case DISARMED:
            transitionAllowed = (newState == ARMED);
            break;

        case ARMED:
            transitionAllowed =
                (newState == DISARMED ||
                 newState == ALARM_TRIGGERED);
            break;

        case ALARM_TRIGGERED:
            transitionAllowed =
                (newState == DISARMED ||
                 newState == ARMED);
            break;

        default:
            return false;
    }

    if (!transitionAllowed) {
        return false;
    }

    currentState = newState;

    return true;
}

// ============================================================
// PIN FORMAT VALIDATION
// ============================================================

bool SecurityLogic::isValidPINFormat(
    const char* pin
) const {
    if (pin == nullptr) {
        return false;
    }

    if (strlen(pin) != PIN_LENGTH) {
        return false;
    }

    for (uint8_t i = 0; i < PIN_LENGTH; i++) {
        if (pin[i] < '0' || pin[i] > '9') {
            return false;
        }
    }

    return true;
}

// ============================================================
// PIN CONFIGURATION
// ============================================================

bool SecurityLogic::setPIN(const char* newPIN) {
    if (!isValidPINFormat(newPIN)) {
        return false;
    }

    memcpy(systemPIN, newPIN, PIN_LENGTH);
    systemPIN[PIN_LENGTH] = '\0';

    failedPinAttempts = 0;
    systemLocked = false;
    lockoutStartTime = 0;

    return true;
}

// ============================================================
// PIN AUTHENTICATION
// ============================================================

PINResult SecurityLogic::authenticatePIN(
    const char* enteredPIN,
    uint32_t currentTime
) {
    if (isLockoutActive(currentTime)) {
        return PINResult::LOCKED;
    }

    if (!isValidPINFormat(enteredPIN)) {
        return PINResult::INVALID_FORMAT;
    }

    if (strcmp(enteredPIN, systemPIN) == 0) {
        failedPinAttempts = 0;

        return PINResult::ACCEPTED;
    }

    failedPinAttempts++;

    if (failedPinAttempts >= MAX_PIN_ATTEMPTS) {
        systemLocked = true;
        lockoutStartTime = currentTime;
        failedPinAttempts = 0;
    }

    return PINResult::INCORRECT;
}

// ============================================================
// LOCKOUT MANAGEMENT
// ============================================================

bool SecurityLogic::isLockoutActive(
    uint32_t currentTime
) {
    if (!systemLocked) {
        return false;
    }

    // Unsigned subtraction also handles millis() rollover.
    uint32_t elapsed = currentTime - lockoutStartTime;

    if (elapsed >= LOCKOUT_DURATION) {
        systemLocked = false;
        failedPinAttempts = 0;

        return false;
    }

    return true;
}

uint8_t SecurityLogic::getFailedAttempts() const {
    return failedPinAttempts;
}

uint32_t SecurityLogic::getLockoutRemainingSeconds(
    uint32_t currentTime
) {
    if (!isLockoutActive(currentTime)) {
        return 0;
    }

    uint32_t elapsed = currentTime - lockoutStartTime;
    uint32_t remaining = LOCKOUT_DURATION - elapsed;

    return (remaining + 999) / 1000;
}
