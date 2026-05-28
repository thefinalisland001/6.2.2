/**
 * GC2145 Camera Diagnostic Tool — DOIT AI Eye Vision
 *
 * Phased hardware diagnostic: tests each signal layer independently
 * and prints measurement hints for multimeter / oscilloscope probing.
 *
 * 24-pin connector  <->  ESP32-S3 GPIO mapping (from PCB design):
 * ┌──────┬───────────────┬──────────┐
 * │ Pin  │ Signal        │ ESP32 GPIO│
 * ├──────┼───────────────┼──────────┤
 * │  1   │ VCC / IOVDD   │ 3.3V     │
 * │  2   │ AGND          │ GND      │
 * │  3   │ SCL / SBCL    │ IO4      │
 * │  4   │ DOUT7         │ IO40     │
 * │  5   │ SDA / SBDA    │ IO5      │
 * │  6   │ VSYNC         │ IO43     │
 * │  7   │ RESETB        │ NC (HW tied high) │
 * │  8   │ DOUT6         │ IO39     │
 * │  9   │ PWDN          │ NC (HW tied low)  │
 * │ 10   │ DGND          │ GND      │
 * │ 11   │ DOUT5         │ IO38     │
 * │ 12   │ MCLK          │ IO2      │
 * │ 13   │ DOUT4         │ IO21     │
 * │ 14   │ PCLK          │ IO1      │
 * │ 15   │ DGND          │ GND      │
 * │ 16   │ DOUT3         │ IO9      │
 * │ 17   │ HSYNC         │ IO44     │
 * │ 18   │ DOUT2         │ IO18     │
 * │ 19   │ DVDD          │ 1.8V     │
 * │ 20   │ DOUT1         │ IO8      │
 * │ 21   │ AVDD          │ 2.8V     │
 * │ 22   │ DOUT0         │ IO13     │
 * │ 23   │ AGND          │ GND      │
 * │ 24   │ VCC / IOVDD   │ 3.3V     │
 * └──────┴───────────────┴──────────┘
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include "rom/ets_sys.h"

/* ── Pin definitions (DOIT AI Eye Vision board) ─────────────────────── */

#define PWR_HOLD_GPIO       GPIO_NUM_10
#define I2C_SCL_GPIO        GPIO_NUM_4
#define I2C_SDA_GPIO        GPIO_NUM_5
#define XCLK_GPIO           GPIO_NUM_2
#define PCLK_GPIO           GPIO_NUM_1
#define VSYNC_GPIO          GPIO_NUM_43
#define HREF_GPIO           GPIO_NUM_44
#define D0_GPIO             GPIO_NUM_13
#define D1_GPIO             GPIO_NUM_8
#define D2_GPIO             GPIO_NUM_18
#define D3_GPIO             GPIO_NUM_9
#define D4_GPIO             GPIO_NUM_21
#define D5_GPIO             GPIO_NUM_38
#define D6_GPIO             GPIO_NUM_39
#define D7_GPIO             GPIO_NUM_40

#define XCLK_FREQ_HZ        20000000
#define I2C_FREQ_HZ         100000
#define GC2145_I2C_ADDR     0x3C
#define GC2145_WRITE_ADDR   (GC2145_I2C_ADDR << 1)   /* 0x78 */
#define GC2145_READ_ADDR    ((GC2145_I2C_ADDR << 1) | 1) /* 0x79 */
#define CAPTURE_TIMEOUT_MS  2000

static const char *TAG = "cam_diag";

/* ── helpers ────────────────────────────────────────────────────────── */

static int64_t uptime_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void delay_us(uint32_t us)
{
    esp_rom_delay_us(us);
}

/* ── phase 0: 24-pin mapping table ──────────────────────────────────── */

