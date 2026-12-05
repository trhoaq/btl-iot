#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define LCD_SWAP16(c) ((uint16_t)((((uint16_t)(c) & 0x00FFu) << 8) | (((uint16_t)(c) & 0xFF00u) >> 8)))
#define LCD_RGB565(r, g, b) \
    LCD_SWAP16((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))

esp_err_t lcd_init(void);
esp_err_t lcd_fill_rect(int x, int y, int width, int height, uint16_t color);
esp_err_t lcd_blit(int x, int y, int width, int height, const uint16_t *pixels);
uint16_t lcd_rgb565(uint8_t r, uint8_t g, uint8_t b);
