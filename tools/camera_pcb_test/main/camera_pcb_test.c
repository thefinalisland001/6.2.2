/**
 * camera_pcb_test — 新PCB板 芯片与摄像头通讯诊断固件
 *
 * 测试顺序:
 *   Phase 1: 电源锁存
 *   Phase 2: 摄像头GPIO逐脚测试 (确保芯片引脚无损坏)
 *   Phase 3: I2C总线静态电平检测
 *   Phase 4: Bit-bang I2C 读取 GC2145 CHIP ID (纯GPIO, 绕过I2C驱动层)
 *   Phase 5: ESP-IDF I2C 驱动读取 CHIP ID
 *   Phase 6: esp_video 完整摄像头初始化 + 帧抓取
 *
 * 引脚定义 (来自 引脚介绍.md):
 *   I2C:     SCL=IO4,  SDA=IO5  (与ES8311/MFRC522共享)
 *   DVP:     D0=IO13, D1=IO8, D2=IO18, D3=IO9, D4=IO21
 *            D5=IO38, D6=IO39, D7=IO40
 *            PCLK=IO1, XCLK=IO2, VSYNC=IO43, HREF=IO44
 *   电源:    PWR_HOLD=IO10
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
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "linux/videodev2.h"

/* ==================== 引脚定义 ==================== */

#define PIN_PWR_HOLD GPIO_NUM_10

/* I2C (共享总线: ES8311 + MFRC522 + GC2145) */
#define PIN_I2C_SCL  GPIO_NUM_4
#define PIN_I2C_SDA  GPIO_NUM_5

/* 摄像头 DVP */
#define PIN_CAM_XCLK  GPIO_NUM_2
#define PIN_CAM_PCLK  GPIO_NUM_1
#define PIN_CAM_VSYNC GPIO_NUM_44  /* VSYNC = IO44 (PCB实际布线) */
#define PIN_CAM_HREF  GPIO_NUM_43  /* HREF  = IO43 (PCB实际布线) */
#define PIN_CAM_D0    GPIO_NUM_13
#define PIN_CAM_D1    GPIO_NUM_8
#define PIN_CAM_D2    GPIO_NUM_18
#define PIN_CAM_D3    GPIO_NUM_9
#define PIN_CAM_D4    GPIO_NUM_21
#define PIN_CAM_D5    GPIO_NUM_38
#define PIN_CAM_D6    GPIO_NUM_39
#define PIN_CAM_D7    GPIO_NUM_40

#define CAMERA_PIN_PWDN  GPIO_NUM_NC
#define CAMERA_PIN_RESET GPIO_NUM_NC

/* GC2145 I2C 地址 */
#define GC2145_ADDR_7BIT 0x3C
#define GC2145_ADDR_WRITE ((GC2145_ADDR_7BIT << 1) | 0)  /* 0x78 */
#define GC2145_ADDR_READ  ((GC2145_ADDR_7BIT << 1) | 1)  /* 0x79 */

/* GC2145 寄存器 */
#define GC2145_REG_CHIP_ID_HIGH 0xF0
#define GC2145_REG_CHIP_ID_LOW  0xF1
#define GC2145_EXPECTED_ID_HIGH 0x21
#define GC2145_EXPECTED_ID_LOW  0x45

/* ==================== 日志标签 ==================== */

static const char *TAG = "pcb_test";

/* ==================== 工具函数 ==================== */

static int64_t uptime_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* ==================== Phase 1: 电源锁存 ==================== */

static esp_err_t phase1_power_hold(void)
{
    ESP_LOGI(TAG, "===== Phase 1: Power Hold =====");

    const gpio_num_t gpio = PIN_PWR_HOLD;
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "config GPIO%d failed", gpio);

    if (rtc_gpio_is_valid_gpio(gpio)) {
        rtc_gpio_hold_dis(gpio);
    }

    ESP_RETURN_ON_ERROR(gpio_set_level(gpio, 1), TAG, "set GPIO%d HIGH failed", gpio);
    ESP_LOGI(TAG, "[PASS] GPIO%d = HIGH — power hold enabled", gpio);
    return ESP_OK;
}

/* ==================== Phase 2: GPIO 逐脚测试 ==================== */

/* 测试 GPIO 能否正常输出/输入 */
static bool test_gpio_output_input(gpio_num_t gpio, const char *name)
{
    /* 配置为开漏输出，先测试输出功能 */
    gpio_config_t cfg_out = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&cfg_out) != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] GPIO%d (%s): config OUTPUT_OD failed", gpio, name);
        return false;
    }

    /* 拉低 → 读回 → 释放 → 读回 — 各3次 */
    for (int i = 0; i < 3; i++) {
        gpio_set_level(gpio, 0);
        esp_rom_delay_us(50);
        if (gpio_get_level(gpio) != 0) {
            ESP_LOGE(TAG, "[FAIL] GPIO%d (%s): write LOW but read HIGH (iteration %d)", gpio, name, i);
            return false;
        }

        gpio_set_level(gpio, 1);
        esp_rom_delay_us(50);
        /* 开漏输出释放后，若外部上拉存在，读回1；否则可能是0 */
        int level = gpio_get_level(gpio);
        if (level != 1) {
            ESP_LOGW(TAG, "[WARN] GPIO%d (%s): write HIGH but read %d — no external pull-up? (iteration %d)", gpio, name, level, i);
        }
    }

    /* 配置为输入，读空闲电平 */
    gpio_config_t cfg_in = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg_in);
    int idle_level = gpio_get_level(gpio);

    ESP_LOGI(TAG, "[PASS] GPIO%d (%s): output OK, idle=%d", gpio, name, idle_level);
    return true;
}

