#include <Arduino.h>

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#include "USB.h"
USBCDC USBSerial;
#else
// ESP32-C3 exposes its native USB Serial/JTAG CDC port as Arduino Serial.
#define USBSerial Serial
#endif
#include "flasher.h"
#include "leds.h"
#include "powermgt.h"
#include "settings.h"
#include "swd.h"
#include "zbs_interface.h"
#include "cc_interface.h"

QueueHandle_t flasherCmdQueue;

uint32_t usbConnectedStartTime = 0;
bool serialPassthroughState = false;

#define FLASHER_WAIT_A 0
#define FLASHER_WAIT_T 1
#define FLASHER_WAIT_CMD 2
#define FLASHER_WAIT_LEN 3
#define FLASHER_WAIT_DATA 4
#define FLASHER_WAIT_CRCH 5
#define FLASHER_WAIT_CRCL 6

struct flasherCommand {
    uint8_t command = 0;
    uint32_t len = 0;
    uint8_t* data = nullptr;
};

#if defined(FLASHER_EXT_POWER)
int8_t powerPins2[] = FLASHER_EXT_POWER;
#endif

bool autoFlash(flasher* f) {
    f->getFirmwareMD5();

    if (f->findTagByMD5()) {
        // this tag currently contains original firmware, found its fingerprint
        USBSerial.printf("Found original firmware tag, recognized its fingerprint (%s)\n", f->md5char);
        f->readInfoBlock();
        f->getFirmwareMac();
        f->prepareInfoBlock();
        f->writeInfoBlock();
        USBSerial.printf("Attempting to perform a flash...\n");
        if (f->writeFlashFromPack("/Tag_FW_Pack.bin", f->tagtype)) {
            USBSerial.printf("Successfully flashed the tag!\n");
            return true;
        } else {
            USBSerial.printf("Couldn't flash the tag, for some reason...\n");
        }
    } else if (f->getInfoBlockMD5()) {
        // did find an infoblock MD5 that looks valid
        if (f->findTagByMD5()) {
            // did find the md5 in the database
            USBSerial.printf("Found an already-flashed tag, recognized its fingerprint (%s)\n", f->md5char);
            f->getInfoBlockMac();
            f->getInfoBlockType();
            f->readInfoBlock();
            USBSerial.printf("Attempting to perform a flash...\n");
            if (f->writeFlashFromPack("/Tag_FW_Pack.bin", f->tagtype)) {
                USBSerial.printf("Successfully flashed the tag!\n");
                return true;
            } else {
                USBSerial.printf("Couldn't flash the tag, for some reason...\n");
            }
        } else {
            // couldn't find the md5 from the infoblock
            USBSerial.printf("Found an already-flashed tag, but we couldn't find its fingerprint (%s) in the database\n", f->md5char);
            return false;
        }
    } else {
        // We couldn't recognize the tag from it's fingerprint...
        USBSerial.printf("Found a tag but didn't recognize its fingerprint\n", f->md5char);
        f->backupFlash();
        USBSerial.printf("Saved this MD5 binary to filesystem\n");
    }
    return false;
}

void sendFlasherAnswer(uint8_t answer_cmd, uint8_t* ans_buff, uint32_t len) {
    uint8_t* answer_buffer = (uint8_t*)calloc(3 + 2 + 2 + len + 2 + 13, 1);
    if (answer_buffer == nullptr) return;
    uint32_t CRC_value = 0xAB34;
    answer_buffer[0] = 'A';
    answer_buffer[1] = 'T';
    answer_buffer[2] = answer_cmd;
    CRC_value += answer_cmd;

    for (uint8_t c = 0; c < 4; c++) {
        answer_buffer[3 + c] = (uint8_t)(len >> (24 - (c * 8)));
        CRC_value += answer_buffer[3 + c];
    }

    for (int i = 0; i < len; i++) {
        answer_buffer[7 + i] = ans_buff[i];
        CRC_value += ans_buff[i];
    }

    answer_buffer[3 + 2 + 2 + len] = CRC_value >> 8;
    answer_buffer[3 + 2 + 2 + len + 1] = CRC_value;

    uint16_t totallen = 3 + 2 + 2 + len + 2;
    // USBSerial.write(answer_buffer, totallen);

    uint16_t offset = 0;
    while (totallen) {
        if (totallen > 256) {
            USBSerial.availableForWrite();
            USBSerial.write(answer_buffer + offset, 256);
            delay(1);
            offset += 256;
            totallen -= 256;
        } else {
            USBSerial.availableForWrite();
            USBSerial.write(answer_buffer + offset, totallen);
            delay(1);
            totallen = 0;
        }
    }

    // for(uint16_t c = 0; c< 3+2+2+len+2; c++){

    //}
    free(answer_buffer);
}

// Temporary protocol diagnostics exposed only by the simulator build.
struct SimUsbDiagnostics {
    uint32_t rxBytes = 0;
    uint32_t rxReadCalls = 0;
    uint32_t maxAvailable = 0;
    uint32_t maxRead = 0;
    uint32_t framesStarted = 0;
    uint32_t crcErrors = 0;
    uint32_t parserTimeouts = 0;
    uint32_t queueAccepted = 0;
    uint32_t queueFull = 0;
    uint32_t commandsProcessed = 0;
    uint32_t parserState = 0;
    uint32_t parserExpectedLen = 0;
    uint32_t parserDataIndex = 0;
    uint32_t parserCommand = 0;
    uint32_t parserLastByte = 0;
    uint32_t parserLastGapMs = 0;
    uint32_t timeoutState = 0;
    uint32_t timeoutExpectedLen = 0;
    uint32_t timeoutDataIndex = 0;
    uint32_t lastReadSize = 0;
    uint32_t maxReadGapMs = 0;
    uint32_t parserBytesProcessed = 0;
    uint32_t emptyReads = 0;
    uint32_t singleByteReads = 0;
};
static SimUsbDiagnostics simUsbDiag;

