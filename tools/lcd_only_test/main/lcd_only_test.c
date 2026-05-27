#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifndef POWER_HOLD_GPIO
#define POWER_HOLD_GPIO 10
#endif

#ifndef LCD_PANEL_MASK
#define LCD_PANEL_MASK 3
#endif

#define LCD_H_RES 128
#define LCD_V_RES 128
#define LCD_SPI_HOST SPI3_HOST
#define LCD_POWER_STABILIZE_DELAY_MS 150
#define LCD_FIRST_FRAME_DELAY_MS 30
#define LCD_PIXEL_CLK_HZ (20 * 1000 * 1000)
#define LCD_CMD_BITS 8
#define LCD_PARAM_BITS 8
#define LCD_BITS_PER_PIXEL 16
#define LCD_SPI_MODE 0
#define LCD_GPIO_SCLK GPIO_NUM_14
#define LCD_GPIO_MOSI GPIO_NUM_47
#define LCD_GPIO_RST  GPIO_NUM_48
#define LCD_GPIO_DC   GPIO_NUM_41
#define LCD_GPIO_CS1  GPIO_NUM_0
#define LCD_GPIO_CS2  GPIO_NUM_3

static const char *TAG = "lcd_only_test";

typedef struct {
    uint8_t cmd;
    const uint8_t *data;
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

static const st7735p_boe_init_cmd_t vendor_init[] = {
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

static esp_err_t configure_power_hold(void)
{
    const gpio_num_t gpio = (gpio_num_t)POWER_HOLD_GPIO;
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "configure GPIO%d failed", gpio);

    if (rtc_gpio_is_valid_gpio(gpio)) {
        rtc_gpio_hold_dis(gpio);
    }

    ESP_RETURN_ON_ERROR(gpio_set_level(gpio, 1), TAG, "set GPIO%d high failed", gpio);
    ESP_LOGI(TAG, "GPIO%d is HIGH: power hold enabled", gpio);
    return ESP_OK;
}

static esp_err_t lcd_vendor_init(esp_lcd_panel_io_handle_t lcd_io)
{
    for (size_t i = 0; i < sizeof(vendor_init) / sizeof(vendor_init[0]); ++i) {
        ESP_RETURN_ON_ERROR(
            esp_lcd_panel_io_tx_param(lcd_io, vendor_init[i].cmd, vendor_init[i].data, vendor_init[i].data_len),
            TAG,
            "send LCD init command failed");

        if (vendor_init[i].delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(vendor_init[i].delay_ms));
        }
    }

    return ESP_OK;
}

static esp_err_t hold_lcd_reset_for_power_stabilize(void)
{
    gpio_config_t reset_cfg = {
        .pin_bit_mask = (1ULL << LCD_GPIO_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&reset_cfg), TAG, "configure LCD reset failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_GPIO_RST, 0), TAG, "drive LCD reset low failed");
    ESP_LOGI(TAG, "Hold LCD reset GPIO%d low for %d ms", LCD_GPIO_RST, LCD_POWER_STABILIZE_DELAY_MS);
    vTaskDelay(pdMS_TO_TICKS(LCD_POWER_STABILIZE_DELAY_MS));
    ESP_RETURN_ON_ERROR(gpio_set_level(LCD_GPIO_RST, 1), TAG, "drive LCD reset high failed");
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

static esp_err_t init_spi_bus(void)
{
    spi_bus_config_t buscfg = {
        .mosi_io_num = LCD_GPIO_MOSI,
        .miso_io_num = GPIO_NUM_NC,
        .sclk_io_num = LCD_GPIO_SCLK,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = LCD_H_RES * LCD_V_RES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO), TAG, "SPI bus init failed");
    ESP_LOGI(TAG, "SPI LCD bus initialized: SCLK=%d MOSI=%d", LCD_GPIO_SCLK, LCD_GPIO_MOSI);
    return ESP_OK;
}

static esp_err_t init_panel(gpio_num_t cs, bool mirror_x, esp_lcd_panel_io_handle_t *lcd_io,
                            esp_lcd_panel_handle_t *panel)
{
    if (cs == GPIO_NUM_0) {
        ESP_LOGW(TAG, "Panel CS is GPIO0. If this pin is pulled low during reset, ESP32-S3 enters download mode.");
    }

    esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = cs,
        .dc_gpio_num = LCD_GPIO_DC,
        .spi_mode = LCD_SPI_MODE,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_config, lcd_io),
                        TAG, "new panel IO failed on CS%d", cs);

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = GPIO_NUM_NC,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .data_endian = LCD_RGB_DATA_ENDIAN_BIG,
        .bits_per_pixel = LCD_BITS_PER_PIXEL,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(*lcd_io, &panel_config, panel), TAG, "new ST7789 panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(*panel), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(lcd_vendor_init(*lcd_io), TAG, "ST7735 BOE vendor init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(*panel, false), TAG, "panel invert config failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(*panel, false), TAG, "panel swap config failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(*panel, mirror_x, true), TAG, "panel mirror config failed");

    esp_err_t err = esp_lcd_panel_disp_on_off(*panel, true);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "panel disp_on_off is not supported; continuing");
    } else {
        ESP_RETURN_ON_ERROR(err, TAG, "panel on failed");
    }

    ESP_LOGI(TAG, "LCD panel initialized on CS%d", cs);
    return ESP_OK;
}

