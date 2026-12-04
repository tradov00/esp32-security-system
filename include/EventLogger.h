
#ifndef EVENT_LOGGER_H
#define EVENT_LOGGER_H

#include <Arduino.h>
#include <stdint.h>
#include "StorageManager.h"

class EventLogger {
public:
    bool begin(
        StorageManager& storage,
        StorageStatistics& statistics
    );

    bool enqueueEvent(uint8_t state, uint32_t timestamp);

    void processPendingEvents(Print& output);

    void printHistory(Print& output);

private:
    struct LoggedEvent {
        StorageEvent event;
        bool previousSession;
    };

    static constexpr uint8_t EVENT_QUEUE_SIZE = 8;

    StorageManager* storageManager = nullptr;

    LoggedEvent eventHistory[STORAGE_HISTORY_SIZE] = {};

    StorageEvent pendingEvents[EVENT_QUEUE_SIZE] = {};

    uint8_t queueHead = 0;
    uint8_t queueTail = 0;
    uint8_t queueCount = 0;

    uint8_t historyIndex = 0;
    uint8_t historyCount = 0;
};

#endif
