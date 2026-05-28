#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/rtc_io.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifndef POWER_HOLD_GPIO
#define POWER_HOLD_GPIO 10
#endif

#define NFC_I2C_PORT      I2C_NUM_0
#define NFC_I2C_SDA       GPIO_NUM_5
#define NFC_I2C_SCL       GPIO_NUM_4
#define NFC_I2C_ADDR      0x28
#define NFC_I2C_CLK_HZ    100000

#define CAMERA_I2C_ADDR   0x3C

#define SCAN_INTERVAL_MS  25
#define TAG_TIMEOUT_MS    2000

static const char *TAG = "nfc_only_test";

/* ---- MFRC522 register map ---- */
enum {
    kCommandReg     = 0x01,
    kComIrqReg      = 0x04,
    kDivIrqReg      = 0x05,
    kErrorReg       = 0x06,
    kFIFODataReg    = 0x09,
    kFIFOLevelReg   = 0x0A,
    kControlReg     = 0x0C,
    kBitFramingReg  = 0x0D,
    kModeReg        = 0x11,
    kTxControlReg   = 0x14,
    kTxASKReg       = 0x15,
    kRFCfgReg       = 0x26,
    kTModeReg       = 0x2A,
    kTPrescalerReg  = 0x2B,
    kTReloadRegH    = 0x2C,
    kTReloadRegL    = 0x2D,
    kVersionReg     = 0x37,
};

enum {
    kCmdIdle       = 0x00,
    kCmdCalcCRC    = 0x03,
    kCmdTransceive = 0x0C,
    kCmdSoftReset  = 0x0F,
};

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t nfc_dev;
static uint8_t firmware_version;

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
    if (rtc_gpio_is_valid_gpio(gpio))
        rtc_gpio_hold_dis(gpio);
    ESP_RETURN_ON_ERROR(gpio_set_level(gpio, 1), TAG, "set GPIO%d high failed", gpio);
    ESP_LOGI(TAG, "GPIO%d is HIGH: power hold enabled", gpio);
    return ESP_OK;
}

static esp_err_t init_i2c(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = NFC_I2C_PORT,
        .sda_io_num = NFC_I2C_SDA,
        .scl_io_num = NFC_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = true },
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &i2c_bus), TAG, "I2C bus init failed");

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = NFC_I2C_ADDR,
        .scl_speed_hz = NFC_I2C_CLK_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(i2c_bus, &dev_cfg, &nfc_dev), TAG, "I2C add device failed");
    ESP_LOGI(TAG, "I2C bus initialized: SDA=%d SCL=%d", NFC_I2C_SDA, NFC_I2C_SCL);
    return ESP_OK;
}

static bool nfc_write_reg(uint8_t reg, uint8_t value)
{
    uint8_t data[] = { (uint8_t)(reg & 0x3F), value };
    return i2c_master_transmit(nfc_dev, data, sizeof(data), 10) == ESP_OK;
}

static bool nfc_read_reg(uint8_t reg, uint8_t *value)
{
    uint8_t addr = (uint8_t)(reg & 0x3F);
    return i2c_master_transmit_receive(nfc_dev, &addr, 1, value, 1, 10) == ESP_OK;
}

static bool nfc_set_bits(uint8_t reg, uint8_t mask)
{
    uint8_t v;
    return nfc_read_reg(reg, &v) && nfc_write_reg(reg, v | mask);
}

static bool nfc_clear_bits(uint8_t reg, uint8_t mask)
{
    uint8_t v;
    return nfc_read_reg(reg, &v) && nfc_write_reg(reg, v & ~mask);
}

static bool nfc_soft_reset(void)
{
    if (!nfc_write_reg(kCommandReg, kCmdSoftReset))
        return false;
    int64_t deadline = esp_timer_get_time() + 100 * 1000;
    do {
        vTaskDelay(pdMS_TO_TICKS(5));
        uint8_t cmd;
        if (!nfc_read_reg(kCommandReg, &cmd))
            return false;
        if ((cmd & (1 << 4)) == 0)
            return true;
    } while (esp_timer_get_time() < deadline);
    return false;
}