static esp_err_t phase2_gpio_test(void)
{
    ESP_LOGI(TAG, "===== Phase 2: GPIO Pin-by-Pin Test =====");

    /* 只测试摄像头相关 GPIO，跳过已被外设占用的 */
    gpio_num_t cam_gpios[] = {
        PIN_I2C_SCL,   /* IO4  */
        PIN_I2C_SDA,   /* IO5  */
        PIN_CAM_XCLK,  /* IO2  */
        PIN_CAM_PCLK,  /* IO1  */
        PIN_CAM_VSYNC, /* IO43 */
        PIN_CAM_HREF,  /* IO44 */
        PIN_CAM_D0,    /* IO13 */
        PIN_CAM_D1,    /* IO8  */
        PIN_CAM_D2,    /* IO18 */
        PIN_CAM_D3,    /* IO9  */
        PIN_CAM_D4,    /* IO21 */
        PIN_CAM_D5,    /* IO38 */
        PIN_CAM_D6,    /* IO39 */
        PIN_CAM_D7,    /* IO40 */
    };
    const char *cam_names[] = {
        "I2C_SCL", "I2C_SDA",
        "XCLK", "PCLK", "VSYNC", "HREF",
        "D0", "D1", "D2", "D3",
        "D4", "D5", "D6", "D7",
    };

    int pass = 0, fail = 0;
    for (int i = 0; i < sizeof(cam_gpios) / sizeof(cam_gpios[0]); i++) {
        if (test_gpio_output_input(cam_gpios[i], cam_names[i])) {
            pass++;
        } else {
            fail++;
        }
    }

    ESP_LOGI(TAG, "GPIO test done: %d pass, %d fail", pass, fail);
    if (fail > 0) {
        ESP_LOGW(TAG, "Some GPIOs failed — possible PCB damage or short circuit");
    } else {
        ESP_LOGI(TAG, "[PASS] All %d camera GPIOs functional — ESP32-S3 chip OK", pass);
    }
    return (fail == 0) ? ESP_OK : ESP_FAIL;
}

/* ==================== Phase 3: I2C 静态电平检测 ==================== */

static esp_err_t phase3_i2c_static_check(void)
{
    ESP_LOGI(TAG, "===== Phase 3: I2C Bus Static Level Check =====");

    /* 先释放 I2C pin (之前的 GPIO 测试可能留下了配置) */
    gpio_reset_pin(PIN_I2C_SCL);
    gpio_reset_pin(PIN_I2C_SDA);

    /* 配置为输入，读空闲电平 */
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_I2C_SCL) | (1ULL << PIN_I2C_SDA),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    esp_rom_delay_us(100);

    int scl = gpio_get_level(PIN_I2C_SCL);
    int sda = gpio_get_level(PIN_I2C_SDA);

    ESP_LOGI(TAG, "I2C idle: SCL(IO%d)=%s, SDA(IO%d)=%s",
             PIN_I2C_SCL, scl ? "HIGH" : "LOW",
             PIN_I2C_SDA, sda ? "HIGH" : "LOW");

    if (!scl) {
        ESP_LOGE(TAG, "[FAIL] SCL is LOW — bus stuck or no pull-up resistor");
    }
    if (!sda) {
        ESP_LOGE(TAG, "[FAIL] SDA is LOW — another device holding bus, or no pull-up");
    }

    if (scl && sda) {
        ESP_LOGI(TAG, "[PASS] I2C bus idle HIGH — pull-up resistors present");
        return ESP_OK;
    }
    return ESP_FAIL;
}

/* ==================== Phase 4: Bit-bang I2C ==================== */

/* I2C 时序 (标准模式 100kHz) */
#define I2C_DELAY_US 5

static void i2c_delay(void)
{
    esp_rom_delay_us(I2C_DELAY_US);
}

/*
 * 标准 bit-bang I2C: 用 INPUT/OUTPUT 切换代替 OUTPUT_OD
 *
 * 原因: ESP32-S3 的 OUTPUT_OD 模式下 gpio_set_level(pin,1) 后
 * gpio_get_level 仍然读到 LOW，NMOS 可能未完全关断。
 * 改用 OUTPUT=0 拉低 / INPUT=Hi-Z 释放，彻底避免此问题。
 */
static void sda_low(void)
{
    gpio_set_direction(PIN_I2C_SDA, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_I2C_SDA, 0);
}

static void sda_high(void)
{
    gpio_set_direction(PIN_I2C_SDA, GPIO_MODE_INPUT);
}

