#include "ui.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "device_config.h"
#include "esp_timer.h"
#include "font_ascii_8x16.h"
#include "ili9341.h"

#define COL_BG LCD_RGB565(0, 0, 0)
#define COL_PANEL LCD_RGB565(8, 10, 16)
#define COL_ROW LCD_RGB565(12, 16, 24)
#define COL_LABEL LCD_RGB565(140, 150, 165)
#define COL_VALUE LCD_RGB565(235, 240, 245)
#define COL_DIM LCD_RGB565(85, 92, 105)
#define COL_ACCENT1 LCD_RGB565(0, 95, 160)
#define COL_ACCENT2 LCD_RGB565(0, 120, 90)
#define COL_LIVE LCD_RGB565(0, 210, 110)
#define COL_STALE LCD_RGB565(255, 170, 0)
#define COL_LOST LCD_RGB565(220, 45, 45)
#define COL_SEP LCD_RGB565(40, 48, 60)

typedef enum {
    LINK_NONE = 0,
    LINK_LIVE,
    LINK_STALE,
    LINK_LOST,
} link_state_t;

typedef struct {
    bool seen;
    wn_packet_t packet;
    int64_t last_rx_us;
    uint32_t last_seq;
    uint32_t boot_id;
    link_state_t link;
    uint32_t age_s;
} station_ui_t;

static station_ui_t s_stations[2];
static uint16_t s_line[LCD_WIDTH * 16];

static const char *const s_labels[7] = {
    "Nhiet do",
    "Do am",
    "Anh sang",
    "Bui",
    "Dien ap",
    "Dong dien",
    "Cong suat",
};

static const char *const s_titles[2] = {
    "TRAM 1",
    "TRAM 2",
};

static void fill_line(uint16_t color)
{
    size_t count = (size_t)LCD_WIDTH * 16;
    for (size_t i = 0; i < count; i++) {
        s_line[i] = color;
    }
}

static int text_width(const char *text)
{
    return (int)strlen(text) * 8;
}

static void draw_text(uint16_t *buffer, int x, int y, const char *text, uint16_t color)
{
    while (*text != '\0' && x < LCD_WIDTH) {
        unsigned char ch = (unsigned char)*text++;
        if (ch < 32 || ch > 126) {
            ch = '?';
        }
        const uint8_t *glyph = font_ascii_8x16[ch - 32];
        for (int row = 0; row < 16; row++) {
            int py = y + row;
            if (py < 0 || py >= 16) {
                continue;
            }
            uint8_t bits = glyph[row];
            for (int col = 0; col < 8; col++) {
                if ((bits & (0x80u >> col)) != 0) {
                    int px = x + col;
                    if (px >= 0 && px < LCD_WIDTH) {
                        buffer[py * LCD_WIDTH + px] = color;
                    }
                }
            }
        }
        x += 8;
    }
}

static void draw_centered_line(int y, const char *text, uint16_t bg, uint16_t color)
{
    fill_line(bg);
    int x = (LCD_WIDTH - text_width(text)) / 2;
    if (x < 0) {
        x = 0;
    }
    draw_text(s_line, x, 0, text, color);
    lcd_blit(0, y, LCD_WIDTH, 16, s_line);
}

static void draw_row(int y, const char *label, const char *value,
                     uint16_t bg, uint16_t label_color, uint16_t value_color)
{
    fill_line(bg);
    draw_text(s_line, 4, 0, label, label_color);
    int value_x = LCD_WIDTH - 4 - text_width(value);
    int label_end = 4 + text_width(label);
    if (value_x < label_end + 4) {
        value_x = label_end + 4;
    }
    if (value_x < 4) {
        value_x = 4;
    }
    draw_text(s_line, value_x, 0, value, value_color);
    lcd_blit(0, y, LCD_WIDTH, 16, s_line);
}

static void draw_status_line(int y, const char *text, uint16_t color)
{
    fill_line(COL_PANEL);
    draw_text(s_line, 4, 0, text, color);
    lcd_blit(0, y, LCD_WIDTH, 16, s_line);
}

static void draw_header(int panel_y, int index)
{
    uint16_t accent = (index == 0) ? COL_ACCENT1 : COL_ACCENT2;
    const char *tag = (index == 0) ? "UART" : "SENSOR";

    lcd_fill_rect(0, panel_y, LCD_WIDTH, 20, accent);
    fill_line(accent);
    draw_text(s_line, 4, 0, s_titles[index], COL_VALUE);
    draw_text(s_line, LCD_WIDTH - 4 - text_width(tag), 0, tag, COL_VALUE);
    lcd_blit(0, panel_y + 2, LCD_WIDTH, 16, s_line);
}

static void format_value(int index, float value, bool valid, char *out, size_t size)
{
    if (!valid) {
        snprintf(out, size, "--");
        return;
    }

    switch (index) {
    case 0:
        snprintf(out, size, "%.1f C", value);
        break;
    case 1:
        snprintf(out, size, "%.1f %%", value);
        break;
    case 2:
        snprintf(out, size, "%.0f lux", value);
        break;
    case 3:
        snprintf(out, size, "%.0f ug/m3", value);
        break;
    case 4:
        snprintf(out, size, "%.2f V", value);
        break;
    case 5:
        snprintf(out, size, "%.3f A", value);
        break;
    case 6:
        snprintf(out, size, "%.2f W", value);
        break;
    default:
        snprintf(out, size, "--");
        break;
    }
}

