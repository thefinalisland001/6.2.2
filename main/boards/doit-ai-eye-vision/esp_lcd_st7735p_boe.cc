#include "esp_lcd_st7735p_boe.h"

#include <esp_check.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stddef.h>
#include <stdint.h>

static const char* TAG = "st7735p_boe";

typedef struct {
    uint8_t cmd;
    const uint8_t* data;
    size_t data_len;
    uint16_t delay_ms;
} st7735p_boe_init_cmd_t;

static const uint8_t b1[] = {0x02, 0x35, 0x36};
static const uint8_t b2[] = {0x02, 0x35, 0x36};
static const uint8_t b3[] = {0x02, 0x35, 0x36, 0x02, 0x35, 0x36};
static const uint8_t b4[] = {0x00};
static const uint8_t c0[] = {0xA2, 0x02, 0x84};
static const uint8_t c1[] = {0xC5};
static const uint8_t c2[] = {0x0D, 0x00};
static const uint8_t c3[] = {0x8A, 0x2A};
static const uint8_t c4[] = {0x8D, 0xEE};
static const uint8_t c5[] = {0x02};
static const uint8_t e0[] = {
    0x12, 0x1C, 0x10, 0x18, 0x33, 0x2C, 0x25, 0x28,
    0x28, 0x27, 0x2F, 0x3C, 0x00, 0x03, 0x03, 0x10,
};
static const uint8_t e1[] = {
    0x12, 0x1C, 0x10, 0x18, 0x2D, 0x28, 0x23, 0x28,
    0x28, 0x26, 0x2F, 0x3B, 0x00, 0x03, 0x03, 0x10,
};
static const uint8_t pixel_format[] = {0x05};
static const uint8_t madctl[] = {0xC8};

static const st7735p_boe_init_cmd_t vendor_specific_init_default[] = {
    {0x11, NULL, 0, 120},
    {0xB1, b1, sizeof(b1), 0},
    {0xB2, b2, sizeof(b2), 0},
    {0xB3, b3, sizeof(b3), 0},
    {0xB4, b4, sizeof(b4), 0},
    {0xC0, c0, sizeof(c0), 0},
    {0xC1, c1, sizeof(c1), 0},
    {0xC2, c2, sizeof(c2), 0},
    {0xC3, c3, sizeof(c3), 0},
    {0xC4, c4, sizeof(c4), 0},
    {0xC5, c5, sizeof(c5), 0},
    {0xE0, e0, sizeof(e0), 0},
    {0xE1, e1, sizeof(e1), 0},
    {0x3A, pixel_format, sizeof(pixel_format), 0},
    {0x36, madctl, sizeof(madctl), 0},
    {0x29, NULL, 0, 0},
    {0x2C, NULL, 0, 0},
};

esp_err_t esp_lcd_panel_st7735p_boe_init(esp_lcd_panel_io_handle_t lcd_io) {
    ESP_RETURN_ON_FALSE(lcd_io, ESP_ERR_INVALID_ARG, TAG, "invalid LCD IO handle");

    for (const auto& init_command : vendor_specific_init_default) {
        ESP_RETURN_ON_ERROR(
            esp_lcd_panel_io_tx_param(lcd_io, init_command.cmd, init_command.data, init_command.data_len),
            TAG,
            "send command failed");

        if (init_command.delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(init_command.delay_ms));
        }
    }

    return ESP_OK;
}