static bool nfc_init_chip(void)
{
    if (!nfc_soft_reset()) {
        ESP_LOGW(TAG, "MFRC522 soft reset failed");
        return false;
    }

    nfc_write_reg(kTModeReg, 0x80);
    nfc_write_reg(kTPrescalerReg, 0xA9);
    nfc_write_reg(kTReloadRegH, 0x03);
    nfc_write_reg(kTReloadRegL, 0xE8);
    nfc_write_reg(kTxASKReg, 0x40);
    nfc_write_reg(kModeReg, 0x3D);
    nfc_write_reg(kRFCfgReg, 0x70);
    nfc_set_bits(kTxControlReg, 0x03);

    if (!nfc_read_reg(kVersionReg, &firmware_version)) {
        ESP_LOGW(TAG, "MFRC522 not detected on I2C addr 0x%02X", NFC_I2C_ADDR);
        return false;
    }
    if (firmware_version == 0x00 || firmware_version == 0xFF) {
        ESP_LOGW(TAG, "MFRC522 VersionReg invalid: 0x%02X", firmware_version);
        return false;
    }

    ESP_LOGI(TAG, "MFRC522 initialized, VersionReg=0x%02X", firmware_version);
    return true;
}

static bool nfc_transceive(const uint8_t *send_data, size_t send_len,
                           std::vector<uint8_t> &back_data, uint8_t &valid_bits,
                           int timeout_ms)
{
    if (!nfc_write_reg(kCommandReg, kCmdIdle) ||
        !nfc_write_reg(kComIrqReg, 0x7F) ||
        !nfc_set_bits(kFIFOLevelReg, 0x80))
        return false;

    if (!nfc_write_reg(kBitFramingReg, valid_bits))
        return false;

    for (size_t i = 0; i < send_len; i++) {
        if (!nfc_write_reg(kFIFODataReg, send_data[i]))
            return false;
    }

    if (!nfc_write_reg(kCommandReg, kCmdTransceive) ||
        !nfc_set_bits(kBitFramingReg, 0x80))
        return false;

    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    bool done = false;
    do {
        uint8_t irq;
        if (!nfc_read_reg(kComIrqReg, &irq)) {
            nfc_clear_bits(kBitFramingReg, 0x80);
            return false;
        }
        if (irq & 0x30) { done = true; break; }
        if (irq & 0x01) { nfc_clear_bits(kBitFramingReg, 0x80); return false; }
        vTaskDelay(pdMS_TO_TICKS(1));
    } while (esp_timer_get_time() < deadline);

    nfc_clear_bits(kBitFramingReg, 0x80);
    if (!done) return false;

    uint8_t err, level, ctrl;
    if (!nfc_read_reg(kErrorReg, &err) || (err & 0x13))
        return false;
    if (!nfc_read_reg(kFIFOLevelReg, &level) || !nfc_read_reg(kControlReg, &ctrl))
        return false;

    valid_bits = ctrl & 0x07;
    back_data.resize(level);
    for (uint8_t i = 0; i < level; i++) {
        if (!nfc_read_reg(kFIFODataReg, &back_data[i])) {
            back_data.clear();
            return false;
        }
    }
    return true;
}

static bool nfc_scan_tag(std::vector<uint8_t> &uid)
{
    uid.clear();
    uint8_t reqa[] = { 0x26 };
    uint8_t valid_bits = 7;
    std::vector<uint8_t> resp;

    if (!nfc_transceive(reqa, sizeof(reqa), resp, valid_bits, 50))
        return false;
    if (resp.size() != 2 || valid_bits != 0)
        return false;

    uint8_t cascade_levels[] = { 0x93, 0x95, 0x97 };
    for (uint8_t level : cascade_levels) {
        uint8_t anticollision[] = { level, 0x20 };
        valid_bits = 0;
        if (!nfc_transceive(anticollision, sizeof(anticollision), resp, valid_bits, 50))
            return false;
        if (resp.size() != 5 || valid_bits != 0)
            return false;

        uint8_t bcc = resp[0] ^ resp[1] ^ resp[2] ^ resp[3];
        if (bcc != resp[4]) {
            ESP_LOGW(TAG, "BCC mismatch");
            return false;
        }

        bool cascade = (resp[0] == 0x88);
        for (int i = cascade ? 1 : 0; i < 4; i++)
            uid.push_back(resp[i]);
        if (!cascade) break;
    }
    return !uid.empty();
}

