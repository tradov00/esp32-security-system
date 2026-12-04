
#include <Arduino.h>

#include "SecuritySystem.h"

SecuritySystem securitySystem;

void setup() {
    Serial.begin(115200);

    delay(500);

    if (!securitySystem.begin()) {
        Serial.println(
            "ERROR: Security system initialization failed!"
        );
    }
}

void loop() {
    securitySystem.update();
}