static void scl_low(void)
{
    gpio_set_direction(PIN_I2C_SCL, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_I2C_SCL, 0);
}

static void scl_high(void)
{
    gpio_set_direction(PIN_I2C_SCL, GPIO_MODE_INPUT);
}

static int sda_read(void)
{
    return gpio_get_level(PIN_I2C_SDA);
}

static int scl_read(void)
{
    return gpio_get_level(PIN_I2C_SCL);
}

static void bitbang_i2c_init(void)
{
    /* SDA/SCL 都设为输入 (Hi-Z)，靠外部上拉至高电平 */
    gpio_reset_pin(PIN_I2C_SCL);
    gpio_reset_pin(PIN_I2C_SDA);

    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_I2C_SCL) | (1ULL << PIN_I2C_SDA),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    /* 初始状态: 总线释放 */
    i2c_delay();
}

static void bitbang_i2c_deinit(void)
{
    gpio_reset_pin(PIN_I2C_SCL);
    gpio_reset_pin(PIN_I2C_SDA);
}

/* I2C START: SDA高→低 时 SCL为高 */
static void i2c_start(void)
{
    sda_high();
    scl_high();
    i2c_delay();
    sda_low();
    i2c_delay();
    scl_low();
    i2c_delay();
}

/* I2C STOP: SDA低→高 时 SCL为高 */
static void i2c_stop(void)
{
    sda_low();
    scl_low();
    i2c_delay();
    scl_high();
    i2c_delay();
    sda_high();
    i2c_delay();
}

/* 发送1字节，返回ACK (0=ACK, 1=NACK) */
static int i2c_write_byte(uint8_t data)
{
    for (int i = 7; i >= 0; i--) {
        if (data & (1 << i)) {
            sda_high();
        } else {
            sda_low();
        }
        i2c_delay();
        scl_high();
        i2c_delay();
        scl_low();
        i2c_delay();
    }

    /* 释放SDA读ACK */
    sda_high();
    i2c_delay();
    scl_high();
    i2c_delay();
    int ack = sda_read();
    scl_low();
    i2c_delay();

    return ack; /* 0=ACK, 1=NACK */
}

/* 读取1字节，send_ack=1 发送ACK, =0 发送NACK */
static uint8_t i2c_read_byte(bool send_ack)
{
    uint8_t data = 0;
    sda_high(); /* 释放SDA让从设备驱动 */

    for (int i = 7; i >= 0; i--) {
        scl_high();
        i2c_delay();
        if (sda_read()) {
            data |= (1 << i);
        }
        scl_low();
        i2c_delay();
    }

    /* 发送ACK或NACK */
    if (send_ack) {
        sda_low();
    } else {
        sda_high();
    }
    i2c_delay();
    scl_high();
    i2c_delay();
    scl_low();
    i2c_delay();
    sda_high(); /* 释放 */
    i2c_delay();

    return data;
}

/* 尝试总线恢复: 发送9个SCL脉冲 */
static void i2c_try_unstuck(void)
{
    ESP_LOGW(TAG, "Attempting bus recovery: 9 SCL pulses...");
    sda_high(); /* 释放SDA */
    for (int i = 0; i < 9; i++) {
        scl_low();
        i2c_delay();
        scl_high();
        i2c_delay();
        /* 如果SDA在SCL为高时变为高电平，说明从设备释放了总线 */
        if (sda_read()) {
            ESP_LOGI(TAG, "Bus recovered at SCL pulse %d — SDA went HIGH", i + 1);
            break;
        }
    }
    scl_low();
    i2c_delay();
}

/* 扫描I2C总线，看哪些地址有设备响应 */
static void i2c_scan_bus(void)
{
    ESP_LOGI(TAG, "Scanning I2C bus (0x00–0x7F)...");
    int found = 0;
    for (int addr_7bit = 1; addr_7bit < 127; addr_7bit++) {
        i2c_start();
        int ack = i2c_write_byte((uint8_t)(addr_7bit << 1)); /* W bit */
        i2c_stop();

        if (ack == 0) {
            ESP_LOGI(TAG, "  Device found at 0x%02X (7-bit)", addr_7bit);
            found++;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "  No I2C devices found on bus — bus may be disconnected or unpowered");
    } else {
        ESP_LOGI(TAG, "  Total: %d device(s) found", found);
    }
}

