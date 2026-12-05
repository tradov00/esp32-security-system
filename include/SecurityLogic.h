#ifndef SECURITY_LOGIC_H
#define SECURITY_LOGIC_H

#include <stdint.h>

enum SystemState {
    DISARMED,
    ARMED,
    ALARM_TRIGGERED
};

enum class PINResult {
    ACCEPTED,
    INCORRECT,
    INVALID_FORMAT,
    LOCKED
};

class SecurityLogic {
public:
    static constexpr uint8_t MAX_PIN_ATTEMPTS = 3;
    static constexpr uint32_t LOCKOUT_DURATION = 30000;
    static constexpr uint8_t PIN_LENGTH = 4;

    SecurityLogic();

    // Finite State Machine.
    SystemState getState() const;
    bool transitionTo(SystemState newState);

    // PIN authentication.
    PINResult authenticatePIN(
        const char* enteredPIN,
        uint32_t currentTime
    );

    bool setPIN(const char* newPIN);
    bool isValidPINFormat(const char* pin) const;

    // Lockout management.
    bool isLockoutActive(uint32_t currentTime);
    uint8_t getFailedAttempts() const;
    uint32_t getLockoutRemainingSeconds(
        uint32_t currentTime
    );

private:
    SystemState currentState = DISARMED;

    char systemPIN[PIN_LENGTH + 1] = "1234";

    uint8_t failedPinAttempts = 0;

    bool systemLocked = false;

    uint32_t lockoutStartTime = 0;
};

#endif
