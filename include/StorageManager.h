
#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include <stdint.h>
#include <Preferences.h>

constexpr uint8_t STORAGE_HISTORY_SIZE = 10;

struct StorageStatistics {
    uint32_t totalIntrusionEvents;
    uint32_t totalAlarmActivations;
    uint32_t totalFailedPinAttempts;
};

struct StorageEvent {
    uint8_t state;
    uint32_t timestamp;
};

class StorageManager {
public:
    bool begin(
        StorageStatistics& statistics,
        StorageEvent* events,
        uint8_t eventCapacity,
        uint8_t& historyIndex,
        uint8_t& historyCount
    );

    bool saveStatistics(const StorageStatistics& statistics);

    bool saveEventHistory(
        const StorageEvent* events,
        uint8_t eventCapacity,
        uint8_t historyIndex,
        uint8_t historyCount
    );

    bool isReady() const;

private:
    Preferences preferences;
    bool ready = false;
};

#endif
