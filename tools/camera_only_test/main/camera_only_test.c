#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

#ifndef POWER_HOLD_GPIO
#define POWER_HOLD_GPIO 10
#endif

#ifndef CAMERA_XCLK_FREQ_HZ
#define CAMERA_XCLK_FREQ_HZ 20000000
#endif

#define CAMERA_PIN_PWDN  GPIO_NUM_NC
#define CAMERA_PIN_RESET GPIO_NUM_NC
#define CAMERA_PIN_XCLK  GPIO_NUM_2
#define CAMERA_PIN_PCLK  GPIO_NUM_1
#define CAMERA_PIN_VSYNC GPIO_NUM_43
#define CAMERA_PIN_HREF  GPIO_NUM_44
#define CAMERA_PIN_SIOD  GPIO_NUM_5
#define CAMERA_PIN_SIOC  GPIO_NUM_4
#define CAMERA_PIN_D0    GPIO_NUM_13
#define CAMERA_PIN_D1    GPIO_NUM_8
#define CAMERA_PIN_D2    GPIO_NUM_18
#define CAMERA_PIN_D3    GPIO_NUM_9
#define CAMERA_PIN_D4    GPIO_NUM_21
#define CAMERA_PIN_D5    GPIO_NUM_38
#define CAMERA_PIN_D6    GPIO_NUM_39
#define CAMERA_PIN_D7    GPIO_NUM_40

#define CAPTURE_SELECT_TIMEOUT_MS 2000

static const char *TAG = "camera_only_test";

static int64_t uptime_ms(void)
{
    return esp_timer_get_time() / 1000;
}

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

static esp_err_t probe_gc2145_i2c(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = CAMERA_PIN_SIOD,
        .scl_io_num = CAMERA_PIN_SIOC,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = true },
    };
    i2c_master_bus_handle_t bus;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed for camera probe");
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x3C,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev;
    err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C add device failed for GC2145 probe");
        i2c_del_master_bus(bus);
        return err;
    }

    uint8_t reg = 0xF0;
    uint8_t chip_id_high = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &chip_id_high, 1, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C read GC2145 reg 0xF0 failed — sensor not responding at addr 0x3C");
        ESP_LOGE(TAG, "Hardware check: verify SDA(GPIO%d) SCL(GPIO%d) wiring and camera power", CAMERA_PIN_SIOD, CAMERA_PIN_SIOC);
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }

    reg = 0xF1;
    uint8_t chip_id_low = 0;
    err = i2c_master_transmit_receive(dev, &reg, 1, &chip_id_low, 1, 10);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C read GC2145 reg 0xF1 failed");
        i2c_master_bus_rm_device(dev);
        i2c_del_master_bus(bus);
        return err;
    }

    i2c_master_bus_rm_device(dev);
    i2c_del_master_bus(bus);

    ESP_LOGI(TAG, "GC2145 Chip ID: 0x%02X%02X (expected 0x2145)", chip_id_high, chip_id_low);
    if (chip_id_high == 0x21 && chip_id_low == 0x45) {
        ESP_LOGI(TAG, "GC2145 sensor detected — hardware connection OK");
        return ESP_OK;
    } else {
        ESP_LOGW(TAG, "GC2145 chip ID mismatch — unexpected sensor or comm error");
        return ESP_FAIL;
    }
}

/*
 * GC2145 needs XCLK to activate its digital core.
 * The DVP driver's esp_cam_ctlr_dvp_init uses gpio_func_sel(PIN_FUNC_GPIO)
 * which does NOT route the CAM clock to the pin — resulting in a steady
 * GPIO output instead of a 20 MHz clock.  Use LEDC instead.
 */