static void simDiagPut32(uint8_t* out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}


void flasherUartHandler(uint8_t* data, uint8_t len) {
    static struct flasherCommand* cmd;
    static uint8_t flasherSerialState = FLASHER_WAIT_A;
    static uint32_t flasherCmdDataIndex = 0;
    static uint16_t flasherCRC = 0xAB34;
    static uint32_t flasherLastCmd = 0;
    static uint8_t curLenIndex = 0;

    if ((flasherSerialState != FLASHER_WAIT_A) && (millis() - flasherLastCmd >= 225)) {
#if defined(FLASHER_SIMULATOR)
        simUsbDiag.parserTimeouts++;
        simUsbDiag.timeoutState = flasherSerialState;
        simUsbDiag.timeoutExpectedLen = (cmd != nullptr) ? cmd->len : 0;
        simUsbDiag.timeoutDataIndex = flasherCmdDataIndex;
        simUsbDiag.parserLastGapMs = millis() - flasherLastCmd;
#endif
        if (cmd != nullptr) {
            if (cmd->data != nullptr) free(cmd->data);
            delete cmd;
            cmd = nullptr;
        }
        flasherCmdDataIndex = 0;
        curLenIndex = 0;
        flasherSerialState = FLASHER_WAIT_A;
    }

    while (len--) {
        uint8_t usbbyte = *(data++);
        switch (flasherSerialState) {
            case FLASHER_WAIT_A:
                if (usbbyte == 'A') {
                    flasherSerialState = FLASHER_WAIT_T;
                    flasherLastCmd = millis();
                } else {
                    // enterConsoleMode();
                }
                break;
            case FLASHER_WAIT_T:
                if (usbbyte == 'T') {
                    flasherSerialState = FLASHER_WAIT_CMD;
                    cmd = new flasherCommand;
#if defined(FLASHER_SIMULATOR)
                    simUsbDiag.framesStarted++;
#endif
                    flasherCRC = 0xAB34;
                    flasherCmdDataIndex = 0;
                } else {
                    flasherSerialState = FLASHER_WAIT_A;
                }
                break;
            case FLASHER_WAIT_CMD:
                cmd->command = usbbyte;
                flasherCRC += usbbyte;
                flasherSerialState = FLASHER_WAIT_LEN;
                curLenIndex = 0;
                break;
            case FLASHER_WAIT_LEN:
                flasherCRC += usbbyte;
                cmd->len |= ((uint32_t)usbbyte) << (24 - (8 * curLenIndex));
                curLenIndex++;
                if (curLenIndex == sizeof(cmd->len)) {
                    if (cmd->len) {
                        // not 0
                        cmd->data = (uint8_t*)calloc(cmd->len, 1);
                        if (cmd->data == nullptr) {
                            delete cmd;
                            cmd = nullptr;
                            flasherSerialState = FLASHER_WAIT_A;
                            break;
                        }
                        flasherSerialState = FLASHER_WAIT_DATA;
                    } else {
                        // 0 len, so skip to CRC immediately
                        flasherSerialState = FLASHER_WAIT_CRCH;
                    }
                }
                break;
            case FLASHER_WAIT_DATA:
                flasherCRC += usbbyte;
                cmd->data[flasherCmdDataIndex++] = usbbyte;
                if (flasherCmdDataIndex == cmd->len) {
                    flasherSerialState = FLASHER_WAIT_CRCH;
                }
                break;
            case FLASHER_WAIT_CRCH:
                flasherCRC -= ((uint16_t)usbbyte << 8);
                flasherSerialState = FLASHER_WAIT_CRCL;
                break;
            case FLASHER_WAIT_CRCL:
                flasherCRC -= ((uint16_t)usbbyte);
                if (flasherCRC) {
#if defined(FLASHER_SIMULATOR)
                    simUsbDiag.crcErrors++;
#endif
                    if (cmd != nullptr) {
                        if (cmd->data != nullptr) free(cmd->data);
                        delete cmd;
                    }
                    cmd = nullptr;
                } else {
                    BaseType_t queuestatus = xQueueSend(flasherCmdQueue, &cmd, 0);
                    if (queuestatus == pdFALSE) {
#if defined(FLASHER_SIMULATOR)
                        simUsbDiag.queueFull++;
#endif
                        if (cmd->data != nullptr) free(cmd->data);
                        delete cmd;
                    } else {
#if defined(FLASHER_SIMULATOR)
                        simUsbDiag.queueAccepted++;
#endif
                    }
                    cmd = nullptr;
                }
                flasherSerialState = FLASHER_WAIT_A;
                break;
        }
#if defined(FLASHER_SIMULATOR)
        simUsbDiag.parserState = flasherSerialState;
        simUsbDiag.parserExpectedLen = (cmd != nullptr) ? cmd->len : 0;
        simUsbDiag.parserDataIndex = flasherCmdDataIndex;
        simUsbDiag.parserCommand = (cmd != nullptr) ? cmd->command : 0;
        simUsbDiag.parserLastByte = usbbyte;
        simUsbDiag.parserBytesProcessed++;
#endif
        // The timeout is an inter-byte timeout, not a whole-frame deadline.
        // Refresh it as each byte is consumed so large frames can span USB reads.
        if (flasherSerialState != FLASHER_WAIT_A) {
            flasherLastCmd = millis();
        }
    }
}