static void print_pin_mapping(void)
{
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "╔══════════════════════════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║  24-PIN CONNECTOR  <->  ESP32-S3 GPIO  MAPPING              ║");
    ESP_LOGI(TAG, "╠════╤═════════════════╤══════════╤═══════════════════════════╣");
    ESP_LOGI(TAG, "║ Pin│ Signal          │ ESP32    │ Notes                     ║");
    ESP_LOGI(TAG, "╟────┼─────────────────┼──────────┼───────────────────────────╢");
    ESP_LOGI(TAG, "║  1 │ VCC / IOVDD     │ 3.3V     │ I/O supply, always ON     ║");
    ESP_LOGI(TAG, "║  2 │ AGND            │ GND      │ Analog ground             ║");
    ESP_LOGI(TAG, "║  3 │ SCL / SBCL      │ IO4      │ I2C clock (pull-up)       ║");
    ESP_LOGI(TAG, "║  4 │ DOUT7           │ IO40     │ Data bit 7                ║");
    ESP_LOGI(TAG, "║  5 │ SDA / SBDA      │ IO5      │ I2C data  (pull-up)       ║");
    ESP_LOGI(TAG, "║  6 │ VSYNC           │ IO43     │ Frame sync                ║");
    ESP_LOGI(TAG, "║  7 │ RESETB          │ NC       │ MUST be 3.3V (HW tie HI)  ║");
    ESP_LOGI(TAG, "║  8 │ DOUT6           │ IO39     │ Data bit 6                ║");
    ESP_LOGI(TAG, "║  9 │ PWDN            │ NC       │ MUST be 0V (HW tie LO)    ║");
    ESP_LOGI(TAG, "║ 10 │ DGND            │ GND      │ Digital ground            ║");
    ESP_LOGI(TAG, "║ 11 │ DOUT5           │ IO38     │ Data bit 5                ║");
    ESP_LOGI(TAG, "║ 12 │ MCLK            │ IO2      │ Master clk (20MHz from ESP)║");
    ESP_LOGI(TAG, "║ 13 │ DOUT4           │ IO21     │ Data bit 4                ║");
    ESP_LOGI(TAG, "║ 14 │ PCLK            │ IO1      │ Pixel clk (from sensor)   ║");
    ESP_LOGI(TAG, "║ 15 │ DGND            │ GND      │ Digital ground            ║");
    ESP_LOGI(TAG, "║ 16 │ DOUT3           │ IO9      │ Data bit 3                ║");
    ESP_LOGI(TAG, "║ 17 │ HSYNC           │ IO44     │ Line sync                 ║");
    ESP_LOGI(TAG, "║ 18 │ DOUT2           │ IO18     │ Data bit 2                ║");
    ESP_LOGI(TAG, "║ 19 │ DVDD            │ 1.8V     │ Digital core (from LDO)   ║");
    ESP_LOGI(TAG, "║ 20 │ DOUT1           │ IO8      │ Data bit 1                ║");
    ESP_LOGI(TAG, "║ 21 │ AVDD            │ 2.8V     │ Analog core (from LDO)    ║");
    ESP_LOGI(TAG, "║ 22 │ DOUT0           │ IO13     │ Data bit 0                ║");
    ESP_LOGI(TAG, "║ 23 │ AGND            │ GND      │ Analog ground             ║");
    ESP_LOGI(TAG, "║ 24 │ VCC / IOVDD     │ 3.3V     │ I/O supply, always ON     ║");
    ESP_LOGI(TAG, "╚════╧═════════════════╧══════════╧═══════════════════════════╝");
    ESP_LOGI(TAG, "");
}

/* ── phase 1: power hold ────────────────────────────────────────────── */

static esp_err_t phase_power_hold(void)
{
    ESP_LOGI(TAG, "─── Phase 1: Power Hold ───────────────");
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PWR_HOLD_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "GPIO%d config fail", PWR_HOLD_GPIO);

    if (rtc_gpio_is_valid_gpio(PWR_HOLD_GPIO)) {
        rtc_gpio_hold_dis(PWR_HOLD_GPIO);
    }
    ESP_RETURN_ON_ERROR(gpio_set_level(PWR_HOLD_GPIO, 1), TAG, "GPIO%d set high fail", PWR_HOLD_GPIO);
    ESP_LOGI(TAG, "  GPIO%d = HIGH [OK] power hold enabled", PWR_HOLD_GPIO);
    return ESP_OK;
}

/* ── phase 2: XCLK generation ───────────────────────────────────────── */