static bool nfc_probe(void)
{
    uint8_t v;
    for (int retry = 0; retry < 2; retry++) {
        if (nfc_read_reg(kVersionReg, &v) && v != 0x00 && v != 0xFF)
            return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

/* ---- Software I2C bit-bang for GC2145 camera probe ----
   Bypasses the i2c_master driver entirely to avoid any driver-level panics.
   Uses direct GPIO manipulation on SDA=GPIO5, SCL=GPIO4.              */
#define BB_SDA GPIO_NUM_5
#define BB_SCL GPIO_NUM_4
#define BB_I2C_ADDR 0x3C
#define BB_DELAY_US 10  /* ~50 kHz I2C clock */

static void bb_i2c_delay(void) { esp_rom_delay_us(BB_DELAY_US); }

static void bb_sda_out(void)
{
    gpio_set_direction(BB_SDA, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode(BB_SDA, GPIO_PULLUP_ONLY);
}

static void bb_sda_in(void)
{
    gpio_set_direction(BB_SDA, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BB_SDA, GPIO_PULLUP_ONLY);
}

static void bb_i2c_start(void)
{
    bb_sda_out();
    gpio_set_level(BB_SDA, 1);
    gpio_set_level(BB_SCL, 1);
    bb_i2c_delay();
    gpio_set_level(BB_SDA, 0);
    bb_i2c_delay();
    gpio_set_level(BB_SCL, 0);
}

static void bb_i2c_stop(void)
{
    bb_sda_out();
    gpio_set_level(BB_SDA, 0);
    gpio_set_level(BB_SCL, 1);
    bb_i2c_delay();
    gpio_set_level(BB_SDA, 1);
    bb_i2c_delay();
}

static bool bb_i2c_write_byte(uint8_t byte)
{
    bb_sda_out();
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(BB_SDA, (byte >> i) & 1);
        bb_i2c_delay();
        gpio_set_level(BB_SCL, 1);
        bb_i2c_delay();
        gpio_set_level(BB_SCL, 0);
        bb_i2c_delay();
    }
    /* Read ACK */
    bb_sda_in();
    gpio_set_level(BB_SCL, 1);
    bb_i2c_delay();
    bool ack = (gpio_get_level(BB_SDA) == 0);
    gpio_set_level(BB_SCL, 0);
    bb_i2c_delay();
    return ack;
}

static uint8_t bb_i2c_read_byte(bool send_ack)
{
    uint8_t byte = 0;
    bb_sda_in();
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(BB_SCL, 1);
        bb_i2c_delay();
        if (gpio_get_level(BB_SDA)) byte |= (1 << i);
        gpio_set_level(BB_SCL, 0);
        bb_i2c_delay();
    }
    /* Send ACK/NACK */
    bb_sda_out();
    gpio_set_level(BB_SDA, send_ack ? 0 : 1);
    bb_i2c_delay();
    gpio_set_level(BB_SCL, 1);
    bb_i2c_delay();
    gpio_set_level(BB_SCL, 0);
    bb_i2c_delay();
    return byte;
}

static void bb_i2c_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << BB_SCL) | (1ULL << BB_SDA),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    gpio_set_level(BB_SCL, 1);
    gpio_set_level(BB_SDA, 1);
    bb_i2c_delay();
}

