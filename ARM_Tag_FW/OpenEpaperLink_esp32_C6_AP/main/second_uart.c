#include <esp_mac.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include "driver/gpio.h"
#if defined(CONFIG_OEPL_USB_SERIAL_JTAG) && CONFIG_OEPL_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "freertos/stream_buffer.h"
#else
#include "driver/uart.h"
#include "freertos/queue.h"
#endif
#include "esp_err.h"
#include "esp_event.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_phy_init.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "main.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "proto.h"
#include "sdkconfig.h"
#include "soc/uart_struct.h"
#ifdef CONFIG_IDF_TARGET_ESP32C6
#include "soc/lp_uart_reg.h"
#endif
static const char *TAG = "SECOND_UART";
#include "second_uart.h"
#include "radio.h"

// One receive buffer: the driver's. The main loop reads it directly (uartRead), woken by the
// transport task. 4 KB holds 20 ms at 2 Mbaud on UART and absorbs USB host scheduling jitter.
#define RX_BUF_SIZE 4096
#define TX_BUF_SIZE 2048
volatile uint32_t uartOverflows = 0;

#if defined(CONFIG_OEPL_USB_SERIAL_JTAG) && CONFIG_OEPL_USB_SERIAL_JTAG
static StreamBufferHandle_t usbRxStream;
static void usb_event_task(void *pvParameters);

void init_second_uart() {
    usb_serial_jtag_driver_config_t usb_config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb_config.rx_buffer_size = RX_BUF_SIZE;
    usb_config.tx_buffer_size = TX_BUF_SIZE;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    ESP_LOGI(TAG, "Native USB Serial/JTAG transport enabled");
    usbRxStream = xStreamBufferCreate(RX_BUF_SIZE, 1);
    configASSERT(usbRxStream != NULL);
    xTaskCreate(usb_event_task, "usb_event_task", 3072, NULL, 12, NULL);
}

void uart_switch_speed(int baudrate) {
    // USB Serial/JTAG is packet based; the host's serial baud setting has no effect.
    (void)baudrate;
}

void uartTx(uint8_t data) {
    uartWrite(&data, 1);
}

void uartWrite(const uint8_t *data, size_t len) {
    if (len && usb_serial_jtag_write_bytes(data, len, pdMS_TO_TICKS(100)) != (int)len) {
        ESP_LOGW(TAG, "USB TX buffer full; %u bytes not queued", (unsigned)len);
    }
}

int uartRead(uint8_t *buf, int max) {
    if (max <= 0 || usbRxStream == NULL) return 0;
    return (int)xStreamBufferReceive(usbRxStream, buf, (size_t)max, 0);
}

void uartFlushInput() {
    if (usbRxStream != NULL) xStreamBufferReset(usbRxStream);
}

// The USB driver owns its RX ring buffer. This task transfers bytes into the stream buffer
// consumed by the radio main loop, then wakes that loop immediately.
static void usb_event_task(void *pvParameters) {
    uint8_t data[256];
    (void)pvParameters;
    for (;;) {
        int n = usb_serial_jtag_read_bytes(data, sizeof(data), pdMS_TO_TICKS(20));
        if (n <= 0) continue;
        size_t stored = xStreamBufferSend(usbRxStream, data, (size_t)n, 0);
        if (stored != (size_t)n) {
            // Drop the incomplete input stream; protocol framing resynchronises at 0x00.
            uartOverflows++;
            xStreamBufferReset(usbRxStream);
        }
        if (radioWakeTask) xTaskNotifyGive(radioWakeTask);
    }
}
#else
static QueueHandle_t uart0_queue;

static void uart_event_task(void *pvParameters);
void init_second_uart() {
    uart_config_t uart_config = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_LOGI(TAG, "HARDWARE_UART_TX %d, CONFIG_OEPL_HARDWARE_UART_RX %d",
             CONFIG_OEPL_HARDWARE_UART_TX, CONFIG_OEPL_HARDWARE_UART_RX);
    ESP_ERROR_CHECK(uart_driver_install(1, RX_BUF_SIZE, TX_BUF_SIZE, 20, &uart0_queue, 0));
    ESP_ERROR_CHECK(uart_param_config(1, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(1, CONFIG_OEPL_HARDWARE_UART_TX, CONFIG_OEPL_HARDWARE_UART_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    xTaskCreate(uart_event_task, "uart_event_task", 3072, NULL, 12, NULL);
}

void uart_switch_speed(int baudrate) {
    uart_config_t uart_config = {
        .baud_rate = baudrate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_param_config(1, &uart_config));
}

void uartTx(uint8_t data) { uart_write_bytes(1, (const char *)&data, 1); }

void uartWrite(const uint8_t *data, size_t len) { uart_write_bytes(1, (const char *)data, len); }

int uartRead(uint8_t *buf, int max) {
    size_t avail = 0;
    if (uart_get_buffered_data_len(1, &avail) != ESP_OK || avail == 0) return 0;
    if (avail > (size_t)max) avail = max;
    return uart_read_bytes(1, buf, avail, 0);
}

void uartFlushInput() { uart_flush_input(1); }

// Only wakes the main loop; reading is done there
static void uart_event_task(void *pvParameters) {
    uart_event_t event;
    (void)pvParameters;
    for (;;) {
        if (xQueueReceive(uart0_queue, (void *)&event, (TickType_t)portMAX_DELAY)) {
            switch (event.type) {
                case UART_DATA:
                    if (radioWakeTask) xTaskNotifyGive(radioWakeTask);
                    break;
                case UART_FIFO_OVF:
                case UART_BUFFER_FULL:
                    // data was lost; the framing resynchronises at the next delimiter
                    uartOverflows++;
                    uart_flush_input(1);
                    xQueueReset(uart0_queue);
                    break;
                default:
                    break;
            }
        }
    }
}
#endif

void uart_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);

    char buffer[128];
    int len = vsnprintf(buffer, sizeof(buffer), format, args);

    va_end(args);

    if (len > 0) {
        size_t sendLen = (size_t)len;
        if (sendLen >= sizeof(buffer)) sendLen = sizeof(buffer) - 1;
        uartWrite((const uint8_t *)buffer, sendLen);
    }
}