void resetFlasherState() {
    if (serialPassthroughState) {
        Serial1.end();
    }
    serialPassthroughState = false;
}

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
static void usbEventCallback(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    if (event_base == ARDUINO_USB_EVENTS) {
        arduino_usb_event_data_t* data = (arduino_usb_event_data_t*)event_data;
        switch (event_id) {
            case ARDUINO_USB_STARTED_EVENT:
                // Serial.println("USB PLUGGED");
                resetFlasherState();
                break;
            case ARDUINO_USB_STOPPED_EVENT:
                // Serial.println("USB UNPLUGGED");
                resetFlasherState();
                break;
            case ARDUINO_USB_SUSPEND_EVENT:
                // Serial.printf("USB SUSPENDED: remote_wakeup_en: %u\n", data->suspend.remote_wakeup_en);
                break;
            case ARDUINO_USB_RESUME_EVENT:
                // Serial.println("USB RESUMED");
                break;
            default:
                ets_printf("other USB event %d\n", event_id);
                break;
        }
    } else if (event_base == ARDUINO_USB_CDC_EVENTS) {
        arduino_usb_cdc_event_data_t* data = (arduino_usb_cdc_event_data_t*)event_data;
        switch (event_id) {
            case ARDUINO_USB_CDC_CONNECTED_EVENT:
                ets_printf("CDC CONNECTED\n");
                resetFlasherState();
                usbConnectedStartTime = millis();
                break;
            case ARDUINO_USB_CDC_DISCONNECTED_EVENT:
                ets_printf("CDC DISCONNECTED\n");
                //ESP.restart();
                resetFlasherState();
                break;
            case ARDUINO_USB_CDC_LINE_STATE_EVENT:
                ets_printf("CDC LINE STATE: dtr: %u, rts: %u\n", data->line_state.dtr, data->line_state.rts);
                if (data->line_state.dtr == 0) resetFlasherState();
                break;
            case ARDUINO_USB_CDC_LINE_CODING_EVENT:
                ets_printf("CDC LINE CODING: bit_rate: %u, data_bits: %u, stop_bits: %u, parity: %u\n", data->line_coding.bit_rate, data->line_coding.data_bits, data->line_coding.stop_bits, data->line_coding.parity);
                resetFlasherState();
                break;
            case ARDUINO_USB_CDC_RX_EVENT:
                // Serial.printf("CDC RX [%u]:", data->rx.len);
                {
                    uint8_t buf[data->rx.len];
                    size_t len = USBSerial.read(buf, data->rx.len);
                    if (serialPassthroughState) {
                        Serial0.printf("IN-size=%d\n", len);
                        Serial1.write(buf, len);
                        quickBlink(1);

                    } else {
                        flasherUartHandler(buf, len);
                    }
                }
                break;
            case ARDUINO_USB_CDC_RX_OVERFLOW_EVENT:
                // Serial.printf("CDC RX Overflow of %d bytes", data->rx_overflow.dropped_bytes);
                break;
            default:
                break;
        }
    }
}
#endif // !CONFIG_IDF_TARGET_ESP32C3

typedef enum {
    CMD_GET_VERSION = 1,
    CMD_RESET_ESP = 2,
    CMD_RESET = 11,
    CMD_SET_POWER = 13,
    CMD_SET_TESTP = 14,

    CMD_ERASE_FLASH = 26,
    CMD_ERASE_INFOPAGE = 27,
    CMD_ERASE_ALL = 28,
    CMD_SAVE_MAC_FROM_FW = 40,
    CMD_PASS_THROUGH = 50,

    CMD_SELECT_ZBS243 = 60,
    CMD_SELECT_NRF82511 = 61,
    CMD_SELECT_CC = 62,
    CMD_SELECT_EEPROM_PT = 69,

    CMD_SELECT_PORT = 70,

    CMD_READ_INFOPAGE = 80,
    CMD_READ_FLASH = 81,
    CMD_WRITE_INFOPAGE = 82,
    CMD_WRITE_FLASH = 83,
    CMD_AUTOFLASH = 87,
    CMD_COMPLETE = 88,
    CMD_READ_EEPROM = 90,
    CMD_WRITE_EEPROM = 91,
    CMD_SIM_DIAGNOSTICS = 99

} ZBS_UART_PROTO;
uint32_t FLASHER_VERSION = 0x00000032;

#define CONTROLLER_ZBS243 0
#define CONTROLLER_NRF82511 1
#define CONTROLLER_CC      2
uint8_t selectedController = 0;
uint8_t selectedFlasherPort;
uint32_t currentFlasherOffset = 0;
flasher* zbsflasherp;
nrfswd* nrfflasherp;
CC_interface *ccflasherp;

// Compile-time nRF simulator for safe USB protocol testing on the ESP32-C3.
// This backend never constructs nrfswd and therefore never configures or toggles SWD pins.
#if defined(FLASHER_SIMULATOR)
static constexpr uint32_t SIM_NRF_FLASH_SIZE = 64 * 1024;
static constexpr uint32_t SIM_NRF_PAGE_SIZE = 4096;
static constexpr uint32_t SIM_NRF_INFO_SIZE = 4096;
static uint8_t simNrfFlash[SIM_NRF_FLASH_SIZE];
static uint8_t simNrfInfo[SIM_NRF_INFO_SIZE];
static bool simNrfInitialized = false;


static void simNrfInit() {
    if (simNrfInitialized) return;
    memset(simNrfFlash, 0xFF, sizeof(simNrfFlash));
    memset(simNrfInfo, 0xFF, sizeof(simNrfInfo));
    const uint8_t flashSignature[] = {'S','I','M','N','R','F','5','2'};
    memcpy(simNrfFlash, flashSignature, sizeof(flashSignature));
    const uint8_t infoSignature[] = {'S','I','M','I','N','F','O'};
    memcpy(simNrfInfo, infoSignature, sizeof(infoSignature));
    simNrfInitialized = true;
}
static void simNrfErase(uint8_t* memory, uint32_t size) {
    memset(memory, 0xFF, size);
}
#endif

uint8_t waitSerialReply() {
    uint8_t cmd[4] = {0};
    uint32_t start = millis();
    while (millis() - start < 800) {
        while (uint16_t len = Serial1.available()) {
            uint8_t lastbyte = Serial1.read();
            // Serial0.write(lastbyte);
            for (uint8_t c = 0; c < 3; c++) {
                cmd[c] = cmd[c + 1];
            }
            cmd[3] = lastbyte;

            if (strncmp((const char*)cmd, "ACK>", 4) == 0) {
                return 1;
            }
            if (strncmp((const char*)cmd, "NOK>", 4) == 0) {
                return 2;
            }
        }
    }
    return 0;
}

