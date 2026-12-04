#include <stdint.h>
#include <stdio.h>

#include "driver/uart.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "telemetry.h"

enum {
    UART_TX_GPIO = 7,
    UART_RX_GPIO = 8,
    UART_BAUD_RATE = 9600,
    UART_RX_BUFFER_SIZE = 2048,
};

static const char *const TAG = "uart_rx";

void app_main(void)
{
    const uart_config_t config = {
        .baud_rate = UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_param_config(UART_NUM_1, &config));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_1, UART_TX_GPIO, UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1, UART_RX_BUFFER_SIZE, 0, 0, NULL, 0));

    ESP_LOGI(TAG, "UART1 ready: TX GPIO%d, RX GPIO%d, %d baud, 8N1",
             UART_TX_GPIO, UART_RX_GPIO, UART_BAUD_RATE);
    telemetry_start();

    uint8_t buffer[256];
    while (true) {
        const int received = uart_read_bytes(UART_NUM_1, buffer, sizeof(buffer),
                                             pdMS_TO_TICKS(20));
        if (received > 0) {
            fwrite(buffer, 1, (size_t)received, stdout);
            fflush(stdout);
            telemetry_receive(buffer, (size_t)received);
        } else if (received == 0) {
            telemetry_receive(NULL, 0);
        } else if (received < 0) {
            ESP_LOGW(TAG, "UART1 read failed");
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}