static uint16_t link_color(link_state_t link)
{
    switch (link) {
    case LINK_LIVE:
        return COL_LIVE;
    case LINK_STALE:
        return COL_STALE;
    case LINK_LOST:
        return COL_LOST;
    default:
        return COL_LABEL;
    }
}

static void format_status(const station_ui_t *station, char *out, size_t size)
{
    switch (station->link) {
    case LINK_LIVE:
        snprintf(out, size, "Dang cap nhat");
        break;
    case LINK_STALE:
        snprintf(out, size, "Tre %lus", (unsigned long)station->age_s);
        break;
    case LINK_LOST:
        snprintf(out, size, "Mat ket noi");
        break;
    default:
        snprintf(out, size, "Chua co du lieu");
        break;
    }
}

static void draw_panel(int index)
{
    station_ui_t *station = &s_stations[index];
    int panel_y = index * LCD_PANEL_HEIGHT;
    char status[24];

    lcd_fill_rect(0, panel_y, LCD_WIDTH, LCD_PANEL_HEIGHT, COL_PANEL);
    draw_header(panel_y, index);

    for (int i = 0; i < 7; i++) {
        char value[24];
        bool valid = station->seen && ((station->packet.valid & (1u << i)) != 0);
        float raw = station->seen ? station->packet.values[i] : 0.0f;
        uint16_t bg = (i & 1) ? COL_ROW : COL_PANEL;
        uint16_t label_color = (station->link == LINK_STALE || station->link == LINK_LOST)
                                   ? COL_DIM
                                   : COL_LABEL;
        uint16_t value_color = !valid ? COL_DIM
                                      : (station->link == LINK_LIVE ? COL_VALUE : COL_DIM);

        format_value(i, raw, valid, value, sizeof(value));
        draw_row(panel_y + 23 + i * 17, s_labels[i], value, bg, label_color, value_color);
    }

    format_status(station, status, sizeof(status));
    draw_status_line(panel_y + 143, status, link_color(station->link));
    lcd_fill_rect(0, panel_y + 159, LCD_WIDTH, 1, COL_SEP);
}

void ui_init(void)
{
    lcd_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COL_BG);
    draw_panel(0);
    draw_panel(1);
}

void ui_show_boot(const uint8_t mac[6], uint8_t channel)
{
    char text[40];

    lcd_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COL_BG);
    draw_centered_line(52, "WEATHER STATION", COL_BG, COL_VALUE);
    draw_centered_line(76, "ESP-NOW DISPLAY", COL_BG, COL_ACCENT1);

    snprintf(text, sizeof(text), "MAC %02X:%02X:%02X:%02X:%02X:%02X",
             (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
             (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
    draw_centered_line(116, text, COL_BG, COL_LABEL);

    snprintf(text, sizeof(text), "KENH %u", (unsigned)channel);
    draw_centered_line(140, text, COL_BG, COL_ACCENT2);
    draw_centered_line(180, "Dang khoi dong...", COL_BG, COL_STALE);
}

void ui_update_packet(const wn_packet_t *packet, int64_t rx_us)
{
    if (packet == NULL ||
        packet->station_id < WN_STATION_UART ||
        packet->station_id > WN_STATION_SENSORS) {
        return;
    }

    int index = (int)packet->station_id - 1;
    station_ui_t *station = &s_stations[index];

    if (station->seen && station->boot_id == packet->boot_id &&
        (int32_t)(packet->seq - station->last_seq) <= 0) {
        return;
    }

    station->seen = true;
    station->packet = *packet;
    station->last_rx_us = (rx_us > 0) ? rx_us : esp_timer_get_time();
    station->last_seq = packet->seq;
    station->boot_id = packet->boot_id;
    station->link = LINK_LIVE;
    station->age_s = 0;
    draw_panel(index);
}

void ui_tick(void)
{
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < 2; i++) {
        station_ui_t *station = &s_stations[i];
        if (!station->seen) {
            continue;
        }

        int64_t elapsed = now - station->last_rx_us;
        if (elapsed < 0) {
            elapsed = 0;
        }
        uint32_t age_s = (uint32_t)(elapsed / 1000000);
        link_state_t link = LINK_LIVE;
        if (age_s > LCD_LOST_AFTER_S) {
            link = LINK_LOST;
        } else if (age_s > LCD_STALE_AFTER_S) {
            link = LINK_STALE;
        }

        if (link != station->link) {
            station->link = link;
            station->age_s = age_s;
            draw_panel(i);
        } else if (link == LINK_STALE && age_s != station->age_s) {
            char status[24];
            station->age_s = age_s;
            format_status(station, status, sizeof(status));
            draw_status_line(i * LCD_PANEL_HEIGHT + 143, status, link_color(link));
        }
    }
}
