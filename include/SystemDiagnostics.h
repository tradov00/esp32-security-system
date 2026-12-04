
#ifndef SYSTEM_DIAGNOSTICS_H
#define SYSTEM_DIAGNOSTICS_H

#include <Arduino.h>
#include <stdint.h>

class SystemDiagnostics {
public:
    bool begin(uint32_t watchdogTimeout = 10000);

    void feedWatchdog();

    void printDiagnostics(Print& output);

    bool isWatchdogReady() const;

private:
    uint32_t watchdogTimeoutMs = 10000;

    bool watchdogReady = false;
};

#endif