static esp_err_t phase_xclk_start(void)
{
    ESP_LOGI(TAG, "─── Phase 2: XCLK / MCLK (GPIO%d → Pin 12) ──", XCLK_GPIO);

    ledc_timer_config_t timer = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_2_BIT,
        .timer_num       = LEDC_TIMER_0,
        .freq_hz         = XCLK_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  LEDC timer config FAILED: %s", esp_err_to_name(err));
        return err;
    }

    ledc_channel_config_t channel = {
        .gpio_num   = XCLK_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_0,
        .timer_sel  = LEDC_TIMER_0,
        .duty       = 1,
        .hpoint     = 0,
        .flags      = { .output_invert = false },
    };
    err = ledc_channel_config(&channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  LEDC channel config FAILED: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "  GPIO%d configured as 20MHz XCLK output", XCLK_GPIO);
    ESP_LOGI(TAG, "  >> MEASURE Pin 12 (MCLK) — multimeter: ~1.6V avg");
    ESP_LOGI(TAG, "  >> MEASURE Pin 12 (MCLK) — oscilloscope: 20MHz square wave");
    return ESP_OK;
}

/* ── phase 3: static pin level check (no I2C comm) ──────────────────── */

static esp_err_t phase_static_pin_check(void)
{
    ESP_LOGI(TAG, "─── Phase 3: Static Pin Level Check ─────");

    /* Configure SCL and SDA as inputs first to read idle state */
    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << I2C_SCL_GPIO) | (1ULL << I2C_SDA_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_cfg);
    vTaskDelay(pdMS_TO_TICKS(10));

    int scl = gpio_get_level(I2C_SCL_GPIO);
    int sda = gpio_get_level(I2C_SDA_GPIO);

    ESP_LOGI(TAG, "  IO4 (SCL → Pin 3):  %s (expected HIGH / 3.3V)", scl ? "HIGH [OK]" : "LOW [!!]");
    ESP_LOGI(TAG, "  IO5 (SDA -> Pin 5):  %s (expected HIGH / 3.3V)", sda ? "HIGH [OK]" : "LOW [!!]");

    if (!scl || !sda) {
        ESP_LOGW(TAG, "  >> WARNING: I2C bus line(s) pulled LOW!");
        ESP_LOGW(TAG, "  >> Possible causes:");
        ESP_LOGW(TAG, "  >>   - External pull-up resistors missing or wrong value");
        ESP_LOGW(TAG, "  >>   - Another device on bus holding line low");
        ESP_LOGW(TAG, "  >>   - PCB short to GND on IO4 or IO5");
        ESP_LOGW(TAG, "  >> Measure with multimeter (powered on): Pin3/Pin5 to GND");
    } else {
        ESP_LOGI(TAG, "  I2C bus idle state OK — both lines HIGH");
    }
    return ESP_OK;
}

/* ── phase 4: bit-bang I2C CHIP ID read ─────────────────────────────── */

static esp_err_t bitbang_i2c_configure_pins(void)
{
    /* Open-drain output: set to 1 to release (pull-up pulls high),
     * set to 0 to drive low. gpio_get_level() reads actual pin state. */
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << I2C_SCL_GPIO) | (1ULL << I2C_SDA_GPIO),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&cfg);
}

static void bb_i2c_start(void)
{
    gpio_set_level(I2C_SDA_GPIO, 1);
    gpio_set_level(I2C_SCL_GPIO, 1);
    delay_us(5);
    gpio_set_level(I2C_SDA_GPIO, 0);
    delay_us(5);
    gpio_set_level(I2C_SCL_GPIO, 0);
    delay_us(2);
}

static void bb_i2c_stop(void)
{
    gpio_set_level(I2C_SDA_GPIO, 0);
    delay_us(2);
    gpio_set_level(I2C_SCL_GPIO, 1);
    delay_us(5);
    gpio_set_level(I2C_SDA_GPIO, 1);
    delay_us(5);
}

