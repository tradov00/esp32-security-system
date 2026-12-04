
#include "EventLogger.h"

namespace {

const char* getStateName(uint8_t state) {
    switch (state) {
        case 0:
            return "DISARMED";

        case 1:
            return "ARMED";

        case 2:
            return "ALARM_TRIGGERED";

        default:
            return "UNKNOWN";
    }
}

void printTimestamp(Print& output, uint32_t timestamp) {
    uint32_t totalSeconds = timestamp;

    uint32_t hours = (totalSeconds / 3600) % 24;
    uint32_t minutes = (totalSeconds / 60) % 60;
    uint32_t seconds = totalSeconds % 60;

    char buffer[12];

    snprintf(
        buffer,
        sizeof(buffer),
        "[%02lu:%02lu:%02lu]",
        static_cast<unsigned long>(hours),
        static_cast<unsigned long>(minutes),
        static_cast<unsigned long>(seconds)
    );

    output.print(buffer);
}

} // namespace

// Initialize event logger and restore saved history.
bool EventLogger::begin(
    StorageManager& storage,
    StorageStatistics& statistics
) {
    storageManager = &storage;

    StorageEvent restoredEvents[STORAGE_HISTORY_SIZE] = {};

    bool storageReady = storageManager->begin(
        statistics,
        restoredEvents,
        STORAGE_HISTORY_SIZE,
        historyIndex,
        historyCount
    );

    if (!storageReady) {
        return false;
    }

    // Mark restored events as belonging to a previous session.
    for (uint8_t i = 0; i < historyCount; i++) {
        eventHistory[i].event = restoredEvents[i];
        eventHistory[i].previousSession = true;
    }

    return true;
}

// Add a new event to the pending event queue.
bool EventLogger::enqueueEvent(
    uint8_t state,
    uint32_t timestamp
) {
    if (queueCount >= EVENT_QUEUE_SIZE) {
        return false;
    }

    pendingEvents[queueTail].state = state;
    pendingEvents[queueTail].timestamp = timestamp;

    queueTail = (queueTail + 1) % EVENT_QUEUE_SIZE;
    queueCount++;

    return true;
}

// Process pending events, update history and save it to NVS.
void EventLogger::processPendingEvents(Print& output) {
    while (queueCount > 0) {
        StorageEvent newEvent = pendingEvents[queueHead];

        queueHead = (queueHead + 1) % EVENT_QUEUE_SIZE;
        queueCount--;

        // Insert the event into the history ring buffer.
        eventHistory[historyIndex].event = newEvent;
        eventHistory[historyIndex].previousSession = false;

        historyIndex = (historyIndex + 1) % STORAGE_HISTORY_SIZE;

        if (historyCount < STORAGE_HISTORY_SIZE) {
            historyCount++;
        }

        // Print the event.
        printTimestamp(output, newEvent.timestamp);
        output.print(" STATE CHANGED: ");
        output.println(getStateName(newEvent.state));

        // Prepare the history in the format expected by StorageManager.
        StorageEvent storedEvents[STORAGE_HISTORY_SIZE] = {};

        for (uint8_t i = 0; i < STORAGE_HISTORY_SIZE; i++) {
            storedEvents[i] = eventHistory[i].event;
        }

        // Persist the updated event history.
        if (storageManager != nullptr && storageManager->isReady()) {
            storageManager->saveEventHistory(
                storedEvents,
                STORAGE_HISTORY_SIZE,
                historyIndex,
                historyCount
            );
        }
    }
}

// Print saved and current session events in chronological order.
void EventLogger::printHistory(Print& output) {
    output.println();
    output.println("========== EVENT HISTORY ==========");

    if (historyCount == 0) {
        output.println("No events recorded.");
        output.println("===================================");
        return;
    }

    uint8_t oldestIndex =
        (historyIndex + STORAGE_HISTORY_SIZE - historyCount)
        % STORAGE_HISTORY_SIZE;

    for (uint8_t i = 0; i < historyCount; i++) {
        uint8_t index =
            (oldestIndex + i) % STORAGE_HISTORY_SIZE;

        const LoggedEvent& loggedEvent = eventHistory[index];

        if (loggedEvent.previousSession) {
            output.print("[SAVED SESSION] ");
        } else {
            output.print("[CURRENT SESSION] ");
        }

        printTimestamp(output, loggedEvent.event.timestamp);

        output.print(" ");
        output.println(getStateName(loggedEvent.event.state));
    }

    output.println("===================================");
}
