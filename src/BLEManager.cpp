
#include "BLEManager.h"

#include <cstring>

// BLE UUID configuration.
namespace {

constexpr char DEVICE_NAME[] = "ESP32_SECURITY_SYSTEM";

constexpr char BLE_SERVICE_UUID[] =
    "12345678-1234-1234-1234-1234567890AB";

constexpr char BLE_COMMAND_UUID[] =
    "12345678-1234-1234-1234-1234567890AC";

constexpr char BLE_RESPONSE_UUID[] =
    "12345678-1234-1234-1234-1234567890AD";

}

// Handles BLE server connection events.
class SecurityBLEServerCallbacks : public NimBLEServerCallbacks {
public:
    explicit SecurityBLEServerCallbacks(BLEManager* manager)
        : manager(manager) {}

    void onConnect(
        NimBLEServer* server,
        NimBLEConnInfo& connInfo
    ) override {
        (void)server;
        (void)connInfo;

        portENTER_CRITICAL(&manager->bleMux);
        manager->connected = true;
        portEXIT_CRITICAL(&manager->bleMux);

        Serial.println("BLE client connected!");
    }

    void onDisconnect(
        NimBLEServer* server,
        NimBLEConnInfo& connInfo,
        int reason
    ) override {
        (void)server;
        (void)connInfo;

        portENTER_CRITICAL(&manager->bleMux);
        manager->connected = false;
        portEXIT_CRITICAL(&manager->bleMux);

        Serial.print("BLE client disconnected. Reason: ");
        Serial.println(reason);

        // Restart advertising so another client can connect.
        NimBLEDevice::startAdvertising();
    }

private:
    BLEManager* manager;
};

// Handles commands received through the BLE characteristic.
class BLECommandCallbacks : public NimBLECharacteristicCallbacks {
public:
    explicit BLECommandCallbacks(BLEManager* manager)
        : manager(manager) {}

    void onWrite(
        NimBLECharacteristic* characteristic,
        NimBLEConnInfo& connInfo
    ) override {
        (void)connInfo;

        std::string value = characteristic->getValue();

        if (!value.empty()) {
            manager->processReceivedCommand(value);
        }
    }

private:
    BLEManager* manager;
};

// Initialize BLE communication.
bool BLEManager::begin() {
    Serial.println("Initializing BLE...");

    NimBLEDevice::init(DEVICE_NAME);
    NimBLEDevice::setMTU(185);

    // Create BLE server.
    server = NimBLEDevice::createServer();

    if (server == nullptr) {
        Serial.println("BLE server creation failed!");
        return false;
    }

    server->setCallbacks(
        new SecurityBLEServerCallbacks(this)
    );

    // Create BLE service.
    NimBLEService* service =
        server->createService(BLE_SERVICE_UUID);

    if (service == nullptr) {
        Serial.println("BLE service creation failed!");
        return false;
    }

    // Characteristic used to receive commands.
    commandCharacteristic = service->createCharacteristic(
        BLE_COMMAND_UUID,
        NIMBLE_PROPERTY::WRITE |
        NIMBLE_PROPERTY::WRITE_NR
    );

    if (commandCharacteristic == nullptr) {
        Serial.println("BLE command characteristic creation failed!");
        return false;
    }

    commandCharacteristic->setCallbacks(
        new BLECommandCallbacks(this)
    );

    // Characteristic used to send responses.
    responseCharacteristic = service->createCharacteristic(
        BLE_RESPONSE_UUID,
        NIMBLE_PROPERTY::READ |
        NIMBLE_PROPERTY::NOTIFY
    );

    if (responseCharacteristic == nullptr) {
        Serial.println("BLE response characteristic creation failed!");
        return false;
    }

    responseCharacteristic->setValue(
        "ESP32 Security System Ready"
    );

    // NimBLE-Arduino 2.x starts services when the server starts.
    // service->start() is no longer necessary.

    // Configure advertising.
    NimBLEAdvertising* advertising =
        NimBLEDevice::getAdvertising();

    if (advertising == nullptr) {
        Serial.println("BLE advertising initialization failed!");
        return false;
    }

    advertising->addServiceUUID(BLE_SERVICE_UUID);
    advertising->start();

    Serial.println("BLE initialized successfully!");
    Serial.print("Device name: ");
    Serial.println(DEVICE_NAME);
    Serial.println("BLE advertising: ACTIVE");

    return true;
}