static bool bb_i2c_write_byte(uint8_t byte)
{
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(I2C_SDA_GPIO, (byte >> i) & 1);
        delay_us(2);
        gpio_set_level(I2C_SCL_GPIO, 1);
        delay_us(5);
        gpio_set_level(I2C_SCL_GPIO, 0);
        delay_us(2);
    }
    /* Release SDA, read ACK */
    gpio_set_level(I2C_SDA_GPIO, 1);
    delay_us(2);
    gpio_set_level(I2C_SCL_GPIO, 1);
    delay_us(3);
    bool ack = (gpio_get_level(I2C_SDA_GPIO) == 0);
    delay_us(2);
    gpio_set_level(I2C_SCL_GPIO, 0);
    delay_us(2);
    return ack;
}

static uint8_t bb_i2c_read_byte(bool send_ack)
{
    uint8_t byte = 0;
    gpio_set_level(I2C_SDA_GPIO, 1);
    for (int i = 7; i >= 0; i--) {
        delay_us(2);
        gpio_set_level(I2C_SCL_GPIO, 1);
        delay_us(4);
        if (gpio_get_level(I2C_SDA_GPIO)) {
            byte |= (1 << i);
        }
        gpio_set_level(I2C_SCL_GPIO, 0);
        delay_us(2);
    }
    gpio_set_level(I2C_SDA_GPIO, send_ack ? 0 : 1);
    delay_us(2);
    gpio_set_level(I2C_SCL_GPIO, 1);
    delay_us(5);
    gpio_set_level(I2C_SCL_GPIO, 0);
    delay_us(2);
    gpio_set_level(I2C_SDA_GPIO, 1);
    return byte;
}

static esp_err_t bitbang_read_reg(uint8_t reg_addr, uint8_t *value)
{
    /* Write phase: device_addr + reg_addr */
    bb_i2c_start();
    if (!bb_i2c_write_byte(GC2145_WRITE_ADDR)) {
        bb_i2c_stop();
        return ESP_ERR_TIMEOUT; /* NACK on device address */
    }
    if (!bb_i2c_write_byte(reg_addr)) {
        bb_i2c_stop();
        return ESP_ERR_TIMEOUT; /* NACK on register address */
    }
    /* Read phase */
    bb_i2c_start();
    if (!bb_i2c_write_byte(GC2145_READ_ADDR)) {
        bb_i2c_stop();
        return ESP_ERR_TIMEOUT; /* NACK on read address */
    }
    *value = bb_i2c_read_byte(false); /* NACK after last byte */
    bb_i2c_stop();
    return ESP_OK;
}

