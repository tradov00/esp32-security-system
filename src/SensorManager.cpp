
#include "SensorManager.h"

// Initialize sensor and create FreeRTOS queue.
bool SensorManager::begin(
    uint8_t sensorPin,
    uint32_t debounceTime,
    uint32_t sampleInterval
) {
    pin = sensorPin;
    this->debounceTime = debounceTime;
    this->sampleInterval = sampleInterval;

    pinMode(pin, INPUT_PULLUP);

    // Initialize sensor states.
    lastReading = digitalRead(pin);
    stableState = lastReading;
    lastDebounceTime = millis();

    // Create a queue that stores the latest sensor reading.
    sensorQueue = xQueueCreate(1, sizeof(bool));

    if (sensorQueue == nullptr) {
        return false;
    }

    // Store the initial sensor reading.
    xQueueOverwrite(sensorQueue, &lastReading);

    // Start the FreeRTOS sensor task.
    BaseType_t taskCreated = xTaskCreatePinnedToCore(
        sensorTask,
        "SensorTask",
        2048,
        this,
        1,
        nullptr,
        1
    );

    if (taskCreated != pdPASS) {
        vQueueDelete(sensorQueue);
        sensorQueue = nullptr;
        return false;
    }

    return true;
}

// Process the latest sensor reading and apply debounce.
bool SensorManager::update(bool& sensorActive) {
    if (sensorQueue == nullptr) {
        return false;
    }

    bool reading;

    // Get the latest sensor reading without blocking.
    if (xQueueReceive(sensorQueue, &reading, 0) != pdPASS) {
        sensorActive = (stableState == LOW);
        return false;
    }

    // Detect a change in the raw sensor reading.
    if (reading != lastReading) {
        lastDebounceTime = millis();
        lastReading = reading;
    }

    // Accept the new state after the debounce interval.
    if ((millis() - lastDebounceTime) >= debounceTime) {
        if (reading != stableState) {
            stableState = reading;
        }
    }

    // INPUT_PULLUP: LOW means intrusion detected.
    sensorActive = (stableState == LOW);

    return true;
}

// Return the current stable sensor state.
bool SensorManager::isActive() const {
    return stableState == LOW;
}

// FreeRTOS task: continuously sample the sensor.
void SensorManager::sensorTask(void* parameter) {
    SensorManager* manager =
        static_cast<SensorManager*>(parameter);

    while (true) {
        bool reading = digitalRead(manager->pin);

        if (manager->sensorQueue != nullptr) {
            xQueueOverwrite(manager->sensorQueue, &reading);
        }

        vTaskDelay(
            pdMS_TO_TICKS(manager->sampleInterval)
        );
    }
}
