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

    if (ioctl(video_fd, VIDIOC_S_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    return ESP_OK;
}

static esp_err_t stream_camera_frames(int video_fd)
{
    struct v4l2_requestbuffers req = {
        .count = 1,
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
    };
    if (ioctl(video_fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed errno=%d(%s), count=%lu", errno, strerror(errno), req.count);
        return ESP_FAIL;
    }

    struct v4l2_buffer buffer = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .memory = V4L2_MEMORY_MMAP,
        .index = 0,
    };
    if (ioctl(video_fd, VIDIOC_QUERYBUF, &buffer) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    void *mmap_start = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, video_fd, buffer.m.offset);
    if (mmap_start == MAP_FAILED || mmap_start == NULL) {
        ESP_LOGE(TAG, "mmap failed errno=%d(%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    if (ioctl(video_fd, VIDIOC_QBUF, &buffer) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QBUF failed errno=%d(%s)", errno, strerror(errno));
        munmap(mmap_start, buffer.length);
        return ESP_FAIL;
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed errno=%d(%s)", errno, strerror(errno));
        munmap(mmap_start, buffer.length);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Camera stream started");

    uint32_t frames = 0;
    int64_t start_ms = uptime_ms();
    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(video_fd, &read_fds);

        struct timeval timeout = {
            .tv_sec = CAPTURE_SELECT_TIMEOUT_MS / 1000,
            .tv_usec = (CAPTURE_SELECT_TIMEOUT_MS % 1000) * 1000,
        };

        int ready = select(video_fd + 1, &read_fds, NULL, NULL, &timeout);
        if (ready < 0) {
            ESP_LOGE(TAG, "select failed errno=%d(%s)", errno, strerror(errno));
            break;
        }
        if (ready == 0) {
            ESP_LOGW(TAG, "No camera frame within %d ms", CAPTURE_SELECT_TIMEOUT_MS);
            continue;
        }

        struct v4l2_buffer frame = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
            .memory = V4L2_MEMORY_MMAP,
        };
        if (ioctl(video_fd, VIDIOC_DQBUF, &frame) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed errno=%d(%s)", errno, strerror(errno));
            break;
        }

        frames++;
        if ((frames % 30) == 0) {
            const int64_t elapsed = uptime_ms() - start_ms;
            ESP_LOGI(TAG, "Captured %" PRIu32 " frames in %" PRId64 " ms, last bytesused=%lu",
                     frames, elapsed, frame.bytesused);
        }

        if (ioctl(video_fd, VIDIOC_QBUF, &frame) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed errno=%d(%s)", errno, strerror(errno));
            break;
        }
    }

    ioctl(video_fd, VIDIOC_STREAMOFF, &type);
    munmap(mmap_start, buffer.length);
    return ESP_FAIL;
}

void app_main(void)
{
    ESP_ERROR_CHECK(configure_power_hold());
    ESP_LOGI(TAG, "Camera-only test booted. LCD/audio/network/buttons are not initialized.");

    ESP_LOGI(TAG, "Initializing GC2145 camera via esp_video (auto-detect enabled)...");
    esp_err_t err = init_camera_video();
    if (err == ESP_OK) {
        int video_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
        if (video_fd < 0) {
            ESP_LOGE(TAG, "open %s failed errno=%d(%s)", ESP_VIDEO_DVP_DEVICE_NAME, errno, strerror(errno));
            err = ESP_FAIL;
        } else {
            err = query_camera_format(video_fd);
            if (err == ESP_OK) {
                err = stream_camera_frames(video_fd);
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