static esp_err_t phase_bitbang_chip_id(void)
{
    ESP_LOGI(TAG, "─── Phase 4: Bit-Bang I2C CHIP ID Read ──");
    ESP_LOGI(TAG, "  Using direct GPIO bit-bang (no I2C driver)");
    ESP_LOGI(TAG, "  SCL=IO4 (Pin 3), SDA=IO5 (Pin 5)");

    esp_err_t err = bitbang_i2c_configure_pins();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  GPIO config failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Release both lines */
    gpio_set_level(I2C_SCL_GPIO, 1);
    gpio_set_level(I2C_SDA_GPIO, 1);
    delay_us(50);

    /* Check SDA is high before starting */
    if (gpio_get_level(I2C_SDA_GPIO) == 0) {
        ESP_LOGE(TAG, "  SDA is LOW before any I2C transaction!");
        ESP_LOGE(TAG, "  >> GC2145 or another device is holding SDA low");
        ESP_LOGE(TAG, "  >> Check Pin 5 voltage with multimeter");
        ESP_LOGE(TAG, "  >> Try: send 9 SCL pulses to unstick slave (recovery)");

        /* Attempt SCL toggling recovery (9 clock pulses) */
        ESP_LOGI(TAG, "  Attempting bus recovery (9 SCL pulses)...");
        for (int i = 0; i < 9; i++) {
            gpio_set_level(I2C_SCL_GPIO, 0);
            delay_us(5);
            gpio_set_level(I2C_SCL_GPIO, 1);
            delay_us(5);
        }

        if (gpio_get_level(I2C_SDA_GPIO) == 0) {
            ESP_LOGE(TAG, "  Recovery FAILED: SDA still LOW after recovery");
            return ESP_FAIL;
        }
        ESP_LOGI(TAG, "  Recovery OK: SDA released after SCL toggling");
    }

    ESP_LOGI(TAG, "  Sending: START + 0x78 (GC2145 write addr) ...");

    /* Read CHIP ID high byte (reg 0xF0) */
    uint8_t id_high = 0;
    err = bitbang_read_reg(0xF0, &id_high);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  Read reg 0xF0 FAILED — no ACK from device");
        ESP_LOGE(TAG, "  >> GC2145 is NOT responding at I2C addr 0x3C");
        ESP_LOGE(TAG, "  >> Check with multimeter:");
        ESP_LOGE(TAG, "  >>   Pin 19 (DVDD) = 1.8V ?");
        ESP_LOGE(TAG, "  >>   Pin 21 (AVDD) = 2.8V ?");
        ESP_LOGE(TAG, "  >>   Pin  7 (RESETB) = 3.3V ?");
        ESP_LOGE(TAG, "  >>   Pin  9 (PWDN) = 0V ?");
        ESP_LOGE(TAG, "  >>   Pin 12 (MCLK) = ~1.6V avg (20MHz) ?");
        ESP_LOGE(TAG, "  >> If all voltages OK, GC2145 module or FPC may be faulty");
        return err;
    }

    /* Read CHIP ID low byte (reg 0xF1) */
    uint8_t id_low = 0;
    err = bitbang_read_reg(0xF1, &id_low);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  Read reg 0xF1 FAILED after reg 0xF0 succeeded");
        return err;
    }

    uint16_t chip_id = ((uint16_t)id_high << 8) | id_low;
    ESP_LOGI(TAG, "  CHIP ID = 0x%04X (expected 0x2145)", chip_id);

    if (chip_id == 0x2145) {
        ESP_LOGI(TAG, "  [OK] CHIP ID MATCH - GC2145 is alive and communicating!");
        return ESP_OK;
    } else {
        ESP_LOGE(TAG, "  [!!] CHIP ID MISMATCH - unexpected sensor or comm error");
        return ESP_FAIL;
    }
}

/* ── phase 5: I2C driver-based probe ────────────────────────────────── */

static esp_err_t phase_i2c_driver_probe(void)
{
    ESP_LOGI(TAG, "─── Phase 5: I2C Driver-Based Probe ─────");

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port         = I2C_NUM_0,
        .sda_io_num       = I2C_SDA_GPIO,
        .scl_io_num       = I2C_SCL_GPIO,
        .clk_source       = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags            = { .enable_internal_pullup = true },
    };
    i2c_master_bus_handle_t bus;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  I2C bus init FAILED: %s", esp_err_to_name(err));
        return err;
    }

    /* Probe GC2145 at 0x3C */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = GC2145_I2C_ADDR,
        .scl_speed_hz    = I2C_FREQ_HZ,
    };
    i2c_master_dev_handle_t dev;
    err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  I2C add device FAILED: %s", esp_err_to_name(err));
        i2c_del_master_bus(bus);
        return err;
    }

    /* Read chip ID via I2C driver */
    uint8_t reg = 0xF0;
    uint8_t id_high = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &id_high, 1, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  I2C read reg 0xF0 FAILED (driver): %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }

    reg = 0xF1;
    uint8_t id_low = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &id_low, 1, 10);
    i2c_master_bus_rm_device(dev);
    i2c_del_master_bus(bus);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  I2C read reg 0xF1 FAILED (driver): %s", esp_err_to_name(err));
        return err;
    }

    uint16_t chip_id = ((uint16_t)id_high << 8) | id_low;
    ESP_LOGI(TAG, "  CHIP ID = 0x%04X (expected 0x2145)", chip_id);
    if (chip_id == 0x2145) {
        ESP_LOGI(TAG, "  [OK] I2C driver probe PASSED");
        return ESP_OK;
    } else {
        ESP_LOGE(TAG, "  [!!] CHIP ID MISMATCH");
        return ESP_FAIL;
    }
}