static void enable_xclk_ledc(void)
{
    ESP_LOGI(TAG, "Enabling XCLK %" PRIu32 " Hz on GPIO%d via LEDC...",
             CAMERA_XCLK_FREQ_HZ, CAMERA_PIN_XCLK);

    ledc_timer_config_t ledc_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = CAMERA_XCLK_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    ledc_channel_config_t ledc_channel = {
        .gpio_num = CAMERA_PIN_XCLK,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 1,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));
    ESP_LOGI(TAG, "XCLK 20MHz output via LEDC [OK]");
}

static esp_err_t init_camera_video(void)
{
    esp_cam_ctlr_dvp_pin_config_t dvp_pin_config = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io = {
            CAMERA_PIN_D0,
            CAMERA_PIN_D1,
            CAMERA_PIN_D2,
            CAMERA_PIN_D3,
            CAMERA_PIN_D4,
            CAMERA_PIN_D5,
            CAMERA_PIN_D6,
            CAMERA_PIN_D7,
        },
        .vsync_io = CAMERA_PIN_VSYNC,
        .de_io = CAMERA_PIN_HREF,
        .pclk_io = CAMERA_PIN_PCLK,
        .xclk_io = CAMERA_PIN_XCLK,
    };

    esp_video_init_sccb_config_t sccb_config = {
        .init_sccb = true,
        .i2c_config = {
            .port = I2C_NUM_0,
            .scl_pin = CAMERA_PIN_SIOC,
            .sda_pin = CAMERA_PIN_SIOD,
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

    ESP_LOGI(TAG, "Initializing GC2145 DVP camera only");
    ESP_LOGI(TAG, "SCCB I2C: SDA=%d SCL=%d, XCLK=%d Hz", CAMERA_PIN_SIOD, CAMERA_PIN_SIOC, CAMERA_XCLK_FREQ_HZ);
    ESP_RETURN_ON_ERROR(esp_video_init(&video_config), TAG, "esp_video_init failed");
    return ESP_OK;
}

static esp_err_t query_camera_format(int video_fd)
{
    struct v4l2_capability cap = {};
    if (ioctl(video_fd, VIDIOC_QUERYCAP, &cap) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QUERYCAP failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Video device: driver=%s card=%s bus=%s", cap.driver, cap.card, cap.bus_info);

    struct v4l2_fmtdesc fmtdesc = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .index = 0,
    };
    while (ioctl(video_fd, VIDIOC_ENUM_FMT, &fmtdesc) == 0) {
        log_fourcc("Available format", fmtdesc.pixelformat);
        fmtdesc.index++;
    }

    struct v4l2_format format = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
    };
    if (ioctl(video_fd, VIDIOC_G_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_G_FMT failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Current frame size: %lux%lu", format.fmt.pix.width, format.fmt.pix.height);
    log_fourcc("Current format", format.fmt.pix.pixelformat);

    // Workaround: esp_video G_FMT memcpy overwrites format.type with 0 (driver bug).
    // Restore it before S_FMT so esp_video_get_stream finds the correct stream.
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd, VIDIOC_S_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    return ESP_OK;
}

/* ── RGB565 pixel helpers ─────────────────────────────────────────── */
static inline uint8_t rgb565_r(uint16_t p)  { return (p >> 11) & 0x1f; }   // 0..31
static inline uint8_t rgb565_g(uint16_t p)  { return (p >> 5)  & 0x3f; }   // 0..63
static inline uint8_t rgb565_b(uint16_t p)  { return  p        & 0x1f; }   // 0..31
static inline uint8_t r5_to_r8(uint8_t r)   { return (r << 3) | (r >> 2); }
static inline uint8_t g6_to_g8(uint8_t g)   { return (g << 2) | (g >> 4); }
static inline uint8_t b5_to_b8(uint8_t b)   { return (b << 3) | (b >> 2); }

static void log_rgb565_pixel(const char *label, uint16_t p)
{
    uint8_t r5 = rgb565_r(p), g6 = rgb565_g(p), b5 = rgb565_b(p);
    ESP_LOGI(TAG, "%s raw=0x%04X → R=%u G=%u B=%u  (8-bit: R=%u G=%u B=%u)",
             label, p, r5, g6, b5, r5_to_r8(r5), g6_to_g8(g6), b5_to_b8(b5));
}

/* ── hex dump helper ──────────────────────────────────────────────── */
static void hex_dump_bytes(const uint8_t *data, size_t len, const char *title)
{
    ESP_LOGI(TAG, "──── %s (%zu bytes) ────", title, len);
    char line[80];
    for (size_t offset = 0; offset < len; offset += 16) {
        size_t pos = 0;
        pos += snprintf(line + pos, sizeof(line) - pos, "%04zx: ", offset);
        for (int i = 0; i < 16 && (offset + i) < len; i++) {
            pos += snprintf(line + pos, sizeof(line) - pos, "%02x ", data[offset + i]);
        }
        ESP_LOGI(TAG, "%s", line);
    }
}

/* ── frame analysis ────────────────────────────────────────────────── */
static void analyze_rgb565_frame(const uint8_t *data, size_t len,
                                  uint32_t width, uint32_t height)
{
    ESP_LOGI(TAG, "══════ Frame analysis ══════");
    ESP_LOGI(TAG, "Resolution: %" PRIu32 "x%" PRIu32 ", byte count: %zu  (expect %" PRIu32 ")",
             width, height, len, width * height * 2);

    if (len < width * height * 2) {
        ESP_LOGW(TAG, "Frame shorter than expected — possible DVP signal issue");
    }

    const uint16_t *pixels = (const uint16_t *)data;
    size_t pixel_count = len / 2;

    /* ── basic statistics ─────────────────────────── */
    uint16_t min_val = 0xFFFF, max_val = 0;
    uint64_t sum = 0;
    size_t zero_count = 0;
    size_t max_count = 0;
    uint32_t hist_r[32] = {0}, hist_g[64] = {0}, hist_b[32] = {0};

    for (size_t i = 0; i < pixel_count; i++) {
        uint16_t p = pixels[i];
        if (p < min_val) min_val = p;
        if (p > max_val) max_val = p;
        sum += p;
        if (p == 0x0000) zero_count++;
        if (p == 0xFFFF) max_count++;
        hist_r[rgb565_r(p)]++;
        hist_g[rgb565_g(p)]++;
        hist_b[rgb565_b(p)]++;
    }

    uint16_t mean = (uint16_t)(sum / pixel_count);

    ESP_LOGI(TAG, "Pixel count: %zu", pixel_count);
    ESP_LOGI(TAG, "Raw16 stats: min=0x%04X  max=0x%04X  mean=0x%04X", min_val, max_val, mean);
    ESP_LOGI(TAG, "Zero pixels (0x0000): %zu (%.1f%%)", zero_count, 100.0 * zero_count / pixel_count);
    ESP_LOGI(TAG, "Max  pixels (0xFFFF): %zu (%.1f%%)", max_count, 100.0 * max_count / pixel_count);

    /* ── data-validity heuristics ──────────────────── */
    size_t unique_vals = 0;
    for (int i = 0; i < 32; i++)  { if (hist_r[i]) unique_vals++; }
    for (int i = 0; i < 64; i++)  { if (hist_g[i]) unique_vals++; }
    for (int i = 0; i < 32; i++)  { if (hist_b[i]) unique_vals++; }
    ESP_LOGI(TAG, "Color diversity: %zu distinct R/G/B levels (out of 128 possible)",
             unique_vals);

    if (zero_count == pixel_count) {
        ESP_LOGE(TAG, "► ALL PIXELS ARE ZERO — D0-D7 all stuck LOW, or camera lens capped, or VSYNC/HREF missing");
        return;
    }
    if (max_count == pixel_count) {
        ESP_LOGE(TAG, "► ALL PIXELS ARE 0xFFFF — D0-D7 all stuck HIGH");
        return;
    }
    if (unique_vals <= 3) {
        ESP_LOGW(TAG, "► Very few color levels → data looks stuck or not real image data");
    } else {
        ESP_LOGI(TAG, "✓ Color diversity looks reasonable for a real image");
    }

    /* ── sample pixels from a grid ─────────────────── */
    ESP_LOGI(TAG, "──── Pixel grid sample (every %" PRIu32 " cols × every %" PRIu32 " rows) ────",
             width / 8, height / 8);
    uint32_t sx = width / 8;
    uint32_t sy = height / 8;
    if (sx < 1) sx = 1;
    if (sy < 1) sy = 1;

    char grid_line[256];
    for (uint32_t row = 0; row < height; row += sy) {
        size_t pos = 0;
        for (uint32_t col = 0; col < width; col += sx) {
            uint16_t p = pixels[row * width + col];
            pos += snprintf(grid_line + pos, sizeof(grid_line) - pos,
                            "%04X ", p);
            if (pos > 240) break;
        }
        ESP_LOGI(TAG, "row %3" PRIu32 ": %s", row, grid_line);
        if (row / sy >= 7) break;  // at most 8 rows
    }

    /* ── center region sample ───────────────────────── */
    uint32_t cx = width / 2, cy = height / 2;
    ESP_LOGI(TAG, "──── Center 3×3 pixels around (%" PRIu32 ",%" PRIu32 ") ────", cx, cy);
    for (int dy = -1; dy <= 1; dy++) {
        const uint32_t y = cy + dy;
        if (y >= height) continue;
        const uint16_t *row_p = pixels + y * width;
        ESP_LOGI(TAG, "  [%3" PRIu32 "] %04X  %04X  %04X",
                 y,
                 row_p[cx - 1], row_p[cx], row_p[cx + 1]);
        log_rgb565_pixel("  center", row_p[cx]);
    }

    /* ── per-component stats ────────────────────────── */
    uint32_t sum_r = 0, sum_g = 0, sum_b = 0;
    for (size_t i = 0; i < pixel_count; i++) {
        sum_r += rgb565_r(pixels[i]);
        sum_g += rgb565_g(pixels[i]);
        sum_b += rgb565_b(pixels[i]);
    }
    uint8_t avg_r5 = (uint8_t)(sum_r / pixel_count);
    uint8_t avg_g6 = (uint8_t)(sum_g / pixel_count);
    uint8_t avg_b5 = (uint8_t)(sum_b / pixel_count);
    ESP_LOGI(TAG, "Average color (5/6/5-bit): R=%u G=%u B=%u", avg_r5, avg_g6, avg_b5);
    ESP_LOGI(TAG, "Average color (8-bit):    R=%u G=%u B=%u",
             r5_to_r8(avg_r5), g6_to_g8(avg_g6), b5_to_b8(avg_b5));

    /* ── first 64 pixels hex dump ────────────────────── */
    hex_dump_bytes(data, len < 128 ? len : 128, "First 128 bytes (64 pixels)");
}

/* ── PCLK/VSYNC monitor globals ─────────────────────────────────── */
static volatile int pclk_toggles = 0;
static volatile int vsync_toggles = 0;
static volatile bool monitor_running = true;

static void pclk_monitor_task(void *arg)
{
    int last_pclk = gpio_get_level(CAMERA_PIN_PCLK);
    int last_vsync = gpio_get_level(CAMERA_PIN_VSYNC);
    int last_report_pclk = 0, last_report_vsync = 0;
    int seconds = 0;
    while (monitor_running) {
        int p = gpio_get_level(CAMERA_PIN_PCLK);
        if (p != last_pclk) { pclk_toggles++; last_pclk = p; }
        int v = gpio_get_level(CAMERA_PIN_VSYNC);
        if (v != last_vsync) { vsync_toggles++; last_vsync = v; }

        /* Print live status every ~1 second */
        int now_sec = xTaskGetTickCount() / configTICK_RATE_HZ;
        if (now_sec != seconds) {
            seconds = now_sec;
            int new_pclk = pclk_toggles - last_report_pclk;
            int new_vsync = vsync_toggles - last_report_vsync;
            ESP_LOGI(TAG, "[MONITOR] sec=%d  PCLK toggles=%d (+%d/sec)  VSYNC toggles=%d (+%d/sec)",
                     seconds, pclk_toggles, new_pclk, vsync_toggles, new_vsync);
            last_report_pclk = pclk_toggles;
            last_report_vsync = vsync_toggles;
        }
        vTaskDelay(1);
    }
    vTaskDelete(NULL);
}

/* ── capture ONE frame and analyze ────────────────────────────────── */
static esp_err_t capture_and_analyze(int video_fd,
                                      uint32_t width, uint32_t height)
{
    /*
     * NOTE: esp_video VFS does NOT implement poll/select, so we use
     * blocking VIDIOC_DQBUF directly (same approach as esp32_camera.cc).
     */

    /* Request 2 buffers to keep DVP DMA happy */
    struct v4l2_requestbuffers req = {
        .count = 2,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(video_fd, VIDIOC_REQBUFS, &req) != 0 || req.count < 2) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed errno=%d(%s), count=%lu",
                 errno, strerror(errno), req.count);
        return ESP_FAIL;
    }

    /* Map both buffers */
    void *mapped[2] = {NULL, NULL};
    size_t buf_len[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        struct v4l2_buffer buf = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
            .index = i,
        };
        if (ioctl(video_fd, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF[%d] failed errno=%d(%s)", i, errno, strerror(errno));
            goto cleanup;
        }
        mapped[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED,
                         video_fd, buf.m.offset);
        if (mapped[i] == MAP_FAILED || mapped[i] == NULL) {
            ESP_LOGE(TAG, "mmap[%d] failed errno=%d(%s)", i, errno, strerror(errno));
            mapped[i] = NULL;
            goto cleanup;
        }
        buf_len[i] = buf.length;
        ESP_LOGI(TAG, "Buffer %d: len=%zu mapped at %p", i, buf.length, mapped[i]);

        if (ioctl(video_fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF[%d] failed errno=%d(%s)", i, errno, strerror(errno));
            goto cleanup;
        }
    }

    /* Start stream */
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed errno=%d(%s)", errno, strerror(errno));
        goto cleanup;
    }
    ESP_LOGI(TAG, "Stream started — blocking on DQBUF for first frame...");

    /*
     * Block until a frame arrives.
     * If the sensor/DVP is not producing frames, this will hang forever.
     * The heartbeat log below tells you we're still alive.
     */
    struct v4l2_buffer frame = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(video_fd, VIDIOC_DQBUF, &frame) != 0) {
        ESP_LOGE(TAG, "VIDIOC_DQBUF failed errno=%d(%s)", errno, strerror(errno));
        ioctl(video_fd, VIDIOC_STREAMOFF, &type);
        goto cleanup;
    }

    ESP_LOGI(TAG, "✓ Frame captured: index=%u bytesused=%u seq=%u",
             frame.index, frame.bytesused, frame.sequence);

    /* Analyze the frame data */
    if (frame.bytesused > 0 && frame.index < 2 && mapped[frame.index] != NULL) {
        analyze_rgb565_frame((const uint8_t *)mapped[frame.index],
                              frame.bytesused, width, height);
    } else {
        ESP_LOGE(TAG, "Invalid frame: index=%u bytesused=%u",
                 frame.index, frame.bytesused);
    }

    /* Stop and report */
    ioctl(video_fd, VIDIOC_STREAMOFF, &type);

    monitor_running = false;
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_LOGI(TAG, "PCLK toggles: %d  VSYNC toggles: %d", pclk_toggles, vsync_toggles);
    if (pclk_toggles > 100) {
        ESP_LOGI(TAG, "Sensor IS producing PCLK — DVP data path issue");
    } else {
        ESP_LOGW(TAG, "Sensor NOT producing PCLK — sensor clock/register issue");
    }

