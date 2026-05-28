#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* ---- GC2145 ---- */
#define GC2145_ADDR             0x3C
#define GC2145_REG_PAGE_SEL     0xFE
#define GC2145_REG_CHIP_ID_HIGH 0xF0
#define GC2145_REG_CHIP_ID_LOW  0xF1

static const char *TAG = "cam_test";

/* ===================== Power Hold ===================== */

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
    if (rtc_gpio_is_valid_gpio(gpio)) rtc_gpio_hold_dis(gpio);
    ESP_RETURN_ON_ERROR(gpio_set_level(gpio, 1), TAG, "set GPIO%d high failed", gpio);
    ESP_LOGI(TAG, "GPIO%d HIGH — power hold enabled", gpio);
    return ESP_OK;
}

/* ===================== XCLK ===================== */

static esp_err_t camera_xclk_start(void)
{
    ledc_timer_config_t timer_cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = CAMERA_XCLK_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_cfg), TAG, "LEDC timer config failed");
    ledc_channel_config_t ch_cfg = {
        .gpio_num = CAMERA_PIN_XCLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 1,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch_cfg), TAG, "LEDC channel config failed");
    ESP_LOGI(TAG, "XCLK: GPIO%d @ %lu Hz", CAMERA_PIN_XCLK, (unsigned long)CAMERA_XCLK_FREQ_HZ);
    return ESP_OK;
}

/* ===================== Bit-bang I2C with pull-ups ===================== */

static void i2c_bb_delay(void) { esp_rom_delay_us(5); }

static void i2c_bb_scl_lo(void) { gpio_set_level(CAMERA_PIN_SCL, 0); }
static void i2c_bb_scl_hi(void) { gpio_set_level(CAMERA_PIN_SCL, 1); }
static void i2c_bb_sda_lo(void) { gpio_set_level(CAMERA_PIN_SDA, 0); }
static void i2c_bb_sda_hi(void) { gpio_set_level(CAMERA_PIN_SDA, 1); }
static void i2c_bb_sda_in(void)  { gpio_set_direction(CAMERA_PIN_SDA, GPIO_MODE_INPUT); }
static void i2c_bb_sda_out(void) { gpio_set_direction(CAMERA_PIN_SDA, GPIO_MODE_OUTPUT_OD); }
static int  i2c_bb_sda_read(void) { return gpio_get_level(CAMERA_PIN_SDA); }
static int  i2c_bb_scl_read(void) { return gpio_get_level(CAMERA_PIN_SCL); }

static void i2c_bb_start(void)
{
    i2c_bb_sda_out();
    i2c_bb_sda_hi();
    i2c_bb_scl_hi();
    i2c_bb_delay();
    i2c_bb_sda_lo();
    i2c_bb_delay();
    i2c_bb_scl_lo();
    i2c_bb_delay();
}

static void i2c_bb_stop(void)
{
    i2c_bb_sda_out();
    i2c_bb_sda_lo();
    i2c_bb_scl_hi();
    i2c_bb_delay();
    i2c_bb_sda_hi();
    i2c_bb_delay();
}

static bool i2c_bb_write_byte(uint8_t byte)
{
    i2c_bb_sda_out();
    for (int i = 7; i >= 0; i--) {
        if (byte & (1 << i))
            i2c_bb_sda_hi();
        else
            i2c_bb_sda_lo();
        i2c_bb_delay();
        i2c_bb_scl_hi();
        i2c_bb_delay();
        i2c_bb_scl_lo();
        i2c_bb_delay();
    }
    i2c_bb_sda_in();
    i2c_bb_sda_hi();
    i2c_bb_delay();
    i2c_bb_scl_hi();
    i2c_bb_delay();
    bool ack = (i2c_bb_sda_read() == 0);
    i2c_bb_scl_lo();
    i2c_bb_delay();
    return ack;
}

static uint8_t i2c_bb_read_byte(bool send_ack)
{
    uint8_t byte = 0;
    i2c_bb_sda_in();
    i2c_bb_sda_hi();
    for (int i = 7; i >= 0; i--) {
        i2c_bb_scl_hi();
        i2c_bb_delay();
        if (i2c_bb_sda_read())
            byte |= (1 << i);
        i2c_bb_scl_lo();
        i2c_bb_delay();
    }
    i2c_bb_sda_out();
    if (send_ack)
        i2c_bb_sda_lo();
    else
        i2c_bb_sda_hi();
    i2c_bb_delay();
    i2c_bb_scl_hi();
    i2c_bb_delay();
    i2c_bb_scl_lo();
    i2c_bb_delay();
    return byte;
}

static void i2c_bb_recover(void)
{
    /* Configure SDA as input (with pull-up) so we can read it */
    i2c_bb_sda_in();
    for (int i = 0; i < 9; i++) {
        i2c_bb_scl_lo();
        i2c_bb_delay();
        i2c_bb_scl_hi();
        i2c_bb_delay();
    }
    /* Generate STOP */
    i2c_bb_sda_out();
    i2c_bb_sda_lo();
    i2c_bb_delay();
    i2c_bb_scl_hi();
    i2c_bb_delay();
    i2c_bb_sda_hi();
    i2c_bb_delay();
}

/* ===================== GC2145 via bit-bang ===================== */