/* ── phase 6: full camera init + frame capture ──────────────────────── */

static esp_err_t phase_full_camera(void)
{
    ESP_LOGI(TAG, "─── Phase 6: Full Camera Init + Frame Capture ──");

    esp_cam_ctlr_dvp_pin_config_t dvp_pin = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io    = { D0_GPIO, D1_GPIO, D2_GPIO, D3_GPIO,
                        D4_GPIO, D5_GPIO, D6_GPIO, D7_GPIO },
        .vsync_io   = VSYNC_GPIO,
        .de_io      = HREF_GPIO,
        .pclk_io    = PCLK_GPIO,
        .xclk_io    = XCLK_GPIO,
    };

    esp_video_init_sccb_config_t sccb = {
        .init_sccb  = true,
        .i2c_config = {
            .port    = I2C_NUM_0,
            .scl_pin = I2C_SCL_GPIO,
            .sda_pin = I2C_SDA_GPIO,
        },
        .freq       = I2C_FREQ_HZ,
    };

    esp_video_init_dvp_config_t dvp = {
        .sccb_config  = sccb,
        .reset_pin    = GPIO_NUM_NC,
        .pwdn_pin     = GPIO_NUM_NC,
        .dvp_pin      = dvp_pin,
        .xclk_freq    = XCLK_FREQ_HZ,
    };

    esp_video_init_config_t cfg = { .dvp = &dvp };

    ESP_LOGI(TAG, "  Calling esp_video_init() ...");
    esp_err_t err = esp_video_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  esp_video_init FAILED: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "  esp_video_init OK");

    int fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (fd < 0) {
        ESP_LOGE(TAG, "  open(%s) FAILED errno=%d", ESP_VIDEO_DVP_DEVICE_NAME, errno);
        return ESP_FAIL;
    }

    /* Query capabilities */
    struct v4l2_capability cap = {};
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
        ESP_LOGI(TAG, "  Video device: driver=%s card=%s bus=%s", cap.driver, cap.card, cap.bus_info);
    }

    /* Query format */
    struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
    if (ioctl(fd, VIDIOC_G_FMT, &fmt) == 0) {
        ESP_LOGI(TAG, "  Frame: %lux%lu, fourcc=0x%08" PRIX32,
                 fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.pixelformat);
    }

    /* Stream on + capture frames */
    struct v4l2_requestbuffers req = {
        .count  = 1,
        .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0) {
        ESP_LOGE(TAG, "  VIDIOC_REQBUFS FAILED");
        close(fd);
        return ESP_FAIL;
    }

    struct v4l2_buffer buf = {
        .type   = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
        .index  = 0,
    };
    if (ioctl(fd, VIDIOC_QUERYBUF, &buf) != 0) {
        ESP_LOGE(TAG, "  VIDIOC_QUERYBUF FAILED");
        close(fd);
        return ESP_FAIL;
    }

    void *mmap_ptr = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
    if (mmap_ptr == MAP_FAILED) {
        ESP_LOGE(TAG, "  mmap FAILED");
        close(fd);
        return ESP_FAIL;
    }

    if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
        ESP_LOGE(TAG, "  VIDIOC_QBUF FAILED");
        munmap(mmap_ptr, buf.length);
        close(fd);
        return ESP_FAIL;
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "  VIDIOC_STREAMON FAILED");
        munmap(mmap_ptr, buf.length);
        close(fd);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "  Streaming started — capturing frames...");
    ESP_LOGI(TAG, "  >> MEASURE Pin 14 (PCLK): should see MHz square wave");
    ESP_LOGI(TAG, "  >> MEASURE Pin 6 (VSYNC): should see ~15Hz pulse");
    ESP_LOGI(TAG, "  >> MEASURE Pin 17 (HSYNC): should see high-freq pulse");

    uint32_t frame_count = 0;
    int64_t start_ms = uptime_ms();
    bool stream_ok = true;

    for (int i = 0; i < 60; i++) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };

        int ready = select(fd + 1, &fds, NULL, NULL, &tv);
        if (ready < 0) { ESP_LOGE(TAG, "  select FAILED"); break; }
        if (ready == 0) { ESP_LOGW(TAG, "  Frame timeout"); stream_ok = false; break; }

        struct v4l2_buffer frame = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
        if (ioctl(fd, VIDIOC_DQBUF, &frame) != 0) {
            ESP_LOGE(TAG, "  DQBUF FAILED"); stream_ok = false; break;
        }

        frame_count++;
        if ((frame_count % 15) == 0) {
            int64_t elapsed = uptime_ms() - start_ms;
            ESP_LOGI(TAG, "  Frames: %" PRIu32 "  elapsed: %" PRId64 "ms  bytesused: %u",
                     frame_count, elapsed, frame.bytesused);
        }

        if (ioctl(fd, VIDIOC_QBUF, &frame) != 0) {
            ESP_LOGE(TAG, "  QBUF FAILED"); stream_ok = false; break;
        }
    }

    ioctl(fd, VIDIOC_STREAMOFF, &type);
    munmap(mmap_ptr, buf.length);
    close(fd);

    if (stream_ok && frame_count > 0) {
        ESP_LOGI(TAG, "  [OK] Camera streaming OK - %" PRIu32 " frames captured", frame_count);
        return ESP_OK;
    }
    ESP_LOGE(TAG, "  [!!] Camera streaming FAILED");
    return ESP_FAIL;
}