void handleEepromRead() {
    uint8_t temp_buff[16];
    uint8_t* ebufferp;
    if (currentFlasherOffset == 256) {
        sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
    } else {
        for (uint8_t attempt = 0; attempt < 3; attempt++) {
            Serial1.print("LDE");
            Serial1.write((uint8_t)currentFlasherOffset & 0xFF);
            if (waitSerialReply() == 1) goto okayLDE;
        }
        sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
        return;
    okayLDE:
        for (uint8_t attempt = 0; attempt < 3; attempt++) {
            Serial1.print("<D<");
            if (waitSerialReply() == 1) goto okayData;
        }
        sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
        return;
    okayData:
        ebufferp = (uint8_t*)malloc(4100);
        if (ebufferp == nullptr) return;
        uint16_t left = 4100;
        uint8_t* curpointer = ebufferp;
        uint32_t start = millis();
        while (left && (millis() - start < 500)) {
            if (uint16_t len = Serial1.available()) {
                if (len > left) len = left;
                Serial1.read(curpointer, len);
                curpointer += len;
                left -= len;
            }
        }
        uint16_t sum = *((uint16_t*)(ebufferp + 2));
        uint16_t sum2 = 0;
        uint16_t structlen = *((uint16_t*)ebufferp);

        for (uint16_t c = 0; c < 4096; c++) {
            sum2 += ebufferp[4 + c];
        }
        if (sum != sum2) {
            Serial0.printf("CRC FAIL! 0x%04X\n", sum2);
            goto okayLDE;
        }

        sendFlasherAnswer(CMD_READ_EEPROM, ebufferp + 4, 4096);
        free(ebufferp);
        currentFlasherOffset++;
    }
}

void handleEepromWrite(uint8_t* data) {
    uint8_t* buffer = (uint8_t*)malloc(4100);
    uint16_t* bsize = (uint16_t*)(buffer);
    uint16_t* checksum = (uint16_t*)(buffer + 2);
    *bsize = 4096;
    *checksum = 0;
    memcpy(buffer + 4, data, 4096);
    for (uint16_t c = 4; c < 4100; c++) {
        *checksum += buffer[c];
    }
startEepromSend:
    Serial0.print("here.\n");
    Serial1.print(">D>");
    if (waitSerialReply() == 1) goto okaySend;
    sendFlasherAnswer(CMD_COMPLETE, buffer, 1);
    free(buffer);
    return;
okaySend:
    for (uint16_t c = 0; c < 4100; c++) {
        Serial1.write(buffer[c] ^ 0xAA);
    }
    Serial1.print("-----");

    if (waitSerialReply() != 1) goto startEepromSend;
attemptWriteEEP:
    Serial1.print("STE");
    Serial1.write((uint8_t)currentFlasherOffset & 0xFF);
    if (waitSerialReply() != 1) goto attemptWriteEEP;
    currentFlasherOffset++;
    sendFlasherAnswer(CMD_WRITE_EEPROM, buffer, 1);
    free(buffer);
}

