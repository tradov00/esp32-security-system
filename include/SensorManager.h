
#ifndef SENSOR_MANAGER_H
#define SENSOR_MANAGER_H

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

class SensorManager {
public:
    bool begin(uint8_t sensorPin,
               uint32_t debounceTime = 50,
               uint32_t sampleInterval = 10);

    bool update(bool& sensorActive);

    bool isActive() const;

private:
    static void sensorTask(void* parameter);

    uint8_t pin = 4;
    uint32_t debounceTime = 50;
    uint32_t sampleInterval = 10;

    QueueHandle_t sensorQueue = nullptr;

    bool lastReading = HIGH;
    bool stableState = HIGH;

    unsigned long lastDebounceTime = 0;
};

#endif