/* Bit-bang 读取 GC2145 CHIP ID */
static esp_err_t phase4_bitbang_chipid(void)
{
    ESP_LOGI(TAG, "===== Phase 4: Bit-bang I2C CHIP ID Read =====");
    ESP_LOGI(TAG, "Using pure GPIO: SCL=IO%d SDA=IO%d", PIN_I2C_SCL, PIN_I2C_SDA);

    /*
     * GC2145 需要 XCLK 才能激活数字核心 (包括 I2C 接口)
     * 在 I2C 通信之前必须先开启 XCLK
     */
    ESP_LOGI(TAG, "Enabling XCLK 20MHz on IO%d before I2C...", PIN_CAM_XCLK);
    ledc_timer_config_t ledc_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = CAMERA_XCLK_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&ledc_timer);

    ledc_channel_config_t ledc_channel = {
        .gpio_num = PIN_CAM_XCLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 1,
        .hpoint = 0,
    };
    ledc_channel_config(&ledc_channel);
    ESP_LOGI(TAG, "  XCLK 20MHz output enabled [OK]");
    vTaskDelay(pdMS_TO_TICKS(10)); /* 等待摄像头时钟稳定 */

    bitbang_i2c_init();

    /* 检查总线空闲状态 */
    int scl_idle = scl_read();
    int sda_idle = sda_read();
    ESP_LOGI(TAG, "Bus idle: SCL=%d SDA=%d", scl_idle, sda_idle);

    if (!sda_idle) {
        ESP_LOGW(TAG, "SDA stuck LOW — attempting recovery...");
        i2c_try_unstuck();
        sda_idle = sda_read();
        ESP_LOGI(TAG, "After recovery: SDA=%d", sda_idle);
    }

    /* 先扫描总线上有哪些设备 */
    i2c_scan_bus();

    /* 尝试读 GC2145 CHIP ID: reg 0xF0 */
    ESP_LOGI(TAG, "Reading GC2145 CHIP_ID (expect 0x2145)...");

    /* 写寄存器地址 0xF0 */
    i2c_start();
    int ack_w = i2c_write_byte(GC2145_ADDR_WRITE);
    if (ack_w != 0) {
        ESP_LOGE(TAG, "[FAIL] GC2145 addr 0x3C write: NACK — sensor not responding at all");
        ESP_LOGE(TAG, "  Possible: DOVDD not powered, PWDN held, RESET held, or sensor absent");
        i2c_stop();
        /* 再次尝试恢复 */
        i2c_try_unstuck();
        bitbang_i2c_deinit();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "  Address 0x3C write: ACK [OK]");

    int ack_reg = i2c_write_byte(GC2145_REG_CHIP_ID_HIGH);
    if (ack_reg != 0) {
        ESP_LOGE(TAG, "[FAIL] Register 0xF0 write: NACK");
        i2c_stop();
        bitbang_i2c_deinit();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "  Register 0xF0 write: ACK [OK]");

    /* Repeated START + 读 */
    i2c_start();
    int ack_r = i2c_write_byte(GC2145_ADDR_READ);
    if (ack_r != 0) {
        ESP_LOGE(TAG, "[FAIL] GC2145 addr 0x3C read: NACK");
        i2c_stop();
        bitbang_i2c_deinit();
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "  Address 0x3C read: ACK [OK]");

    uint8_t chip_id_high = i2c_read_byte(true);  /* ACK after high byte */
    uint8_t chip_id_low  = i2c_read_byte(false); /* NACK after last byte */
    i2c_stop();

    uint16_t chip_id = ((uint16_t)chip_id_high << 8) | chip_id_low;
    ESP_LOGI(TAG, "  CHIP_ID = 0x%04X (expected 0x2145)", chip_id);

    if (chip_id_high == GC2145_EXPECTED_ID_HIGH && chip_id_low == GC2145_EXPECTED_ID_LOW) {
        ESP_LOGI(TAG, "[PASS] GC2145 CHIP ID verified via bit-bang I2C — hardware connection OK!");

        /*
         * GC2145 stream-on: page 0, reg 0xF2 = 0x0F (DVP output enable)
         * 提前启动传感器输出，确保 Phase 6 V4L2 能收到帧
         */
        ESP_LOGI(TAG, "  Starting GC2145 DVP stream (reg 0xF2 = 0x0F)...");
        i2c_start();
        i2c_write_byte(GC2145_ADDR_WRITE); /* 0x78 */
        i2c_write_byte(0xFE); /* page select */
        i2c_write_byte(0x00); /* page 0 */
        i2c_stop();

        i2c_start();
        i2c_write_byte(GC2145_ADDR_WRITE);
        i2c_write_byte(0xF2); /* stream control register */
        i2c_write_byte(0x0F); /* enable DVP output */
        i2c_stop();
        ESP_LOGI(TAG, "  DVP stream start sent [OK]");

        bitbang_i2c_deinit();
        return ESP_OK;
    }

    bitbang_i2c_deinit();

    if (chip_id_high == 0xFF && chip_id_low == 0xFF) {
        ESP_LOGE(TAG, "[FAIL] CHIP_ID = 0xFFFF — SDA always HIGH, sensor not pulling bus");
        ESP_LOGE(TAG, "  Check: sensor power (DOVDD/AVDD_28/DVDD_18), PWDN=0, RESET=1");
    } else if (chip_id_high == 0x00 && chip_id_low == 0x00) {
        ESP_LOGE(TAG, "[FAIL] CHIP_ID = 0x0000 — SDA always LOW, bus stuck");
    } else {
        ESP_LOGE(TAG, "[FAIL] Unexpected CHIP_ID=0x%04X — wrong sensor or comm error", chip_id);
    }

    /*
     * 验证 SCL/SDA 是否交叉
     *
     * 背景: HTML 文档 Pin 3=SCL Pin 5=SDA, 但 GC2145 规格书 Pin 3=SDA Pin 5=SCL
     * 如果 PCB 按 HTML 文档布线，SCL/SDA 会交叉。
     * 此处直接用 IN/OUT 切换测试交换后的引脚组合。
     */
    {
        ESP_LOGI(TAG, "");
        ESP_LOGI(TAG, ">>> Checking if SCL/SDA are swapped on PCB <<<");
        ESP_LOGI(TAG, ">>> Trying: SCL=IO5 SDA=IO4 <<<");

        gpio_num_t sw_scl = GPIO_NUM_5, sw_sda = GPIO_NUM_4;

        /* Init: both pins as INPUT (Hi-Z) */
        gpio_reset_pin(sw_scl);
        gpio_reset_pin(sw_sda);
        gpio_config_t cfg_sw = {
            .pin_bit_mask = (1ULL << sw_scl) | (1ULL << sw_sda),
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&cfg_sw);
        esp_rom_delay_us(5);

        int scl_i = gpio_get_level(sw_scl);
        int sda_i = gpio_get_level(sw_sda);
        ESP_LOGI(TAG, "  Bus idle (swapped): SCL(IO5)=%d SDA(IO4)=%d", scl_i, sda_i);

        /*
         * 内联 bit-bang I2C read: 使用 INPUT/OUTPUT 切换
         * 宏简化代码
         */
        #define SCL_L() do { gpio_set_direction(sw_scl, GPIO_MODE_OUTPUT); gpio_set_level(sw_scl, 0); } while(0)
        #define SCL_H() do { gpio_set_direction(sw_scl, GPIO_MODE_INPUT); } while(0)
        #define SDA_L() do { gpio_set_direction(sw_sda, GPIO_MODE_OUTPUT); gpio_set_level(sw_sda, 0); } while(0)
        #define SDA_H() do { gpio_set_direction(sw_sda, GPIO_MODE_INPUT); } while(0)
        #define SDA_R()  gpio_get_level(sw_sda)
        #define DELAY()  esp_rom_delay_us(5)

        /* 先扫描总线 */
        ESP_LOGI(TAG, "  Scanning I2C (swapped pins)...");
        int found_sw = 0;
        for (int a7 = 1; a7 < 127; a7++) {
            /* START */
            SDA_H(); SCL_H(); DELAY();
            SDA_L(); DELAY(); SCL_L(); DELAY();
            /* 写地址 */
            uint8_t addr_w = (uint8_t)(a7 << 1);
            int ack = 0;
            for (int b = 7; b >= 0; b--) {
                if (addr_w & (1 << b)) SDA_H(); else SDA_L();
                DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY();
            }
            SDA_H(); DELAY(); SCL_H(); DELAY();
            ack = SDA_R();
            SCL_L(); DELAY();
            /* STOP */
            SDA_L(); SCL_L(); DELAY();
            SCL_H(); DELAY(); SDA_H(); DELAY();
            if (ack == 0) { ESP_LOGI(TAG, "    Device at 0x%02X", a7); found_sw++; }
        }
        ESP_LOGI(TAG, "  Found: %d device(s)", found_sw);

        /* 读 GC2145 CHIP ID */
        /* START: 写 0x78 (7-bit 0x3C + W) */
        SDA_H(); SCL_H(); DELAY();
        SDA_L(); DELAY(); SCL_L(); DELAY();
        int ack_dev = 0;
        for (int b = 7; b >= 0; b--) { if (0x78 & (1 << b)) SDA_H(); else SDA_L(); DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY(); }
        SDA_H(); DELAY(); SCL_H(); DELAY(); ack_dev = SDA_R(); SCL_L(); DELAY();
        ESP_LOGI(TAG, "  GC2145 addr 0x3C write: %s", ack_dev ? "NACK [FAIL]" : "ACK [OK]");

        if (ack_dev == 0) {
            /* 写寄存器 0xF0 */
            for (int b = 7; b >= 0; b--) { if (0xF0 & (1 << b)) SDA_H(); else SDA_L(); DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY(); }
            SDA_H(); DELAY(); SCL_H(); DELAY(); int ack_reg = SDA_R(); SCL_L(); DELAY();
            ESP_LOGI(TAG, "  Reg 0xF0 write: %s", ack_reg ? "NACK" : "ACK [OK]");

            if (ack_reg == 0) {
                /* Repeated START: 读 0x79 (7-bit 0x3C + R) */
                SDA_H(); SCL_H(); DELAY();
                SDA_L(); DELAY(); SCL_L(); DELAY();
                for (int b = 7; b >= 0; b--) { if (0x79 & (1 << b)) SDA_H(); else SDA_L(); DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY(); }
                SDA_H(); DELAY(); SCL_H(); DELAY(); /* int ack_r = */ SDA_R(); SCL_L(); DELAY();

                /* 读高字节 + ACK */
                uint8_t h = 0;
                SDA_H();
                for (int b = 7; b >= 0; b--) { SCL_H(); DELAY(); if (SDA_R()) h |= (1 << b); SCL_L(); DELAY(); }
                SDA_L(); DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY(); SDA_H(); DELAY(); /* ACK */

                /* 读低字节 + NACK */
                uint8_t l = 0;
                SDA_H();
                for (int b = 7; b >= 0; b--) { SCL_H(); DELAY(); if (SDA_R()) l |= (1 << b); SCL_L(); DELAY(); }
                SDA_H(); DELAY(); SCL_H(); DELAY(); SCL_L(); DELAY(); SDA_H(); DELAY(); /* NACK */

                /* STOP */
                SDA_L(); SCL_L(); DELAY();
                SCL_H(); DELAY(); SDA_H(); DELAY();

                uint16_t cid = ((uint16_t)h << 8) | l;
                ESP_LOGI(TAG, "  Swapped CHIP_ID = 0x%04X (expected 0x2145)", cid);

                if (h == 0x21 && l == 0x45) {
                    ESP_LOGI(TAG, "");
                    ESP_LOGI(TAG, "╔══════════════════════════════════════════════════╗");
                    ESP_LOGI(TAG, "║  [PASS] GC2145 detected with SWAPPED SCL/SDA!  ║");
                    ESP_LOGI(TAG, "║  PCB has CROSSED I2C traces!                    ║");
                    ESP_LOGI(TAG, "║  FIX: Swap IO4↔IO5 in pin definitions           ║");
                    ESP_LOGI(TAG, "╚══════════════════════════════════════════════════╝");
                    gpio_reset_pin(sw_scl);
                    gpio_reset_pin(sw_sda);
                    return ESP_OK;
                }
            }
        }

        /* Cleanup */
        gpio_reset_pin(sw_scl);
        gpio_reset_pin(sw_sda);
    }
    #undef SCL_L; #undef SCL_H; #undef SDA_L; #undef SDA_H; #undef SDA_R; #undef DELAY

    return ESP_FAIL;
}