void processFlasherCommand(struct flasherCommand* cmd) {
#if defined(FLASHER_SIMULATOR)
    simUsbDiag.commandsProcessed++;
#endif
    uint8_t* tempbuffer;
    uint8_t temp_buff[16];
    uint32_t spi_speed = 0;
    uint8_t powerPinCount = 1;
    static uint32_t curspeed = 0;

    switch (cmd->command) {
#if defined(FLASHER_SIMULATOR)
        case CMD_SIM_DIAGNOSTICS: {
            uint8_t diagnostics[96];
            simDiagPut32(diagnostics + 0, simUsbDiag.rxBytes);
            simDiagPut32(diagnostics + 4, simUsbDiag.rxReadCalls);
            simDiagPut32(diagnostics + 8, simUsbDiag.maxAvailable);
            simDiagPut32(diagnostics + 12, simUsbDiag.maxRead);
            simDiagPut32(diagnostics + 16, simUsbDiag.framesStarted);
            simDiagPut32(diagnostics + 20, simUsbDiag.crcErrors);
            simDiagPut32(diagnostics + 24, simUsbDiag.parserTimeouts);
            simDiagPut32(diagnostics + 28, simUsbDiag.queueAccepted);
            simDiagPut32(diagnostics + 32, simUsbDiag.queueFull);
            simDiagPut32(diagnostics + 36, simUsbDiag.commandsProcessed);
            simDiagPut32(diagnostics + 40, simUsbDiag.parserState);
            simDiagPut32(diagnostics + 44, simUsbDiag.parserExpectedLen);
            simDiagPut32(diagnostics + 48, simUsbDiag.parserDataIndex);
            simDiagPut32(diagnostics + 52, simUsbDiag.parserCommand);
            simDiagPut32(diagnostics + 56, simUsbDiag.parserLastByte);
            simDiagPut32(diagnostics + 60, simUsbDiag.parserLastGapMs);
            simDiagPut32(diagnostics + 64, simUsbDiag.timeoutState);
            simDiagPut32(diagnostics + 68, simUsbDiag.timeoutExpectedLen);
            simDiagPut32(diagnostics + 72, simUsbDiag.timeoutDataIndex);
            simDiagPut32(diagnostics + 76, simUsbDiag.lastReadSize);
            simDiagPut32(diagnostics + 80, simUsbDiag.maxReadGapMs);
            simDiagPut32(diagnostics + 84, simUsbDiag.parserBytesProcessed);
            simDiagPut32(diagnostics + 88, simUsbDiag.emptyReads);
            simDiagPut32(diagnostics + 92, simUsbDiag.singleByteReads);
            sendFlasherAnswer(cmd->command, diagnostics, sizeof(diagnostics));
            break;
        }
#endif
        case CMD_GET_VERSION:
            temp_buff[0] = FLASHER_VERSION >> 24;
            temp_buff[1] = FLASHER_VERSION >> 16;
            temp_buff[2] = FLASHER_VERSION >> 8;
            temp_buff[3] = FLASHER_VERSION;
            sendFlasherAnswer(cmd->command, temp_buff, 4);
            break;
        case CMD_RESET_ESP:
            sendFlasherAnswer(cmd->command, NULL, 0);
            delay(100);
            ESP.restart();
            break;
        case CMD_SET_POWER:
#if defined(FLASHER_EXT_POWER)
            powerControl(cmd->data[0], (uint8_t*)powerPins2, 4);
#endif
            sendFlasherAnswer(CMD_SET_POWER, NULL, 0);
            break;
        case CMD_SET_TESTP:
#if defined(FLASHER_EXT_TEST) && (FLASHER_EXT_TEST >= 0)
            pinMode(FLASHER_EXT_TEST, OUTPUT);
            digitalWrite(FLASHER_EXT_TEST, cmd->data[0]);
#endif
            sendFlasherAnswer(CMD_SET_TESTP, NULL, 0);
            break;
        case CMD_RESET:
#if defined(FLASHER_SIMULATOR)
            if (selectedController == CONTROLLER_NRF82511) {
                selectedController = CONTROLLER_ZBS243;
                sendFlasherAnswer(CMD_RESET, NULL, 0);
                break;
            }
#endif
            if (zbsflasherp != nullptr) {
                zbsflasherp->zbs->reset();
                delete zbsflasherp;
                zbsflasherp = nullptr;
            } else if (nrfflasherp != nullptr) {
                nrfflasherp->nrf_soft_reset();
                delete nrfflasherp;
                nrfflasherp = nullptr;
            } else if (ccflasherp != nullptr) {
                ccflasherp->reset_cc();
                delete ccflasherp;
                ccflasherp = nullptr;
            } else {
#if defined(FLASHER_EXT_RESET) && (FLASHER_EXT_RESET >= 0)
                pinMode(FLASHER_EXT_RESET, OUTPUT);
                digitalWrite(FLASHER_EXT_RESET, LOW);
                vTaskDelay(200 / portTICK_PERIOD_MS);
                digitalWrite(FLASHER_EXT_RESET, HIGH);
#endif
            }
            sendFlasherAnswer(CMD_RESET, NULL, 0);
            break;
        case CMD_ERASE_FLASH:
#if defined(FLASHER_SIMULATOR)
            if (selectedController == CONTROLLER_NRF82511) {
                simNrfInit(); simNrfErase(simNrfFlash, sizeof(simNrfFlash));
                currentFlasherOffset = 0;
                sendFlasherAnswer(CMD_ERASE_FLASH, NULL, 0);
                break;
            }
#endif
            if (selectedController == CONTROLLER_NRF82511) {
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                zbsflasherp->zbs->erase_flash();
            } else if (selectedController == CONTROLLER_CC) {
                if (ccflasherp == nullptr) return;
                ccflasherp->erase_chip();
            }
            sendFlasherAnswer(CMD_ERASE_FLASH, NULL, 0);
            break;
        case CMD_ERASE_INFOPAGE:
#if defined(FLASHER_SIMULATOR)
            if (selectedController == CONTROLLER_NRF82511) {
                simNrfInit(); simNrfErase(simNrfInfo, sizeof(simNrfInfo));
                currentFlasherOffset = 0;
                sendFlasherAnswer(CMD_ERASE_INFOPAGE, NULL, 0);
                break;
            }
#endif
            if (selectedController == CONTROLLER_NRF82511) {
                if (nrfflasherp == nullptr) return;
                nrfflasherp->erase_uicr();
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                zbsflasherp->zbs->erase_infoblock();
            }
            sendFlasherAnswer(CMD_ERASE_INFOPAGE, NULL, 0);
            break;
        case CMD_ERASE_ALL:
#if defined(FLASHER_SIMULATOR)
            if (selectedController == CONTROLLER_NRF82511) {
                simNrfInit(); simNrfErase(simNrfFlash, sizeof(simNrfFlash)); simNrfErase(simNrfInfo, sizeof(simNrfInfo));
                currentFlasherOffset = 0;
                sendFlasherAnswer(CMD_ERASE_ALL, NULL, 0);
                break;
            }
#endif
            if (selectedController == CONTROLLER_NRF82511) {
                if (nrfflasherp == nullptr) return;
                nrfflasherp->nrf_erase_all();
            } else if (selectedController == CONTROLLER_CC) {
               if (ccflasherp == nullptr) return;
                ccflasherp->erase_chip();
            }
            sendFlasherAnswer(CMD_ERASE_ALL, NULL, 0);
            break;
        case CMD_SELECT_PORT:
            selectedFlasherPort = cmd->data[0];
            // Serial.printf("Port selected = %d\n", cmd->data[0]);
            break;
        case CMD_SELECT_ZBS243:
#if !defined(CONFIG_IDF_TARGET_ESP32C3)
            zbsflasherp = new flasher;
            temp_buff[0] = zbsflasherp->connectTag(selectedFlasherPort);
            currentFlasherOffset = 0;
            selectedController = CONTROLLER_ZBS243;
#else
            temp_buff[0] = 0; // This C3 build has no ZBS SPI wiring.
#endif
            sendFlasherAnswer(CMD_SELECT_ZBS243, temp_buff, 1);
            break;
        case CMD_SELECT_CC:
#if !defined(CONFIG_IDF_TARGET_ESP32C3)
            ccflasherp = new CC_interface;
            ccflasherp->begin(FLASHER_EXT_CLK,FLASHER_EXT_MISO,FLASHER_EXT_RESET);
            temp_buff[0] = 1;
            currentFlasherOffset = 0;
            selectedController = CONTROLLER_CC;
#else
            temp_buff[0] = 0; // This C3 build is configured for nRF SWD only.
#endif
            sendFlasherAnswer(CMD_SELECT_CC, temp_buff, 1);
            break;
        case CMD_SELECT_NRF82511:
#if defined(FLASHER_SIMULATOR)
            // Report connected/unlocked without touching physical SWD pins.
            simNrfInit();
            temp_buff[0] = 1;
#else
            // powerControl(true, (uint8_t*)powerPins2, 4);
            nrfflasherp = new nrfswd(FLASHER_EXT_MISO, FLASHER_EXT_CLK);
            nrfflasherp->showDebug = false;
            nrfflasherp->init();
            temp_buff[0] = nrfflasherp->isConnected ? (nrfflasherp->isLocked ? 2 : 1) : 0;
#endif
            sendFlasherAnswer(CMD_SELECT_NRF82511, temp_buff, 1);
            currentFlasherOffset = 0;
            selectedController = CONTROLLER_NRF82511;
            break;
        case CMD_SELECT_EEPROM_PT:
            currentFlasherOffset = 0;
            Serial1.begin(115200, SERIAL_8N1, FLASHER_EXT_RXD, FLASHER_EXT_TXD);
            delay(50);
            sendFlasherAnswer(CMD_SELECT_EEPROM_PT, NULL, 0);
            break;
        case CMD_READ_EEPROM:
            handleEepromRead();
            break;
        case CMD_WRITE_EEPROM:
            handleEepromWrite(cmd->data);
            break;
        case CMD_READ_FLASH:
            uint8_t* bufferp;
            uint32_t cur_len;
            if (selectedController == CONTROLLER_NRF82511) {
#if defined(FLASHER_SIMULATOR)
                simNrfInit();
                if (currentFlasherOffset >= SIM_NRF_FLASH_SIZE) sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                else {
                    uint32_t n = min((uint32_t)256, SIM_NRF_FLASH_SIZE - currentFlasherOffset);
                    bufferp = (uint8_t*)malloc(n); if (!bufferp) return;
                    memcpy(bufferp, simNrfFlash + currentFlasherOffset, n);
                    currentFlasherOffset += n; sendFlasherAnswer(CMD_READ_FLASH, bufferp, n); free(bufferp);
                }
#else
                if (nrfflasherp == nullptr) return;
                if (currentFlasherOffset >= nrfflasherp->nrf_info.flash_size) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    bufferp = (uint8_t*)malloc(256);
                    if (bufferp == nullptr) return;
                    cur_len = (nrfflasherp->nrf_info.flash_size - currentFlasherOffset >= 256) ? 256 : nrfflasherp->nrf_info.flash_size - currentFlasherOffset;
                    nrfflasherp->nrf_read_bank(currentFlasherOffset, (uint32_t*)bufferp, cur_len);
                    currentFlasherOffset += cur_len;
                    sendFlasherAnswer(CMD_READ_FLASH, bufferp, cur_len);
                    if (bufferp != nullptr) free(bufferp);
                }
#endif
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                if (currentFlasherOffset >= 65536) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    bufferp = (uint8_t*)malloc(256);
                    if (bufferp == nullptr) return;
                    cur_len = (65536 - currentFlasherOffset >= 256) ? 256 : 65536 - currentFlasherOffset;
                    zbsflasherp->readBlock(currentFlasherOffset, bufferp, cur_len, false);
                    currentFlasherOffset += cur_len;
                    sendFlasherAnswer(CMD_READ_FLASH, bufferp, cur_len);
                    if (bufferp != nullptr) free(bufferp);
                }
            } else if (selectedController == CONTROLLER_CC) {
                if (ccflasherp == nullptr) return;
                if (currentFlasherOffset >= 32768) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                   bufferp = (uint8_t*)malloc(256);
                   if (bufferp == nullptr) return;
                   cur_len = (32768 - currentFlasherOffset >= 256) ? 256 : 32768 - currentFlasherOffset;
                   ccflasherp->read_code_memory(currentFlasherOffset,cur_len,bufferp);
                   currentFlasherOffset += cur_len;
                   sendFlasherAnswer(CMD_READ_FLASH, bufferp, cur_len);
                   free(bufferp);
                }
            } else {
                Serial0.printf("No controller type selected\n");
            }
            break;
        case CMD_READ_INFOPAGE:
            uint8_t* ibufferp;
            uint32_t icur_len;
            if (selectedController == CONTROLLER_NRF82511) {
#if defined(FLASHER_SIMULATOR)
                simNrfInit();
                if (currentFlasherOffset >= SIM_NRF_INFO_SIZE) sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                else {
                    uint32_t n = min((uint32_t)256, SIM_NRF_INFO_SIZE - currentFlasherOffset);
                    ibufferp = (uint8_t*)malloc(n); if (!ibufferp) return;
                    memcpy(ibufferp, simNrfInfo + currentFlasherOffset, n);
                    currentFlasherOffset += n; sendFlasherAnswer(CMD_READ_INFOPAGE, ibufferp, n); free(ibufferp);
                }
#else
                if (nrfflasherp == nullptr) return;
                if (currentFlasherOffset >= 4096) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    ibufferp = (uint8_t*)malloc(256);
                    if (ibufferp == nullptr) return;
                    icur_len = (4096 - currentFlasherOffset >= 256) ? 256 : 4096 - currentFlasherOffset;
                    nrfflasherp->nrf_read_bank(0x10001000 + currentFlasherOffset, (uint32_t*)ibufferp, icur_len);
                    currentFlasherOffset += icur_len;
                    sendFlasherAnswer(CMD_READ_INFOPAGE, ibufferp, icur_len);
                    if (ibufferp != nullptr) free(ibufferp);
                }