// Store a command received from the BLE client.
void BLEManager::processReceivedCommand(
    const std::string& value
) {
    portENTER_CRITICAL(&bleMux);

    if (!commandPending) {
        size_t length = value.length();

        if (length >= COMMAND_BUFFER_SIZE) {
            length = COMMAND_BUFFER_SIZE - 1;
        }

        memcpy(commandBuffer, value.data(), length);
        commandBuffer[length] = '\0';

        commandPending = true;
    }

    portEXIT_CRITICAL(&bleMux);

    Serial.println("BLE command received!");
}

// Read a pending BLE command.
bool BLEManager::readCommand(
    char* buffer,
    size_t bufferSize
) {
    if (buffer == nullptr || bufferSize == 0) {
        return false;
    }

    bool commandAvailable = false;

    portENTER_CRITICAL(&bleMux);

    if (commandPending) {
        strncpy(
            buffer,
            commandBuffer,
            bufferSize - 1
        );

        buffer[bufferSize - 1] = '\0';

        commandPending = false;
        commandBuffer[0] = '\0';

        commandAvailable = true;
    }

    portEXIT_CRITICAL(&bleMux);

    return commandAvailable;
}

// Add a character to the outgoing response buffer.
size_t BLEManager::write(uint8_t character) {
    portENTER_CRITICAL(&bleMux);

    if (responseLength >= RESPONSE_BUFFER_SIZE - 1) {
        portEXIT_CRITICAL(&bleMux);
        return 0;
    }

    responseBuffer[responseLength++] =
        static_cast<char>(character);

    responseBuffer[responseLength] = '\0';

    portEXIT_CRITICAL(&bleMux);

    return 1;
}

// Send buffered response data through BLE notifications.
void BLEManager::flushResponse() {
    if (responseCharacteristic == nullptr || !isConnected()) {
        return;
    }

    while (true) {
        char chunk[MAX_NOTIFICATION_SIZE];
        uint16_t chunkLength = 0;

        // Get the next part of the response.
        portENTER_CRITICAL(&bleMux);

        if (responseLength == 0) {
            portEXIT_CRITICAL(&bleMux);
            break;
        }

        uint16_t negotiatedMTU = 23;

        if (server != nullptr) {
            negotiatedMTU = server->getPeerMTU(0);
        }

        uint16_t maxPayload =
            negotiatedMTU > 3 ? negotiatedMTU - 3 : 20;

        if (maxPayload > MAX_NOTIFICATION_SIZE) {
            maxPayload = MAX_NOTIFICATION_SIZE;
        }

        chunkLength = responseLength;

        if (chunkLength > maxPayload) {
            chunkLength = maxPayload;
        }

        memcpy(chunk, responseBuffer, chunkLength);

        memmove(
            responseBuffer,
            responseBuffer + chunkLength,
            responseLength - chunkLength
        );

        responseLength -= chunkLength;
        responseBuffer[responseLength] = '\0';

        portEXIT_CRITICAL(&bleMux);

        // Send notification.
        responseCharacteristic->setValue(
            reinterpret_cast<uint8_t*>(chunk),
            chunkLength
        );

        responseCharacteristic->notify();

        vTaskDelay(pdMS_TO_TICKS(10));

        if (!isConnected()) {
            break;
        }
    }
}

// Return BLE connection status.
bool BLEManager::isConnected() const {
    bool result;

    portENTER_CRITICAL(
        const_cast<portMUX_TYPE*>(&bleMux)
    );

    result = connected;

    portEXIT_CRITICAL(
        const_cast<portMUX_TYPE*>(&bleMux)
    );

    return result;
}