static esp_err_t gc2145_read_chip_id(void)
{
    /* Init GPIOs with pull-ups */
    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << CAMERA_PIN_SCL) | (1ULL << CAMERA_PIN_SDA),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_cfg);

    /* Set both high initially */
    i2c_bb_scl_hi();
    i2c_bb_sda_hi();
    i2c_bb_delay();

    int sda = i2c_bb_sda_read();
    int scl = i2c_bb_scl_read();
    ESP_LOGI(TAG, "I2C pins after init (pull-ups enabled): SDA=%d SCL=%d", sda, scl);

    if (sda == 0 || scl == 0) {
        ESP_LOGW(TAG, "Bus is stuck LOW — attempting recovery...");
        i2c_bb_recover();

        /* Read again after recovery */
        i2c_bb_scl_hi();
        i2c_bb_sda_hi();
        i2c_bb_delay();
        sda = i2c_bb_sda_read();
        scl = i2c_bb_scl_read();
        ESP_LOGI(TAG, "After recovery: SDA=%d SCL=%d", sda, scl);
    }

    if (sda == 0) {
        ESP_LOGE(TAG, "SDA still LOW after recovery — hardware issue (check ES8311/MFRC522)");
        return ESP_FAIL;
    }

    /* Send START + device address (write) */
    ESP_LOGI(TAG, "START + addr 0x%02X (write)...", GC2145_ADDR);
    i2c_bb_start();
    bool ack = i2c_bb_write_byte((GC2145_ADDR << 1) | 0);
    if (!ack) {
        ESP_LOGE(TAG, "No ACK from 0x%02X — camera not responding", GC2145_ADDR);
        i2c_bb_stop();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "ACK from 0x%02X OK", GC2145_ADDR);

    /* Write page select */
    ESP_LOGI(TAG, "Write page select (0xFE, 0x00)...");
    ack = i2c_bb_write_byte(GC2145_REG_PAGE_SEL);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK on reg 0xFE"); return ESP_FAIL; }
    ack = i2c_bb_write_byte(0x00);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK on val 0x00"); return ESP_FAIL; }
    ESP_LOGI(TAG, "Page select OK");

    /* Repeated START + write reg 0xF0 */
    i2c_bb_start();
    ack = i2c_bb_write_byte((GC2145_ADDR << 1) | 0);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK on addr"); return ESP_FAIL; }
    ack = i2c_bb_write_byte(GC2145_REG_CHIP_ID_HIGH);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK on reg 0xF0"); return ESP_FAIL; }

    /* Read */
    i2c_bb_start();
    ack = i2c_bb_write_byte((GC2145_ADDR << 1) | 1);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK on read addr"); return ESP_FAIL; }
    uint8_t chip_id_high = i2c_bb_read_byte(false);
    i2c_bb_stop();
    ESP_LOGI(TAG, "chip_id_high = 0x%02X", chip_id_high);

    /* Read chip ID low */
    i2c_bb_start();
    ack = i2c_bb_write_byte((GC2145_ADDR << 1) | 0);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK"); return ESP_FAIL; }
    ack = i2c_bb_write_byte(GC2145_REG_CHIP_ID_LOW);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK"); return ESP_FAIL; }
    i2c_bb_start();
    ack = i2c_bb_write_byte((GC2145_ADDR << 1) | 1);
    if (!ack) { i2c_bb_stop(); ESP_LOGE(TAG, "NACK"); return ESP_FAIL; }
    uint8_t chip_id_low = i2c_bb_read_byte(false);
    i2c_bb_stop();
    ESP_LOGI(TAG, "chip_id_low = 0x%02X", chip_id_low);

    uint16_t chip_id = ((uint16_t)chip_id_high << 8) | chip_id_low;
    ESP_LOGI(TAG, "Chip ID: 0x%04X (expected 0x2145)", chip_id);

    return (chip_id == 0x2145) ? ESP_OK : ESP_FAIL;
}

/* ===================== Main ===================== */

void app_main(void)
{
    ESP_ERROR_CHECK(configure_power_hold());

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "  GC2145 Camera Factory Test (bit-bang)");
    ESP_LOGI(TAG, "  XCLK: GPIO%d @ %lu Hz", CAMERA_PIN_XCLK, (unsigned long)CAMERA_XCLK_FREQ_HZ);
    ESP_LOGI(TAG, "  I2C:  SDA=GPIO%d SCL=GPIO%d Addr=0x%02X",
             CAMERA_PIN_SDA, CAMERA_PIN_SCL, GC2145_ADDR);
    ESP_LOGI(TAG, "========================================");

    ESP_LOGI(TAG, "[1] Starting XCLK...");
    esp_err_t err = camera_xclk_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "XCLK failed: %s", esp_err_to_name(err));
        goto done;
    }
    ESP_LOGI(TAG, "[1] XCLK OK, waiting 500ms...");
    vTaskDelay(pdMS_TO_TICKS(500));

    ESP_LOGI(TAG, "[2] Probing GC2145 via bit-bang I2C...");
    err = gc2145_read_chip_id();

done:
    ESP_LOGI(TAG, "========================================");
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "  RESULT: PASS — GC2145 camera OK");
    } else {
        ESP_LOGE(TAG, "  RESULT: FAIL — %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "========================================");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "heartbeat");
    }
}