#endif
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                if (currentFlasherOffset >= 256) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    ibufferp = (uint8_t*)malloc(256);
                    if (ibufferp == nullptr) return;
                    icur_len = (1024 - currentFlasherOffset >= 256) ? 256 : 1024 - currentFlasherOffset;
                    zbsflasherp->readBlock(currentFlasherOffset, ibufferp, icur_len, true);
                    currentFlasherOffset += icur_len;
                    sendFlasherAnswer(CMD_READ_INFOPAGE, ibufferp, icur_len);
                    if (ibufferp != nullptr) free(ibufferp);
                }
            }
            break;
        case CMD_WRITE_FLASH:
            if (selectedController == CONTROLLER_NRF82511) {
#if defined(FLASHER_SIMULATOR)
                simNrfInit();
                if (!cmd->len || currentFlasherOffset >= SIM_NRF_FLASH_SIZE || cmd->len > SIM_NRF_FLASH_SIZE - currentFlasherOffset)
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                else {
                    // Match the real backend: erase only when the write reaches a page boundary.
                    for (uint32_t address = currentFlasherOffset; address < currentFlasherOffset + cmd->len;) {
                        if (address % SIM_NRF_PAGE_SIZE == 0) {
                            memset(simNrfFlash + address, 0xFF, SIM_NRF_PAGE_SIZE);
                            address += SIM_NRF_PAGE_SIZE;
                        } else {
                            ++address;
                        }
                    }
                    memcpy(simNrfFlash + currentFlasherOffset, cmd->data, cmd->len);
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_FLASH, NULL, 0);
                }