cleanup:
    for (int i = 0; i < 2; i++) {
        if (mapped[i] != NULL) {
            munmap(mapped[i], buf_len[i]);
        }
    }
    return ESP_OK;
}

void app_main(void)
{
    /* Enable DEBUG logs for all camera/dvp/sensor drivers */
    esp_log_level_set("camera_only_test", ESP_LOG_DEBUG);
    esp_log_level_set("dvp_video", ESP_LOG_DEBUG);
    esp_log_level_set("esp_video_init", ESP_LOG_DEBUG);
    esp_log_level_set("esp_video", ESP_LOG_DEBUG);
    esp_log_level_set("gc2145", ESP_LOG_DEBUG);
    esp_log_level_set("esp_cam_ctlr_dvp", ESP_LOG_DEBUG);
    esp_log_level_set("cam_sensor", ESP_LOG_DEBUG);

    ESP_ERROR_CHECK(configure_power_hold());
    ESP_LOGI(TAG, "Camera-only test booted. LCD/audio/network/buttons are not initialized.");

    ESP_LOGI(TAG, "Initializing GC2145 camera via esp_video (auto-detect enabled)...");
    esp_err_t err = init_camera_video();

    /*
     * esp_video_init overwrites XCLK pin as GPIO_OUTPUT (steady LOW).
     * Re-apply LEDC XCLK so the sensor actually gets its master clock.
     */
    enable_xclk_ledc();
    vTaskDelay(pdMS_TO_TICKS(10));  /* let the sensor clock stabilize */

    /*
     * Quick PCLK toggle check (before stream): read GPIO1 many times.
     * At this point the sensor is configured but streaming not yet enabled,
     * so PCLK should be steady.
     */
    {
        int last = gpio_get_level(CAMERA_PIN_PCLK);
        int transitions = 0;
        for (int i = 0; i < 10000; i++) {
            int cur = gpio_get_level(CAMERA_PIN_PCLK);
            if (cur != last) { transitions++; last = cur; }
        }
        ESP_LOGI(TAG, "PCLK (pre-stream, 10000 reads): %d transitions, idle=%d",
                 transitions, last);
    }

    /*
     * Background PCLK/VSYNC monitor task — will tell us if the sensor
     * starts producing sync signals once streaming is enabled.
     */
    TaskHandle_t monitor_task = NULL;
    xTaskCreate(pclk_monitor_task, "pclk_mon", 2048,
                NULL, tskIDLE_PRIORITY + 2, &monitor_task);
    vTaskDelay(pdMS_TO_TICKS(100));  /* let the monitor settle */
    uint32_t cam_width = 0, cam_height = 0;
    if (err == ESP_OK) {
        int video_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
        if (video_fd < 0) {
            ESP_LOGE(TAG, "open %s failed errno=%d(%s)", ESP_VIDEO_DVP_DEVICE_NAME, errno, strerror(errno));
            err = ESP_FAIL;
        } else {
            err = query_camera_format(video_fd);
            if (err == ESP_OK) {
                /* Read back the negotiated format to get actual width/height */
                struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
                if (ioctl(video_fd, VIDIOC_G_FMT, &fmt) == 0) {
                    cam_width = fmt.fmt.pix.width;
                    cam_height = fmt.fmt.pix.height;
                    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;  // workaround driver bug
                }
                ESP_LOGI(TAG, "Capturing ONE frame at %" PRIu32 "x%" PRIu32 " for analysis...",
                         cam_width, cam_height);
                capture_and_analyze(video_fd, cam_width, cam_height);
            }
            close(video_fd);
        }
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "Check: SDA=GPIO%d SCL=GPIO%d, camera power, DVP pins", CAMERA_PIN_SIOD, CAMERA_PIN_SIOC);
    }

    ESP_LOGI(TAG, "Camera test ended. Entering heartbeat loop.");
    while (true) {
        ESP_LOGI(TAG, "Camera heartbeat; power hold still HIGH");
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