/* ── main ───────────────────────────────────────────────────────────── */

void app_main(void)
{
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "╔══════════════════════════════════════╗");
    ESP_LOGI(TAG, "║  GC2145 CAMERA DIAGNOSTIC TOOL       ║");
    ESP_LOGI(TAG, "║  DOIT AI Eye Vision Board            ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════╝");
    ESP_LOGI(TAG, "");

    /* Always print the mapping first for reference */
    print_pin_mapping();

    /* ── Phase 1: Power Hold ────────────── */
    esp_err_t err = phase_power_hold();
    if (err != ESP_OK) goto heartbeat;

    /* Short pause for user to connect probes */
    ESP_LOGI(TAG, "  Waiting 3s — connect multimeter probes now...");
    vTaskDelay(pdMS_TO_TICKS(3000));

    /* ── Phase 2: XCLK ──────────────────── */
    err = phase_xclk_start();
    ESP_LOGI(TAG, "  Phase 2 result: %s", err == ESP_OK ? "PASS" : "FAIL");
    ESP_LOGI(TAG, "");

    /* ── Phase 3: Static pin check ──────── */
    err = phase_static_pin_check();
    ESP_LOGI(TAG, "  Phase 3 result: %s (informational only)", err == ESP_OK ? "OK" : "WARN");
    ESP_LOGI(TAG, "");

    /* ── Phase 4: Bit-bang I2C ──────────── */
    err = phase_bitbang_chip_id();
    ESP_LOGI(TAG, "  Phase 4 result: %s", err == ESP_OK ? "PASS" : "FAIL");
    ESP_LOGI(TAG, "");

    /* ── Phase 5: I2C driver probe ──────── */
    err = phase_i2c_driver_probe();
    ESP_LOGI(TAG, "  Phase 5 result: %s", err == ESP_OK ? "PASS" : "FAIL");
    ESP_LOGI(TAG, "");

    /* ── Phase 6: Full camera ───────────── */
    if (err == ESP_OK) {
        err = phase_full_camera();
        ESP_LOGI(TAG, "  Phase 6 result: %s", err == ESP_OK ? "PASS" : "FAIL");
    } else {
        ESP_LOGW(TAG, "  Phase 6 SKIPPED — I2C probe failed, full camera init would crash");
    }
    ESP_LOGI(TAG, "");

heartbeat:
    ESP_LOGI(TAG, "════════════════════════════════════════");
    ESP_LOGI(TAG, "  DIAGNOSTIC COMPLETE");
    ESP_LOGI(TAG, "  GPIO10 (power hold) remains HIGH");
    ESP_LOGI(TAG, "  Review results above and measure pins as indicated");
    ESP_LOGI(TAG, "════════════════════════════════════════");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "heartbeat — power hold still HIGH, XCLK still running");
    }
}
