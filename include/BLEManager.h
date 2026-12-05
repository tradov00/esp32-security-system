#ifndef BLE_MANAGER_H
#define BLE_MANAGER_H

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

class BLEManager : public Print {
public:
    // Initialize BLE communication.
    bool begin();

    // Read a pending command received through BLE.
    bool readCommand(char* buffer, size_t bufferSize);

    // Send buffered response data through BLE notifications.
    void flushResponse();

    // Check whether a BLE client is connected.
    bool isConnected() const;

    // Add a character to the outgoing response buffer.
    size_t write(uint8_t character) override;

private:
    // Allow BLE callback classes to access private members.
    friend class SecurityBLEServerCallbacks;
    friend class BLECommandCallbacks;
    friend class BLEResponseCallbacks;

    // Store a command received from the BLE client.
    void processReceivedCommand(const std::string& value);

    // BLE server and characteristics.
    NimBLEServer* server = nullptr;

    NimBLECharacteristic* commandCharacteristic = nullptr;
    NimBLECharacteristic* responseCharacteristic = nullptr;

    // BLE connection state.
    bool connected = false;

    // Indicates whether the client subscribed to notifications.
    bool notificationsEnabled = false;

    // Response buffer configuration.
    static constexpr uint16_t RESPONSE_BUFFER_SIZE = 1024;
    static constexpr uint16_t MAX_NOTIFICATION_SIZE = 180;

    // Command buffer configuration.
    static constexpr uint8_t COMMAND_BUFFER_SIZE = 32;

    // Incoming command buffer.
    char commandBuffer[COMMAND_BUFFER_SIZE] = {};
    bool commandPending = false;

    // Outgoing response buffer.
    char responseBuffer[RESPONSE_BUFFER_SIZE] = {};
    uint16_t responseLength = 0;

    // Protect shared data accessed by BLE callbacks and application code.
    portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;
};

#endif