#else
                if (nrfflasherp == nullptr) return;
                if (currentFlasherOffset >= nrfflasherp->nrf_info.flash_size) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    for (uint32_t c = currentFlasherOffset; c < (currentFlasherOffset + cmd->len);) {
                        // very ugly and naive way to find out what page we're in, and erase all relevant pages before writing
                        if (c % nrfflasherp->nrf_info.codepage_size == 0) {
                            nrfflasherp->erase_page(c);
                            // Serial.printf("Erasing page %lu\n", c);
                            c += nrfflasherp->nrf_info.codepage_size;
                        } else {
                            c++;
                        }
                    }
                    nrfflasherp->nrf_write_bank(currentFlasherOffset, (uint32_t*)cmd->data, cmd->len);
                    // Serial.printf("wrote page to nrf\n");
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_FLASH, NULL, 0);
                }
#endif
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                if (currentFlasherOffset >= 65536) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    zbsflasherp->writeBlock(currentFlasherOffset, cmd->data, cmd->len, false);
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_FLASH, NULL, 0);
                }
            } else if (selectedController == CONTROLLER_CC) {
               if (currentFlasherOffset >= 32768) {
                   sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
               } else {
                  if (ccflasherp == nullptr) return;
                   ccflasherp->write_code_memory(currentFlasherOffset, cmd->data, cmd->len);
                   currentFlasherOffset += cmd->len;
                   sendFlasherAnswer(CMD_WRITE_FLASH, NULL, 0);
               }
            }
            break;
        case CMD_WRITE_INFOPAGE:
            if (selectedController == CONTROLLER_NRF82511) {
#if defined(FLASHER_SIMULATOR)
                simNrfInit();
                if (!cmd->len || currentFlasherOffset >= SIM_NRF_INFO_SIZE || cmd->len > SIM_NRF_INFO_SIZE - currentFlasherOffset)
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                else {
                    memcpy(simNrfInfo + currentFlasherOffset, cmd->data, cmd->len);
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_INFOPAGE, NULL, 0);
                }
#else
                if (nrfflasherp == nullptr) return;
                if (currentFlasherOffset >= 4096) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    nrfflasherp->nrf_write_bank(0x10001000 + currentFlasherOffset, (uint32_t*)cmd->data, cmd->len);
                    // Serial.printf("wrote page to nrf\n");
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_INFOPAGE, NULL, 0);
                }
#endif
            } else if (selectedController == CONTROLLER_ZBS243) {
                if (zbsflasherp == nullptr) return;
                if (currentFlasherOffset >= 1024) {
                    sendFlasherAnswer(CMD_COMPLETE, temp_buff, 1);
                } else {
                    zbsflasherp->writeBlock(currentFlasherOffset, cmd->data, cmd->len, true);
                    currentFlasherOffset += cmd->len;
                    sendFlasherAnswer(CMD_WRITE_INFOPAGE, NULL, 0);
                }
            }
            break;
        case CMD_PASS_THROUGH:
            Serial1.begin(115200, SERIAL_8N1, FLASHER_EXT_RXD, FLASHER_EXT_TXD);
            USBSerial.println(">>>");
            serialPassthroughState = true;
            break;
        case CMD_AUTOFLASH:
            if (selectedController == CONTROLLER_ZBS243) {
                autoFlash(zbsflasherp);
                zbsflasherp->zbs->reset();
                delete zbsflasherp;
                zbsflasherp = 0;
                USBSerial.write(0x04);
            } else {
                USBSerial.println("Not yet implemented!");
            }
            break;
    }
}

uint32_t lastCmdTimeStamp = 0;
#define USBFLASHER_CONNECTION_TIMEOUT 5000
void flasherCommandTimeout() {
    // this is triggered if no command has been received for a couple of seconds; this makes sure everything is cleaned up when the USB connection is lost
    if (zbsflasherp != nullptr) {
        delete zbsflasherp;
        zbsflasherp = nullptr;
    }
    if (nrfflasherp != nullptr) {
        delete nrfflasherp;
        nrfflasherp = nullptr;
    }
    if (ccflasherp != nullptr) {
        delete ccflasherp;
        ccflasherp = nullptr;
    }
    lastCmdTimeStamp = 0;
}

void tagDebugPassthrough() {
    uint16_t len = Serial1.available();
    if (len > 0) {
        Serial0.printf("OUT-size=%d\n", len);
        uint8_t* buf = (uint8_t*)malloc(len);
        Serial1.read(buf, len);
        USBSerial.write(buf, len);
        free(buf);
    }
}

