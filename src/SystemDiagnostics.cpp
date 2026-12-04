
#include "SystemDiagnostics.h"

#include <esp_task_wdt.h>
#include <esp_err.h>
#include <esp_system.h>

// Initialize the Task Watchdog Timer.

bool SystemDiagnostics::begin(uint32_t watchdogTimeout) {
    watchdogTimeoutMs = watchdogTimeout;

    esp_task_wdt_config_t config = {};

    config.timeout_ms = watchdogTimeoutMs;
    config.idle_core_mask = 0;
    config.trigger_panic = true;

    // Arduino framework usually initializes the watchdog first.
    // Try reconfiguring it before attempting initialization.
    esp_err_t result = esp_task_wdt_reconfigure(&config);

    if (result == ESP_ERR_INVALID_STATE) {
        result = esp_task_wdt_init(&config);
    }

    if (result != ESP_OK) {
        Serial.print("Watchdog initialization failed: ");
        Serial.println(esp_err_to_name(result));

        watchdogReady = false;
        return false;
    }

    // Check whether the current task is already registered.
    result = esp_task_wdt_status(nullptr);

    if (result == ESP_ERR_NOT_FOUND) {
        result = esp_task_wdt_add(nullptr);
    }

    if (result != ESP_OK) {
        Serial.print("Watchdog task registration failed: ");
        Serial.println(esp_err_to_name(result));

        watchdogReady = false;
        return false;
    }

    watchdogReady = true;

    Serial.println("Task Watchdog: ACTIVE");
    Serial.print("Watchdog timeout: ");
    Serial.print(watchdogTimeoutMs / 1000);
    Serial.println(" seconds");

    return true;
}


// Reset the watchdog timer.
void SystemDiagnostics::feedWatchdog() {
    if (!watchdogReady) {
        return;
    }

    esp_err_t result = esp_task_wdt_reset();

    if (result != ESP_OK) {
        Serial.print("Watchdog reset failed: ");
        Serial.println(esp_err_to_name(result));
    }
}

// Print system diagnostic information.
void SystemDiagnostics::printDiagnostics(Print& output) {
    output.println();
    output.println("========== SYSTEM DIAGNOSTICS ==========");

    output.print("Free heap: ");
    output.print(ESP.getFreeHeap());
    output.println(" bytes");

    output.print("Minimum free heap: ");
    output.print(ESP.getMinFreeHeap());
    output.println(" bytes");

    output.print("CPU frequency: ");
    output.print(ESP.getCpuFreqMHz());
    output.println(" MHz");

    output.print("Flash size: ");
    output.print(ESP.getFlashChipSize() / (1024 * 1024));
    output.println(" MB");

    output.print("Chip model: ");
    output.println(ESP.getChipModel());

    output.print("Chip revision: ");
    output.println(ESP.getChipRevision());

    output.print("Uptime: ");
    output.print(millis() / 1000);
    output.println(" seconds");

    output.print("Watchdog: ");
    output.println(watchdogReady ? "ACTIVE" : "INACTIVE");

    output.println("========================================");
}

// Return watchdog initialization status.
bool SystemDiagnostics::isWatchdogReady() const {
    return watchdogReady;
}
