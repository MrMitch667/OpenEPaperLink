
#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "flasher.h"
#include "leds.h"
#include "settings.h"
#include "usbflasher.h"
#include "powermgt.h"

void setup() {
#if !defined(CONFIG_IDF_TARGET_ESP32C3)
    Serial.begin(115200);
    Serial.print(">\n");
#endif

    xTaskCreate(ledTask, "ledhandler", 2000, NULL, 2, NULL);
    vTaskDelay(10 / portTICK_PERIOD_MS);

    // this allows us to view the booting process. After the device showing up, you have 3 seconds to open a terminal on the COM port
    vTaskDelay(3000 / portTICK_PERIOD_MS);
#if !defined(CONFIG_IDF_TARGET_ESP32C3)
    // Specifically for the Mini-version (using an ESP32-S2), use another serial port for debug output.
    Serial0.begin(115200, SERIAL_8N1, 2, 3);
    Serial0.printf("Started debug output...\n");
    Serial0.setDebugOutput(true);
#endif

    // pinTest();
#if defined(FLASHER_USE_PSRAM)
    // The S2 Mini flasher build uses PSRAM for external-memory allocations.
    // Other targets (for example ESP32-C3 boards without PSRAM) can omit
    // FLASHER_USE_PSRAM and use the internal heap only.
    if (!psramInit()) {
        Serial.printf("This build expects PSRAM, but it could not be initialized. System halted.\n");
        while (1) {
            vTaskDelay(1000 / portTICK_PERIOD_MS);
        }
    }
    heap_caps_malloc_extmem_enable(64);
#endif

#if defined(FLASHER_EXT_POWER)
    int8_t powerPins2[] = FLASHER_EXT_POWER;
    powerControl(0, (uint8_t*)powerPins2, 4);
#endif

    // We'll need to start the 'usbflasher' task for boards with a second (USB) port. This can be used as a 'flasher' interface, using a python script on the host
#if defined(FLASHER_EXT_RESET) && (FLASHER_EXT_RESET >= 0)
    pinMode(FLASHER_EXT_RESET, OUTPUT);
    digitalWrite(FLASHER_EXT_RESET, HIGH);
#endif

    // pinMode(FLASHER_EXT_TEST, OUTPUT);
    // digitalWrite(FLASHER_EXT_TEST, HIGH);

    xTaskCreate(usbFlasherTask, "usbflasher", 10000, NULL, configMAX_PRIORITIES - 10, NULL);
}

void loop() {
    vTaskDelay(10000 / portTICK_PERIOD_MS);
}