// The command worker may spend a significant amount of time in SWD operations.
// Keep it separate from USB reception so the C3 continues draining the USB
// Serial/JTAG RX FIFO while a flash/erase command is being executed.
#if defined(CONFIG_IDF_TARGET_ESP32C3)
static void flasherCommandTask(void* parameter) {
    struct flasherCommand* cmd = nullptr;

    while (true) {
        BaseType_t queuereceive = xQueueReceive(
            flasherCmdQueue, &cmd, 1000 / portTICK_PERIOD_MS
        );

        if (queuereceive == pdTRUE) {
            processFlasherCommand(cmd);
            lastCmdTimeStamp = millis();

            if (cmd->data != nullptr) {
                free(cmd->data);
            }
            delete cmd;
        } else if (lastCmdTimeStamp) {
            if (millis() - lastCmdTimeStamp > USBFLASHER_CONNECTION_TIMEOUT) {
                flasherCommandTimeout();
            }
        }
    }
}
#endif

void usbFlasherTask(void* parameter) {
    flasherCmdQueue = xQueueCreate(10, sizeof(struct flasherCommand*));
    if (flasherCmdQueue == nullptr) {
        // There is no useful recovery path without the command queue.
        while (true) {
            vTaskDelay(1000 / portTICK_PERIOD_MS);
        }
    }

#if ARDUINO_USB_MODEflash
#warning Wrong USB mode is in use, check settings in platformio.ini
#endif
#if defined(CONFIG_IDF_TARGET_ESP32C3)
    // The C3 uses its fixed-function USB Serial/JTAG peripheral. Arduino
    // Serial is mapped to this interface by ARDUINO_USB_CDC_ON_BOOT.
    USBSerial.begin(115200);
    USBSerial.setTimeout(1000);

    // USB RX runs at a higher priority than the command worker. It never runs
    // SWD operations, waits for a command response, or performs flash erases.
    // This keeps incoming USB frames moving even when the target is slow.
    if (xTaskCreate(
            flasherCommandTask,
            "flasher_cmd",
            8192,
            nullptr,
            configMAX_PRIORITIES - 11,
            nullptr
        ) != pdPASS) {
        while (true) {
            vTaskDelay(1000 / portTICK_PERIOD_MS);
        }
    }

    uint8_t passthroughBuf[64];
    uint8_t passthroughLen = 0;
#if defined(FLASHER_SIMULATOR)
    uint32_t lastUsbReadMs = 0;
#endif

    while (true) {
        bool receivedAny = false;

        // Drain all bytes already buffered by the USB Serial/JTAG driver.
        // Read one byte at a time: Stream::read(buffer, len) can wait for the
        // full requested count and block this high-priority receive task.
        while (USBSerial.available() > 0) {
#if defined(FLASHER_SIMULATOR)
            const size_t availableBeforeRead = USBSerial.available();
            if (availableBeforeRead > simUsbDiag.maxAvailable) {
                simUsbDiag.maxAvailable = (uint32_t)availableBeforeRead;
            }
#endif
            const int received = USBSerial.read();
            if (received < 0) {
#if defined(FLASHER_SIMULATOR)
                simUsbDiag.emptyReads++;
#endif
                break;
            }
            receivedAny = true;

#if defined(FLASHER_SIMULATOR)
            const uint32_t now = millis();
            if (lastUsbReadMs != 0) {
                const uint32_t readGap = now - lastUsbReadMs;
                if (readGap > simUsbDiag.maxReadGapMs) {
                    simUsbDiag.maxReadGapMs = readGap;
                }
            }
            lastUsbReadMs = now;
            simUsbDiag.rxBytes++;
            simUsbDiag.rxReadCalls++;
            simUsbDiag.singleByteReads++;
            simUsbDiag.lastReadSize = 1;
            if (simUsbDiag.maxRead < 1) simUsbDiag.maxRead = 1;
#endif

            if (serialPassthroughState) {
                passthroughBuf[passthroughLen++] = (uint8_t)received;
                if (passthroughLen == sizeof(passthroughBuf)) {
                    Serial1.write(passthroughBuf, passthroughLen);
                    passthroughLen = 0;
                }
            } else {
                const uint8_t rxbyte = (uint8_t)received;
                flasherUartHandler((uint8_t*)&rxbyte, 1);
            }
        }

        if (passthroughLen > 0) {
            Serial1.write(passthroughBuf, passthroughLen);
            passthroughLen = 0;
        }

        if (serialPassthroughState) {
            tagDebugPassthrough();
        }

        // Yield when the USB RX buffer is empty. This lets the lower-priority
        // command worker run without delaying the next USB packet.
        if (!receivedAny) {
            vTaskDelay(1 / portTICK_PERIOD_MS);
        }
    }
#else
    USB.onEvent(usbEventCallback);
    USBSerial.onEvent(usbEventCallback);
    USBSerial.setTimeout(1000);
    USB.begin();
    USBSerial.begin();

    // On USB-OTG targets, CDC RX events feed the parser and this task remains
    // the command worker, preserving the existing S2 behaviour.
    struct flasherCommand* cmd = nullptr;
    while (true) {
        while (serialPassthroughState) {
            tagDebugPassthrough();
            vTaskDelay(1 / portTICK_PERIOD_MS);
        }

        BaseType_t queuereceive = xQueueReceive(
            flasherCmdQueue, &cmd, 1000 / portTICK_PERIOD_MS
        );
        if (queuereceive == pdTRUE) {
            processFlasherCommand(cmd);
            lastCmdTimeStamp = millis();
            if (cmd->data != nullptr) {
                free(cmd->data);
            }
            delete cmd;
        } else if (lastCmdTimeStamp) {
            if (millis() - lastCmdTimeStamp > USBFLASHER_CONNECTION_TIMEOUT) {
                flasherCommandTimeout();
            }
        }
    }
#endif
}
