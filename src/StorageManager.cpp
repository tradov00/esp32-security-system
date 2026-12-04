
#include "StorageManager.h"

namespace {

constexpr char NVS_NAMESPACE[] = "security";

constexpr char KEY_INTRUSIONS[] = "intrusions";
constexpr char KEY_ALARMS[] = "alarms";
constexpr char KEY_FAILED_PINS[] = "failedPins";
constexpr char KEY_HISTORY[] = "history";

struct PersistentEventHistory {
    uint8_t historyIndex;
    uint8_t historyCount;
    StorageEvent events[STORAGE_HISTORY_SIZE];
};

} // namespace

// Initialize NVS and restore previously saved data.
bool StorageManager::begin(
    StorageStatistics& statistics,
    StorageEvent* events,
    uint8_t eventCapacity,
    uint8_t& historyIndex,
    uint8_t& historyCount
) {
    if (events == nullptr || eventCapacity < STORAGE_HISTORY_SIZE) {
        return false;
    }

    if (!preferences.begin(NVS_NAMESPACE, false)) {
        return false;
    }

    ready = true;

    // Restore statistics.
    statistics.totalIntrusionEvents =
        preferences.getUInt(KEY_INTRUSIONS, 0);

    statistics.totalAlarmActivations =
        preferences.getUInt(KEY_ALARMS, 0);

    statistics.totalFailedPinAttempts =
        preferences.getUInt(KEY_FAILED_PINS, 0);

    // Initialize history with empty values.
    historyIndex = 0;
    historyCount = 0;

    for (uint8_t i = 0; i < STORAGE_HISTORY_SIZE; i++) {
        events[i] = {};
    }

    // Check whether saved history exists.
    size_t storedSize = preferences.getBytesLength(KEY_HISTORY);

    if (storedSize == 0) {
        return true;
    }

    // Reject data with an unexpected structure size.
    if (storedSize != sizeof(PersistentEventHistory)) {
        Serial.println("NVS history size mismatch. History ignored.");
        return true;
    }

    PersistentEventHistory storedHistory = {};

    size_t bytesRead = preferences.getBytes(
        KEY_HISTORY,
        &storedHistory,
        sizeof(storedHistory)
    );

    if (bytesRead != sizeof(storedHistory)) {
        Serial.println("Failed to restore event history.");
        return true;
    }

    // Validate restored history metadata.
    if (storedHistory.historyIndex >= STORAGE_HISTORY_SIZE ||
        storedHistory.historyCount > STORAGE_HISTORY_SIZE) {
        Serial.println("Invalid NVS history metadata. History ignored.");
        return true;
    }

    // Validate event state values.
    for (uint8_t i = 0; i < STORAGE_HISTORY_SIZE; i++) {
        if (storedHistory.events[i].state > 2) {
            Serial.println("Invalid NVS event state. History ignored.");
            return true;
        }
    }

    // Restore event history.
    historyIndex = storedHistory.historyIndex;
    historyCount = storedHistory.historyCount;

    for (uint8_t i = 0; i < STORAGE_HISTORY_SIZE; i++) {
        events[i] = storedHistory.events[i];
    }

    Serial.println("NVS initialized!");
    Serial.println("Statistics restored from flash memory");
    Serial.println("Event history restored from flash memory");

    return true;
}

// Save system statistics to NVS.
bool StorageManager::saveStatistics(
    const StorageStatistics& statistics
) {
    if (!ready) {
        return false;
    }

    size_t intrusionsSaved = preferences.putUInt(
        KEY_INTRUSIONS,
        statistics.totalIntrusionEvents
    );

    size_t alarmsSaved = preferences.putUInt(
        KEY_ALARMS,
        statistics.totalAlarmActivations
    );

    size_t failedPinsSaved = preferences.putUInt(
        KEY_FAILED_PINS,
        statistics.totalFailedPinAttempts
    );

    return intrusionsSaved > 0 &&
           alarmsSaved > 0 &&
           failedPinsSaved > 0;
}

// Save event history to NVS.
bool StorageManager::saveEventHistory(
    const StorageEvent* events,
    uint8_t eventCapacity,
    uint8_t historyIndex,
    uint8_t historyCount
) {
    if (!ready ||
        events == nullptr ||
        eventCapacity < STORAGE_HISTORY_SIZE ||
        historyIndex >= STORAGE_HISTORY_SIZE ||
        historyCount > STORAGE_HISTORY_SIZE) {
        return false;
    }

    PersistentEventHistory storedHistory = {};

    storedHistory.historyIndex = historyIndex;
    storedHistory.historyCount = historyCount;

    for (uint8_t i = 0; i < STORAGE_HISTORY_SIZE; i++) {
        storedHistory.events[i] = events[i];
    }

    size_t bytesSaved = preferences.putBytes(
        KEY_HISTORY,
        &storedHistory,
        sizeof(storedHistory)
    );

    return bytesSaved == sizeof(storedHistory);
}

// Check whether NVS is initialized.
bool StorageManager::isReady() const {
    return ready;
}