/* ==================== Phase 5: ESP-IDF I2C 驱动 ==================== */

static esp_err_t phase5_idf_i2c_chipid(void)
{
    ESP_LOGI(TAG, "===== Phase 5: ESP-IDF I2C Driver CHIP ID Read =====");

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = true },
    };
    i2c_master_bus_handle_t bus;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] I2C bus init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "  I2C bus created [OK]");

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = GC2145_ADDR_7BIT,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev;
    err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] I2C add device failed: %s", esp_err_to_name(err));
        i2c_del_master_bus(bus);
        return err;
    }
    ESP_LOGI(TAG, "  Device 0x3C added [OK]");

    /* 先探测设备 */
    err = i2c_master_probe(bus, GC2145_ADDR_7BIT, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] I2C probe 0x3C failed: %s — device not on bus", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }
    ESP_LOGI(TAG, "  Probe 0x3C: ACK [OK]");

    /* 读 CHIP ID */
    uint8_t reg = GC2145_REG_CHIP_ID_HIGH;
    uint8_t chip_id_high = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &chip_id_high, 1, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] Read reg 0xF0 failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }

    reg = GC2145_REG_CHIP_ID_LOW;
    uint8_t chip_id_low = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &chip_id_low, 1, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] Read reg 0xF1 failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }

    i2c_master_bus_rm_device(dev);
    i2c_del_master_bus(bus);

    uint16_t chip_id = ((uint16_t)chip_id_high << 8) | chip_id_low;
    ESP_LOGI(TAG, "  CHIP_ID = 0x%04X (expected 0x2145)", chip_id);

    if (chip_id_high == GC2145_EXPECTED_ID_HIGH && chip_id_low == GC2145_EXPECTED_ID_LOW) {
        ESP_LOGI(TAG, "[PASS] GC2145 CHIP ID verified via ESP-IDF I2C driver!");
        return ESP_OK;
    }
    return ESP_FAIL;
}