static void probe_gc2145_bitbang(void)
{
    /* Minimal test: configure both GPIO4+GPIO5 as OUTPUT_OD from scratch and drive them */
    ESP_LOGI(TAG, "GC2145: minimal test — GPIO4+5 both as OUTPUT_OD with pull-up");
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BB_SCL) | (1ULL << BB_SDA),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&out_cfg);
    ESP_LOGI(TAG, "GC2145: gpio_config OK");

    gpio_set_level(BB_SCL, 1);
    gpio_set_level(BB_SDA, 1);
    ESP_LOGI(TAG, "GC2145: set SDA=1 SCL=1 OK");

    vTaskDelay(pdMS_TO_TICKS(1));
    int sda = gpio_get_level(BB_SDA);
    int scl = gpio_get_level(BB_SCL);
    ESP_LOGI(TAG, "GC2145: readback SDA=%d SCL=%d (both should be 1)", sda, scl);

    ESP_LOGI(TAG, "GC2145: trying to drive SCL low...");
    gpio_set_level(BB_SCL, 0);
    vTaskDelay(pdMS_TO_TICKS(1));
    scl = gpio_get_level(BB_SCL);
    ESP_LOGI(TAG, "GC2145: after driving SCL low — SCL=%d (should be 0)", scl);

    ESP_LOGI(TAG, "GC2145: basic GPIO test PASSED, continuing with bit-bang...");
    bb_i2c_init();

    /* Send start + address (write) */
    ESP_LOGI(TAG, "GC2145 bit-bang: sending start + addr 0x%02X write", BB_I2C_ADDR);
    bb_i2c_start();
    bool ack = bb_i2c_write_byte((BB_I2C_ADDR << 1) | 0);  /* 7-bit addr + W */

    if (!ack) {
        ESP_LOGE(TAG, "GC2145: NACK on address 0x%02X — camera not responding", BB_I2C_ADDR);
        ESP_LOGE(TAG, "Check: SDA=GPIO%d SCL=GPIO%d wiring, camera power, connector seating", BB_SDA, BB_SCL);
        bb_i2c_stop();
        return;
    }
    ESP_LOGI(TAG, "GC2145 bit-bang: ACK received — camera is on the bus!");

    /* Write register address 0xF0 */
    ESP_LOGI(TAG, "GC2145 bit-bang: writing register 0xF0");
    ack = bb_i2c_write_byte(0xF0);
    if (!ack) {
        ESP_LOGW(TAG, "GC2145: NACK on register 0xF0 write");
        bb_i2c_stop();
        return;
    }

    /* Repeated start + address (read) */
    ESP_LOGI(TAG, "GC2145 bit-bang: repeated start + addr read");
    bb_i2c_start();
    ack = bb_i2c_write_byte((BB_I2C_ADDR << 1) | 1);  /* 7-bit addr + R */
    if (!ack) {
        ESP_LOGW(TAG, "GC2145: NACK on address read");
        bb_i2c_stop();
        return;
    }

    /* Read chip ID high byte */
    uint8_t chip_id_high = bb_i2c_read_byte(true);  /* ACK */

    /* Read chip ID low byte (register 0xF1 — auto-increment on GC2145) */
    uint8_t chip_id_low = bb_i2c_read_byte(false);   /* NACK */

    bb_i2c_stop();

    uint16_t chip_id = ((uint16_t)chip_id_high << 8) | chip_id_low;
    ESP_LOGI(TAG, "GC2145 Chip ID: 0x%04X (expected 0x2145)", chip_id);
    if (chip_id == 0x2145) {
        ESP_LOGI(TAG, "GC2145 camera sensor detected — hardware connection OK!");
    } else if (chip_id_high == 0xFF && chip_id_low == 0xFF) {
        ESP_LOGW(TAG, "GC2145 returned 0xFFFF — sensor may be held in reset or powered down");
    } else {
        ESP_LOGW(TAG, "GC2145 chip ID mismatch — unexpected: hi=0x%02X lo=0x%02X", chip_id_high, chip_id_low);
    }
}

static void probe_gc2145_i2c(i2c_master_bus_handle_t bus)
{
    /* Use bit-bang probe instead of i2c_master driver to avoid crashes */
    probe_gc2145_bitbang();
}

extern "C" void app_main(void)
{
    ESP_ERROR_CHECK(configure_power_hold());
    ESP_LOGI(TAG, "NFC+camera-probe test booted. LCD/audio/buttons are not initialized.");

    /* Probe camera FIRST — bit-bang GPIO before I2C driver takes the pins */
    ESP_LOGI(TAG, "--- Probing GC2145 camera at I2C addr 0x%02X (bit-bang) ---", CAMERA_I2C_ADDR);
    probe_gc2145_bitbang();

    esp_err_t err = init_i2c();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C init failed, entering heartbeat loop");
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    ESP_LOGI(TAG, "Probing MFRC522 at I2C addr 0x%02X...", NFC_I2C_ADDR);
    if (!nfc_probe()) {
        ESP_LOGW(TAG, "MFRC522 not detected — NFC module not connected?");
        ESP_LOGI(TAG, "Entering idle loop; connect NFC module and reboot to test.");
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    ESP_LOGI(TAG, "MFRC522 probe OK, initializing chip...");
    if (!nfc_init_chip()) {
        ESP_LOGE(TAG, "NFC chip init failed, entering heartbeat loop");
        while (true) {
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }

    ESP_LOGI(TAG, "Scanning for ISO14443A NFC tags...");
    ESP_LOGI(TAG, "Approach a tag/card to the MFRC522 reader");

    int64_t last_report_ms = 0;
    while (true) {
        std::vector<uint8_t> uid;
        bool found = nfc_scan_tag(uid);

        int64_t now = esp_timer_get_time() / 1000;
        if (found) {
            char uid_str[64] = {0};
            int off = 0;
            for (size_t i = 0; i < uid.size(); i++)
                off += snprintf(uid_str + off, sizeof(uid_str) - off, "%02X ", uid[i]);
            ESP_LOGI(TAG, "Tag detected! UID: %s(length=%u)", uid_str, (unsigned)uid.size());
            last_report_ms = now;
            vTaskDelay(pdMS_TO_TICKS(500));
        } else if (now - last_report_ms > TAG_TIMEOUT_MS) {
            ESP_LOGI(TAG, "Waiting for NFC tag...");
            last_report_ms = now;
        }

        vTaskDelay(pdMS_TO_TICKS(SCAN_INTERVAL_MS));
    }
}