static uint16_t pattern_color(int x, int y, int phase)
{
    static const uint16_t colors[] = {
        0xF800, 0x07E0, 0x001F, 0xFFE0, 0xF81F, 0x07FF, 0xFFFF, 0x0000,
    };
    const int tile = ((x / 16) + (y / 16) + phase) & 0x07;
    return colors[tile];
}

static esp_err_t draw_pattern(esp_lcd_panel_handle_t panel, int phase)
{
    if (panel == NULL) {
        return ESP_OK;
    }

    uint16_t line[LCD_H_RES];
    for (int y = 0; y < LCD_V_RES; ++y) {
        for (int x = 0; x < LCD_H_RES; ++x) {
            line[x] = pattern_color(x, y, phase);
        }
        ESP_RETURN_ON_ERROR(esp_lcd_panel_draw_bitmap(panel, 0, y, LCD_H_RES, y + 1, line),
                            TAG, "draw bitmap failed");
    }
    return ESP_OK;
}

void app_main(void)
{
    ESP_ERROR_CHECK(configure_power_hold());
    ESP_LOGI(TAG, "LCD-only test booted. Camera/audio/network/buttons are not initialized.");
    ESP_LOGI(TAG, "LCD_PANEL_MASK=%d (1=CS1 GPIO0, 2=CS2 GPIO3, 3=both)", LCD_PANEL_MASK);

    esp_lcd_panel_io_handle_t lcd_io1 = NULL;
    esp_lcd_panel_handle_t panel1 = NULL;
    esp_lcd_panel_io_handle_t lcd_io2 = NULL;
    esp_lcd_panel_handle_t panel2 = NULL;

    esp_err_t err = hold_lcd_reset_for_power_stabilize();
    if (err == ESP_OK) {
        err = init_spi_bus();
    }
    if (err == ESP_OK && (LCD_PANEL_MASK & 0x01)) {
        err = init_panel(LCD_GPIO_CS1, true, &lcd_io1, &panel1);
    }
    if (err == ESP_OK && (LCD_PANEL_MASK & 0x02)) {
        err = init_panel(LCD_GPIO_CS2, false, &lcd_io2, &panel2);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD-only init failed: %s", esp_err_to_name(err));
        while (true) {
            ESP_LOGI(TAG, "LCD-only heartbeat after init failure; power hold still HIGH");
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    vTaskDelay(pdMS_TO_TICKS(LCD_FIRST_FRAME_DELAY_MS));
    int phase = 0;
    while (true) {
        ESP_ERROR_CHECK(draw_pattern(panel1, phase));
        ESP_ERROR_CHECK(draw_pattern(panel2, phase + 2));
        ESP_LOGI(TAG, "LCD pattern frame %d", phase);
        phase = (phase + 1) & 0x07;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