/* ==================== Phase 6: 完整摄像头 + 帧抓取 ==================== */

#define CAPTURE_SELECT_TIMEOUT_MS 2000

static void log_fourcc(const char *prefix, uint32_t pixelformat)
{
    char fourcc[5] = {
        (char)(pixelformat & 0xff),
        (char)((pixelformat >> 8) & 0xff),
        (char)((pixelformat >> 16) & 0xff),
        (char)((pixelformat >> 24) & 0xff),
        '\0',
    };
    ESP_LOGI(TAG, "%s fourcc=%s (0x%08" PRIx32 ")", prefix, fourcc, pixelformat);
}

static esp_err_t phase6_full_camera(void)
{
    ESP_LOGI(TAG, "===== Phase 6: Full Camera Init + Frame Capture =====");
    int frames = 0;

    /* ---- 6a. 摄像头初始化 ---- */
    esp_cam_ctlr_dvp_pin_config_t dvp_pin_config = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io = {
            PIN_CAM_D0, PIN_CAM_D1, PIN_CAM_D2, PIN_CAM_D3,
            PIN_CAM_D4, PIN_CAM_D5, PIN_CAM_D6, PIN_CAM_D7,
        },
        .vsync_io = PIN_CAM_VSYNC,
        .de_io    = PIN_CAM_HREF,
        .pclk_io  = PIN_CAM_PCLK,
        .xclk_io  = PIN_CAM_XCLK,
    };

    ESP_LOGI(TAG, "DVP pin mapping (ESP32 -> Camera module):");
    ESP_LOGI(TAG, "  XCLK=IO%d  PCLK=IO%d  VSYNC=IO%d  HREF=IO%d",
             PIN_CAM_XCLK, PIN_CAM_PCLK, PIN_CAM_VSYNC, PIN_CAM_HREF);
    ESP_LOGI(TAG, "  D0=IO%d D1=IO%d D2=IO%d D3=IO%d D4=IO%d D5=IO%d D6=IO%d D7=IO%d",
             PIN_CAM_D0, PIN_CAM_D1, PIN_CAM_D2, PIN_CAM_D3,
             PIN_CAM_D4, PIN_CAM_D5, PIN_CAM_D6, PIN_CAM_D7);

    esp_video_init_sccb_config_t sccb_config = {
        .init_sccb = true,
        .i2c_config = {
            .port = I2C_NUM_0,
            .scl_pin = PIN_I2C_SCL,
            .sda_pin = PIN_I2C_SDA,
        },
        .freq = 100000,
    };

    esp_video_init_dvp_config_t dvp_config = {
        .sccb_config = sccb_config,
        .reset_pin = CAMERA_PIN_RESET,
        .pwdn_pin = CAMERA_PIN_PWDN,
        .dvp_pin = dvp_pin_config,
        .xclk_freq = CAMERA_XCLK_FREQ_HZ,
    };

    esp_video_init_config_t video_config = {
        .dvp = &dvp_config,
    };

    ESP_LOGI(TAG, "Initializing GC2145 DVP camera...");
    esp_err_t err = esp_video_init(&video_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FAIL] esp_video_init: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "[PASS] Camera initialized (CAM peripheral provides XCLK)");
    vTaskDelay(pdMS_TO_TICKS(50)); /* 等待 CAM 外设时钟稳定 */

    /* ---- 6b. V4L2 捕获 ---- */
    int video_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (video_fd < 0) {
        ESP_LOGE(TAG, "[FAIL] open %s: errno=%d(%s)", ESP_VIDEO_DVP_DEVICE_NAME, errno, strerror(errno));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "  Video device opened [OK]");

    struct v4l2_capability cap = {};
    if (ioctl(video_fd, VIDIOC_QUERYCAP, &cap) == 0) {
        ESP_LOGI(TAG, "  Driver: %s, Card: %s", cap.driver, cap.card);
    }

    /* 显式设置格式 (确保驱动与传感器输出一致) */
    struct v4l2_format format = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .fmt = {
            .pix = {
                .width = 640,
                .height = 480,
                .pixelformat = V4L2_PIX_FMT_RGB565,
                .field = V4L2_FIELD_NONE,
            },
        },
    };
    ESP_LOGI(TAG, "  Setting format: 640x480 RGB565...");
    if (ioctl(video_fd, VIDIOC_S_FMT, &format) != 0) {
        ESP_LOGW(TAG, "  VIDIOC_S_FMT failed, trying G_FMT...");
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(video_fd, VIDIOC_G_FMT, &format);
    }
    ESP_LOGI(TAG, "  Frame: %lux%lu", format.fmt.pix.width, format.fmt.pix.height);
    log_fourcc("  Format", format.fmt.pix.pixelformat);

    /* 修复 sizeimage=0 的驱动 bug */
    if (format.fmt.pix.sizeimage == 0) {
        uint32_t bpp = 2; /* RGB565 */
        if (format.fmt.pix.pixelformat == V4L2_PIX_FMT_RGB565) bpp = 2;
        else if (format.fmt.pix.pixelformat == V4L2_PIX_FMT_RGB24) bpp = 3;
        format.fmt.pix.sizeimage = format.fmt.pix.width * format.fmt.pix.height * bpp;
        ESP_LOGW(TAG, "  sizeimage was 0, patched to %u bytes (%" PRIu32 " bpp)", format.fmt.pix.sizeimage, bpp);
        /* 回写修正后的格式 */
        ioctl(video_fd, VIDIOC_S_FMT, &format);
    }
    ESP_LOGI(TAG, "  Buffer size needed: %u bytes", format.fmt.pix.sizeimage);

    /* 使用多个缓冲区提高可靠性 */
    struct v4l2_requestbuffers req = {
        .count = 3,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(video_fd, VIDIOC_REQBUFS, &req) != 0 || req.count < 1) {
        ESP_LOGE(TAG, "[FAIL] VIDIOC_REQBUFS failed, count=%lu", req.count);
        close(video_fd);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "  Requested %lu buffers [OK]", req.count);

    void *mmap_starts[3] = {NULL};
    struct v4l2_buffer buffers[3];
    for (int i = 0; i < 3; i++) {
        memset(&buffers[i], 0, sizeof(buffers[i]));
        buffers[i].type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffers[i].memory = V4L2_MEMORY_MMAP;
        buffers[i].index = i;
        if (ioctl(video_fd, VIDIOC_QUERYBUF, &buffers[i]) != 0) {
            ESP_LOGE(TAG, "[FAIL] QUERYBUF %d", i);
            goto cleanup;
        }
        mmap_starts[i] = mmap(NULL, buffers[i].length, PROT_READ | PROT_WRITE, MAP_SHARED, video_fd, buffers[i].m.offset);
        if (mmap_starts[i] == MAP_FAILED) {
            ESP_LOGE(TAG, "[FAIL] mmap %d", i);
            goto cleanup;
        }
        if (ioctl(video_fd, VIDIOC_QBUF, &buffers[i]) != 0) {
            ESP_LOGE(TAG, "[FAIL] QBUF %d", i);
            goto cleanup;
        }
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "[FAIL] VIDIOC_STREAMON");
        goto cleanup;
    }
    ESP_LOGI(TAG, "  Waiting for frames (blocking DQBUF)...");

    /* 抓取帧 — 阻塞式 DQBUF（与主项目 esp32_camera.cc 一致） */
    int64_t start_ms = uptime_ms();
    while (frames < 10) {
        struct v4l2_buffer frame = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
        };
        if (ioctl(video_fd, VIDIOC_DQBUF, &frame) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed: errno=%d(%s)", errno, strerror(errno));
            break;
        }

        frames++;
        ESP_LOGI(TAG, "  Frame %d: %u bytes, seq=%u, flags=0x%x",
                 frames, frame.bytesused, frame.sequence, frame.flags);

        if (ioctl(video_fd, VIDIOC_QBUF, &frame) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed: errno=%d", errno);
            break;
        }
    }

    if (frames > 0) {
        int64_t elapsed = uptime_ms() - start_ms;
        ESP_LOGI(TAG, "[PASS] Captured %d frames in %" PRId64 " ms (%.1f fps)", frames, elapsed,
                 (float)frames / (float)elapsed * 1000.0f);
    } else {
        ESP_LOGE(TAG, "[FAIL] No frames — VIDIOC_DQBUF returned error immediately");
    }

    ioctl(video_fd, VIDIOC_STREAMOFF, &type);

