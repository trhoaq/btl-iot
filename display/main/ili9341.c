#include "ili9341.h"

#include <stddef.h>
#include <string.h>

#include "device_config.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ili9341";
static esp_lcd_panel_io_handle_t s_io;
static uint16_t s_fill_buf[LCD_WIDTH * 16];

static esp_err_t cmd(uint8_t command)
{
    return esp_lcd_panel_io_tx_param(s_io, command, NULL, 0);
}

static esp_err_t cmd_data(uint8_t command, const uint8_t *data, size_t length)
{
    return esp_lcd_panel_io_tx_param(s_io, command, data, length);
}

static esp_err_t set_window(int x0, int y0, int x1, int y1)
{
    uint8_t columns[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)x0,
        (uint8_t)(x1 >> 8), (uint8_t)x1,
    };
    uint8_t rows[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)y0,
        (uint8_t)(y1 >> 8), (uint8_t)y1,
    };
    ESP_RETURN_ON_ERROR(cmd_data(0x2A, columns, sizeof(columns)), TAG, "column window failed");
    ESP_RETURN_ON_ERROR(cmd_data(0x2B, rows, sizeof(rows)), TAG, "row window failed");
    return ESP_OK;
}

static esp_err_t lcd_wait(void)
{
    return esp_lcd_panel_io_tx_param(s_io, 0x00, NULL, 0);
}

static esp_err_t backlight_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << LCD_PIN_BACKLIGHT,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "backlight GPIO failed");
    return gpio_set_level(LCD_PIN_BACKLIGHT, 0);
}

esp_err_t lcd_init(void)
{
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight init failed");

    spi_bus_config_t bus_config = {
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = LCD_PIN_MISO,
        .sclk_io_num = LCD_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_WIDTH * 16 * 2,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus_config, SPI_DMA_CH_AUTO),
                        TAG, "SPI bus init failed");

    esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = LCD_PIN_CS,
        .dc_gpio_num = LCD_PIN_DC,
        .spi_mode = 0,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &s_io),
                        TAG, "panel IO init failed");

    ESP_RETURN_ON_ERROR(cmd(0x01), TAG, "software reset failed");
    vTaskDelay(pdMS_TO_TICKS(120));

    ESP_RETURN_ON_ERROR(cmd_data(0xCF, (const uint8_t[]){0x00, 0xC1, 0x30}, 3),
                        TAG, "power control B failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xED, (const uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4),
                        TAG, "power on sequence failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xE8, (const uint8_t[]){0x85, 0x00, 0x78}, 3),
                        TAG, "driver timing A failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xCB, (const uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5),
                        TAG, "power control A failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xF7, (const uint8_t[]){0x20}, 1),
                        TAG, "pump ratio failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xEA, (const uint8_t[]){0x00, 0x00}, 2),
                        TAG, "driver timing B failed");
    ESP_RETURN_ON_ERROR(cmd_data(0x36, (const uint8_t[]){0x48}, 1),
                        TAG, "memory access failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xC0, (const uint8_t[]){0x10}, 1),
                        TAG, "power control 1 failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xC1, (const uint8_t[]){0x10}, 1),
                        TAG, "power control 2 failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xC5, (const uint8_t[]){0x3E, 0x28}, 2),
                        TAG, "VCOM control 1 failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xC7, (const uint8_t[]){0x86}, 1),
                        TAG, "VCOM control 2 failed");
    ESP_RETURN_ON_ERROR(cmd_data(0x3A, (const uint8_t[]){0x55}, 1),
                        TAG, "pixel format failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xB1, (const uint8_t[]){0x00, 0x18}, 2),
                        TAG, "frame rate failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xB6, (const uint8_t[]){0x08, 0x82, 0x27}, 3),
                        TAG, "display function failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xF2, (const uint8_t[]){0x00}, 1),
                        TAG, "gamma disable failed");
    ESP_RETURN_ON_ERROR(cmd_data(0x26, (const uint8_t[]){0x01}, 1),
                        TAG, "gamma curve failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xE0, (const uint8_t[]){
                            0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
                            0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}, 15),
                        TAG, "positive gamma failed");
    ESP_RETURN_ON_ERROR(cmd_data(0xE1, (const uint8_t[]){
                            0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
                            0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}, 15),
                        TAG, "negative gamma failed");

    ESP_RETURN_ON_ERROR(cmd(0x11), TAG, "sleep out failed");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(cmd(0x29), TAG, "display on failed");
    vTaskDelay(pdMS_TO_TICKS(20));

    ESP_RETURN_ON_ERROR(lcd_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, 0x0000),
                        TAG, "clear failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_PIN_BACKLIGHT, 1),
                        TAG, "backlight on failed");
    vTaskDelay(pdMS_TO_TICKS(50));

    ESP_LOGI(TAG, "ILI9341 ready");
    return ESP_OK;
}

esp_err_t lcd_fill_rect(int x, int y, int width, int height, uint16_t color)
{
    if (width <= 0 || height <= 0) {
        return ESP_OK;
    }

    if (x < 0) {
        width += x;
        x = 0;
    }
    if (y < 0) {
        height += y;
        y = 0;
    }
    if (x + width > LCD_WIDTH) {
        width = LCD_WIDTH - x;
    }
    if (y + height > LCD_HEIGHT) {
        height = LCD_HEIGHT - y;
    }
    if (width <= 0 || height <= 0) {
        return ESP_OK;
    }

    for (int offset = 0; offset < height;) {
        int band = height - offset;
        if (band > 16) {
            band = 16;
        }

        ESP_RETURN_ON_ERROR(set_window(x, y + offset, x + width - 1,
                                       y + offset + band - 1),
                            TAG, "fill window failed");

        size_t count = (size_t)width * band;
        for (size_t i = 0; i < count; i++) {
            s_fill_buf[i] = color;
        }
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_color(s_io, 0x2C, s_fill_buf,
                                                      count * sizeof(uint16_t)),
                            TAG, "fill transfer failed");
        offset += band;
    }

    return lcd_wait();
}

esp_err_t lcd_blit(int x, int y, int width, int height, const uint16_t *pixels)
{
    if (pixels == NULL || width <= 0 || height <= 0 ||
        x < 0 || y < 0 || x + width > LCD_WIDTH || y + height > LCD_HEIGHT) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(set_window(x, y, x + width - 1, y + height - 1),
                        TAG, "blit window failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_color(s_io, 0x2C, pixels,
                                                  (size_t)width * height * sizeof(uint16_t)),
                        TAG, "blit transfer failed");
    return lcd_wait();
}

uint16_t lcd_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t color = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    return (uint16_t)((color >> 8) | (color << 8));
}