cleanup:
    for (int i = 0; i < 3; i++) {
        if (mmap_starts[i] && mmap_starts[i] != MAP_FAILED) {
            munmap(mmap_starts[i], buffers[i].length);
        }
    }
    close(video_fd);
    return (frames > 0) ? ESP_OK : ESP_FAIL;
}

/* ==================== 主入口 ==================== */

void app_main(void)
{
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "╔══════════════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║     Camera PCB Diagnostic Test v1.0              ║");
    ESP_LOGI(TAG, "║     ESP32-S3 + GC2145 Communication Test         ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════════════╝");
    ESP_LOGI(TAG, "");

    /* Phase 1 */
    esp_err_t err = phase1_power_hold();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Phase 1 FAILED — cannot continue without power hold");
        return;
    }

    /* Phase 2 */
    err = phase2_gpio_test();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Phase 2 had failures — PCB may have GPIO damage");
    }

    /* Phase 3 */
    err = phase3_i2c_static_check();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Phase 3: I2C bus not idle HIGH — check pull-ups and DOVDD");
    }

    /* Phase 4 — 核心诊断 */
    err = phase4_bitbang_chipid();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "╔══════════════════════════════════════════════════╗");
        ESP_LOGE(TAG, "║  DIAGNOSIS: I2C communication FAILED            ║");
        ESP_LOGE(TAG, "║  Bit-bang I2C cannot reach GC2145 sensor.       ║");
        ESP_LOGE(TAG, "║                                                 ║");
        ESP_LOGE(TAG, "║  Next steps with multimeter:                    ║");
        ESP_LOGE(TAG, "║  1. Measure DOVDD (Pin 11): should be 3.3V      ║");
        ESP_LOGE(TAG, "║  2. Measure AVDD_28 (Pin 4): should be ~2.8V    ║");
        ESP_LOGE(TAG, "║  3. Measure DVDD_18 (Pin 10): should be ~1.8V   ║");
        ESP_LOGE(TAG, "║  4. Measure PWDN (Pin 8): should be 0V          ║");
        ESP_LOGE(TAG, "║  5. Measure RESET (Pin 6): should be HIGH        ║");
        ESP_LOGE(TAG, "╚══════════════════════════════════════════════════╝");
        goto end;
    }

    /* Phase 5 */
    err = phase5_idf_i2c_chipid();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Phase 5: ESP-IDF I2C failed even though bit-bang worked — driver configuration issue");
    }

    /* Phase 6 */
    err = phase6_full_camera();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Phase 6: Camera frame capture failed");
    }

end:
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "══════════════════════════════════════════════════");
    ESP_LOGI(TAG, "  Test complete. Entering heartbeat loop.");
    ESP_LOGI(TAG, "══════════════════════════════════════════════════");
    while (true) {
        ESP_LOGI(TAG, ".");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
