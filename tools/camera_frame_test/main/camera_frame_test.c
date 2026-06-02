/**
 * camera_frame_test — 单帧摄像头抓取测试
 *
 * 测试摄像头整个链路是否正常工作:
 *   1. esp_video_init (DVP 硬件初始化 + SCCB/I2C + 传感器检测)
 *   2. V4L2 设备打开 /dev/video2
 *   3. 查询能力集 → 枚举格式 → 选择最佳格式
 *   4. 申请 DMA buffer (mmap)
 *   5. 启动视频流 (VIDIOC_STREAMON)
 *   6. 抓取一帧画面 (VIDIOC_DQBUF)
 *   7. 打印帧信息 (尺寸、格式、大小、前 32 字节 hexdump)
 *   8. 归还 buffer (VIDIOC_QBUF)
 *   9. 停止流 → 释放资源 → 反初始化
 *
 * 引脚定义 (DOIT AI Eye Vision 底板):
 *   I2C:     SCL=IO4,  SDA=IO5  (与 ES8311/MFRC522 共享)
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
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "linux/videodev2.h"
#include "nvs_flash.h"

/* ==================== 引脚定义 (DOIT AI Eye Vision) ==================== */

#define PIN_PWR_HOLD     GPIO_NUM_10

/* I2C (共享总线: ES8311 + MFRC522 + GC2145) */
#define PIN_I2C_SCL      GPIO_NUM_4
#define PIN_I2C_SDA      GPIO_NUM_5

/* 摄像头 DVP */
#define PIN_CAM_XCLK     GPIO_NUM_2
#define PIN_CAM_PCLK     GPIO_NUM_1
#define PIN_CAM_VSYNC    GPIO_NUM_43
#define PIN_CAM_HREF     GPIO_NUM_44
#define PIN_CAM_D0       GPIO_NUM_13
#define PIN_CAM_D1       GPIO_NUM_8
#define PIN_CAM_D2       GPIO_NUM_18
#define PIN_CAM_D3       GPIO_NUM_9
#define PIN_CAM_D4       GPIO_NUM_21
#define PIN_CAM_D5       GPIO_NUM_38
#define PIN_CAM_D6       GPIO_NUM_39
#define PIN_CAM_D7       GPIO_NUM_40

#define CAMERA_PIN_PWDN  GPIO_NUM_NC
#define CAMERA_PIN_RESET GPIO_NUM_NC

#define CAMERA_XCLK_FREQ_HZ  (20000000)

/* ==================== 日志标签 ==================== */

static const char* TAG = "cam_frame_test";

/* I2C 总线句柄 — 与主工程一致，I2C_NUM_0 共享总线 */
static i2c_master_bus_handle_t i2c_bus_ = NULL;

/* ==================== 工具函数 ==================== */

/** 将 V4L2 pixelformat 四字符码转为可读字符串 */
static void fourcc_to_str(uint32_t pixelformat, char out[5]) {
    out[0] = (pixelformat >> 0) & 0xFF;
    out[1] = (pixelformat >> 8) & 0xFF;
    out[2] = (pixelformat >> 16) & 0xFF;
    out[3] = (pixelformat >> 24) & 0xFF;
    out[4] = '\0';
}

/** 打印十六进制 dump */
static void hexdump(const uint8_t* data, size_t len) {
    printf("    ");
    for (size_t i = 0; i < len; i++) {
        printf("%02X ", data[i]);
        if ((i + 1) % 16 == 0 && (i + 1) < len) {
            printf("\n    ");
        }
    }
    printf("\n");
}

/* ==================== 各阶段测试函数 ==================== */

/**
 * Phase 1: 电源锁存
 * 拉高 PWR_HOLD GPIO，保持系统供电
 */
static esp_err_t phase1_power_hold(void) {
    ESP_LOGI(TAG, "===== Phase 1: Power Hold =====");

    if (PIN_PWR_HOLD == GPIO_NUM_NC) {
        ESP_LOGW(TAG, "PWR_HOLD pin not defined, skipping");
        return ESP_OK;
    }

    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << PIN_PWR_HOLD),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    gpio_set_level(PIN_PWR_HOLD, 1);
    ESP_LOGI(TAG, "PWR_HOLD GPIO%d set HIGH", PIN_PWR_HOLD);
    return ESP_OK;
}

/**
 * Phase 2: 初始化 NVS
 * esp_video_init 需要 NVS 来存储传感器检测的校准数据
 */
static esp_err_t phase2_init_nvs(void) {
    ESP_LOGI(TAG, "===== Phase 2: Init NVS =====");

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition needs erase, erasing...");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_LOGI(TAG, "NVS initialized OK");
    return ESP_OK;
}

/**
 * Phase 3: 初始化 I2C 总线 + esp_video_init
 * 与主工程 DOIT AI Eye Vision 板完全一致:
 *   - 先初始化 I2C_NUM_0 (IO4/IO5) 共享总线
 *   - 再以 init_sccb=false 将 I2C 句柄传入 esp_video_init
 */
static esp_err_t phase3_init_i2c_and_video(void) {
    ESP_LOGI(TAG, "===== Phase 3: Init I2C bus + esp_video_init =====");

    /* 3a. 初始化 I2C_NUM_0 共享总线 (与 ES8311/MFRC522 共用) */
    ESP_LOGI(TAG, "Initializing I2C_NUM_0 (SCL=IO%d, SDA=IO%d)...",
             PIN_I2C_SCL, PIN_I2C_SDA);
    i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = 1,
        },
    };
    esp_err_t err = i2c_new_master_bus(&i2c_cfg, &i2c_bus_);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "I2C_NUM_0 initialized OK");

    /* 3b. DVP 引脚配置 */
    esp_cam_ctlr_dvp_pin_config_t dvp_pin = {
        .data_width = CAM_CTLR_DATA_WIDTH_8,
        .data_io = {
            [0] = PIN_CAM_D0,
            [1] = PIN_CAM_D1,
            [2] = PIN_CAM_D2,
            [3] = PIN_CAM_D3,
            [4] = PIN_CAM_D4,
            [5] = PIN_CAM_D5,
            [6] = PIN_CAM_D6,
            [7] = PIN_CAM_D7,
        },
        .vsync_io = PIN_CAM_VSYNC,
        .de_io    = PIN_CAM_HREF,
        .pclk_io  = PIN_CAM_PCLK,
        .xclk_io  = PIN_CAM_XCLK,
    };

    /* 3c. SCCB (I2C) 配置 — 传入已初始化的 I2C 句柄 */
    esp_video_init_sccb_config_t sccb = {
        .init_sccb = false,             /* 不创建新 I2C 总线 */
        .i2c_handle = i2c_bus_,         /* 使用已创建的 I2C_NUM_0 */
        .freq = 100000,
    };

    /* 3d. DVP 总配置 */
    esp_video_init_dvp_config_t dvp = {
        .sccb_config = sccb,
        .reset_pin   = CAMERA_PIN_RESET,
        .pwdn_pin    = CAMERA_PIN_PWDN,
        .dvp_pin     = dvp_pin,
        .xclk_freq   = CAMERA_XCLK_FREQ_HZ,
    };

    /* 3e. 顶层视频初始化配置 */
    esp_video_init_config_t video_config = {
        .dvp = &dvp,
    };

    err = esp_video_init(&video_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_video_init failed: %s (0x%X)", esp_err_to_name(err), err);
        return err;
    }

    ESP_LOGI(TAG, "esp_video_init OK — DVP hardware + sensor ready");
    return ESP_OK;
}

/**
 * Phase 4: 打开 V4L2 设备 → 查询 → 选格式 → 设格式
 */
static esp_err_t phase4_v4l2_open_and_config(int* out_fd, struct v4l2_format* out_fmt) {
    ESP_LOGI(TAG, "===== Phase 4: V4L2 device open + format negotiation =====");

    const char* dev_name = ESP_VIDEO_DVP_DEVICE_NAME;  /* "/dev/video2" */
    int fd = open(dev_name, O_RDWR);
    if (fd < 0) {
        ESP_LOGE(TAG, "open(%s) failed, errno=%d (%s)", dev_name, errno, strerror(errno));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Opened %s, fd=%d", dev_name, fd);

    /* 查询设备能力 */
    struct v4l2_capability cap = {0};
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QUERYCAP failed, errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Driver: %s | Card: %s | Bus: %s",
             cap.driver, cap.card, cap.bus_info);
    ESP_LOGI(TAG, "Capabilities: 0x%08" PRIX32 " | Device Caps: 0x%08" PRIX32,
             cap.capabilities, cap.device_caps);

    /* 获取当前默认格式 */
    struct v4l2_format fmt = {0};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_G_FMT, &fmt) != 0) {
        ESP_LOGE(TAG, "VIDIOC_G_FMT failed, errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }

    char fourcc[5];
    fourcc_to_str(fmt.fmt.pix.pixelformat, fourcc);
    ESP_LOGI(TAG, "Default format: %s (0x%08" PRIX32 "), %ux%u, sizeimage=%u",
             fourcc, fmt.fmt.pix.pixelformat,
             fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.sizeimage);

    /* S_FMT — 使用默认 RGB565 格式配置传感器输出寄存器 */
    struct v4l2_format set_fmt = {0};
    set_fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    set_fmt.fmt.pix.width = fmt.fmt.pix.width;
    set_fmt.fmt.pix.height = fmt.fmt.pix.height;
    set_fmt.fmt.pix.pixelformat = fmt.fmt.pix.pixelformat;  /* RGB565 */

    fourcc_to_str(set_fmt.fmt.pix.pixelformat, fourcc);
    ESP_LOGI(TAG, "Calling VIDIOC_S_FMT (%s, %ux%u)...",
             fourcc, set_fmt.fmt.pix.width, set_fmt.fmt.pix.height);
    if (ioctl(fd, VIDIOC_S_FMT, &set_fmt) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed, errno=%d (%s)", errno, strerror(errno));
        close(fd);
        return ESP_FAIL;
    }

    /* 回读确认 */
    struct v4l2_format confirmed_fmt = {0};
    confirmed_fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_G_FMT, &confirmed_fmt) == 0) {
        fourcc_to_str(confirmed_fmt.fmt.pix.pixelformat, fourcc);
        ESP_LOGI(TAG, "Confirmed: %s %ux%u, sizeimage=%u",
                 fourcc, confirmed_fmt.fmt.pix.width, confirmed_fmt.fmt.pix.height,
                 confirmed_fmt.fmt.pix.sizeimage);
    }

    *out_fd = fd;
    *out_fmt = confirmed_fmt;
    return ESP_OK;
}

/**
 * Phase 5: 申请 mmap buffer → 入队 → 启动流
 */
static esp_err_t phase5_request_buffers_and_streamon(int fd, int* out_buf_count,
                                                      void** out_mmap_addrs,
                                                      size_t* out_mmap_lengths) {
    ESP_LOGI(TAG, "===== Phase 5: Request buffers + Stream ON =====");

    /* 申请 3 个 buffer (与 pcb_test 一致) */
    struct v4l2_requestbuffers req = {0};
    req.count = 3;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;

    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed, errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Requested %u buffers, got %u", 3, req.count);

    /* 逐个 mmap + 入队 */
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_buffer buf = {0};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;

        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF[%u] failed, errno=%d (%s)",
                     i, errno, strerror(errno));
            return ESP_FAIL;
        }

        void* start = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                           MAP_SHARED, fd, buf.m.offset);
        if (start == MAP_FAILED) {
            ESP_LOGE(TAG, "mmap[%u] failed, errno=%d (%s)", i, errno, strerror(errno));
            return ESP_FAIL;
        }

        out_mmap_addrs[i] = start;
        out_mmap_lengths[i] = buf.length;
        ESP_LOGI(TAG, "Buffer[%u]: mmap addr=%p, length=%u", i, start, buf.length);

        /* 将 buffer 送入驱动队列 */
        if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF[%u] failed, errno=%d (%s)",
                     i, errno, strerror(errno));
            return ESP_FAIL;
        }
    }

    /* 启动视频流 */
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed, errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Stream ON — camera is capturing");

    *out_buf_count = req.count;
    return ESP_OK;
}

/* ==================== GC2145 I2C 寄存器读写 ==================== */

#define GC2145_I2C_ADDR  0x3C    /* 7-bit address */

static esp_err_t gc2145_write_reg(i2c_master_bus_handle_t bus, uint8_t reg, uint8_t val)
{
    i2c_master_dev_handle_t dev_handle = NULL;
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = GC2145_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &dev_cfg, &dev_handle);
    if (ret != ESP_OK) return ret;

    uint8_t buf[2] = {reg, val};
    ret = i2c_master_transmit(dev_handle, buf, 2, 100);
    i2c_master_bus_rm_device(dev_handle);
    return ret;
}

static esp_err_t gc2145_read_reg(i2c_master_bus_handle_t bus, uint8_t reg, uint8_t* val)
{
    i2c_master_dev_handle_t dev_handle = NULL;
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = GC2145_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &dev_cfg, &dev_handle);
    if (ret != ESP_OK) return ret;

    ret = i2c_master_transmit_receive(dev_handle, &reg, 1, val, 1, 100);
    i2c_master_bus_rm_device(dev_handle);
    return ret;
}

/**
 * Phase 5.5: 诊断 GC2145 DVP 输出状态
 * 直接通过 I2C 读取传感器寄存器，验证流输出是否被正确使能
 */
static void phase55_check_gc2145_stream(void) {
    ESP_LOGI(TAG, "===== Phase 5.5: Check GC2145 DVP stream registers =====");

    /* 选择 Page 0 */
    esp_err_t ret = gc2145_write_reg(i2c_bus_, 0xFE, 0x00);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to select GC2145 page 0: %s", esp_err_to_name(ret));
        return;
    }

    /* 读取 0xF2 (DVP stream enable: 0x0F=on, 0x00=off) */
    uint8_t f2_val = 0;
    ret = gc2145_read_reg(i2c_bus_, 0xF2, &f2_val);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "GC2145 Reg 0xF2 (stream): 0x%02X %s",
                 f2_val, (f2_val == 0x0F) ? " — DVP stream ON ✅" :
                 (f2_val == 0x00) ? " — DVP stream OFF ❌" : " — UNEXPECTED ⚠️");
    } else {
        ESP_LOGE(TAG, "Failed to read GC2145 0xF2: %s", esp_err_to_name(ret));
    }

    /* 读取 0xC2 (DVP output buffer enable: bit4=0x10=on) */
    uint8_t c2_val = 0;
    ret = gc2145_read_reg(i2c_bus_, 0xC2, &c2_val);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "GC2145 Reg 0xC2 (output buf): 0x%02X %s",
                 c2_val, (c2_val & 0x10) ? " — DVP output ON ✅" : " — DVP output OFF ❌");
    } else {
        ESP_LOGE(TAG, "Failed to read GC2145 0xC2: %s", esp_err_to_name(ret));
    }
}

/**
 * Phase 6: 抓取一帧画面
 * 使用阻塞式 VIDIOC_DQBUF（与主项目 esp32_camera.cc 和 pcb_test 完全一致）
 */
static esp_err_t phase6_capture_one_frame(int fd, int buf_count,
                                          void** mmap_addrs, size_t* mmap_lengths) {
    ESP_LOGI(TAG, "===== Phase 6: Capture ONE frame (blocking DQBUF) =====");
    ESP_LOGI(TAG, "Calling VIDIOC_DQBUF (will block until frame arrives)...");

    struct v4l2_buffer buf = {0};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;

    /* 纯阻塞 DQBUF — 主工程 Esp32Camera 和 pcb_test 都是这样做的 */
    int rc = ioctl(fd, VIDIOC_DQBUF, &buf);
    if (rc != 0) {
        ESP_LOGE(TAG, "VIDIOC_DQBUF failed, errno=%d (%s)", errno, strerror(errno));
        return ESP_FAIL;
    }

    /* 帧信息 */
    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "  FRAME CAPTURED SUCCESSFULLY!");
    ESP_LOGI(TAG, "==============================================");
    ESP_LOGI(TAG, "  Index:       %u", buf.index);
    ESP_LOGI(TAG, "  Byesused:    %u bytes", buf.bytesused);
    ESP_LOGI(TAG, "  Length:      %u bytes", buf.length);
    ESP_LOGI(TAG, "  Sequence:    %u", buf.sequence);
    ESP_LOGI(TAG, "  Timestamp:   %u.%06u sec",
             (unsigned)(buf.timestamp.tv_sec),
             (unsigned)(buf.timestamp.tv_usec));
    ESP_LOGI(TAG, "  Flags:       0x%08" PRIX32, buf.flags);
    ESP_LOGI(TAG, "  Field:       %u", buf.field);

    /* 打印前 64 字节 (hexdump) */
    const uint8_t* data = (const uint8_t*)mmap_addrs[buf.index];
    size_t dump_len = buf.bytesused < 64 ? buf.bytesused : 64;
    ESP_LOGI(TAG, "  First %u bytes:", (unsigned)dump_len);
    hexdump(data, dump_len);

    /* 关闭所有日志，通过串口输出纯 hex 帧数据 */
    esp_log_level_set("*", ESP_LOG_NONE);
    vTaskDelay(pdMS_TO_TICKS(100));  /* 等日志刷完 */

    write(STDOUT_FILENO, "\n<<<FRAME_START>>>\n", 19);
    /* 逐行输出 hex (64 hex/行 = 32 bytes) */
    char hex_buf[130];
    for (size_t i = 0; i < buf.bytesused; i += 64) {
        int pos = 0;
        for (size_t j = i; j < i + 64 && j < buf.bytesused; j++) {
            hex_buf[pos++] = "0123456789ABCDEF"[data[j] >> 4];
            hex_buf[pos++] = "0123456789ABCDEF"[data[j] & 0x0F];
        }
        hex_buf[pos++] = '\n';
        write(STDOUT_FILENO, hex_buf, pos);
    }
    write(STDOUT_FILENO, "<<<FRAME_END>>>\n", 16);

    esp_log_level_set("*", CONFIG_LOG_DEFAULT_LEVEL);
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "Frame hex sent (%u bytes)", buf.bytesused);

    ESP_LOGI(TAG, "==============================================");

    /* 归还 buffer */
    if (ioctl(fd, VIDIOC_QBUF, &buf) != 0) {
        ESP_LOGW(TAG, "VIDIOC_QBUF (return) failed, errno=%d (%s)", errno, strerror(errno));
    } else {
        ESP_LOGI(TAG, "Buffer returned to driver queue");
    }

    return ESP_OK;
}

/**
 * Phase 7: 停止流 + 释放资源
 */
static esp_err_t phase7_cleanup(int fd, int buf_count,
                                void** mmap_addrs, size_t* mmap_lengths) {
    ESP_LOGI(TAG, "===== Phase 7: Cleanup =====");

    /* 停止视频流 */
    if (fd >= 0) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(fd, VIDIOC_STREAMOFF, &type) != 0) {
            ESP_LOGW(TAG, "VIDIOC_STREAMOFF failed, errno=%d (%s)", errno, strerror(errno));
        } else {
            ESP_LOGI(TAG, "Stream OFF");
        }
    }

    /* 释放 mmap */
    for (int i = 0; i < buf_count; i++) {
        if (mmap_addrs[i] && mmap_lengths[i]) {
            munmap(mmap_addrs[i], mmap_lengths[i]);
            ESP_LOGI(TAG, "munmap[%d] addr=%p, length=%u",
                     i, mmap_addrs[i], (unsigned)mmap_lengths[i]);
        }
    }

    /* 关闭设备 */
    if (fd >= 0) {
        close(fd);
        ESP_LOGI(TAG, "Device closed");
    }

    /* 反初始化 esp_video */
    esp_err_t err = esp_video_deinit();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "esp_video_deinit: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "esp_video_deinit OK");
    }

    /* 释放 I2C 总线 */
    if (i2c_bus_ != NULL) {
        i2c_del_master_bus(i2c_bus_);
        i2c_bus_ = NULL;
        ESP_LOGI(TAG, "I2C bus released");
    }

    return ESP_OK;
}

/* ==================== 主入口 ==================== */

void app_main(void) {
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "╔══════════════════════════════════════════════╗");
    ESP_LOGI(TAG, "║     Camera Frame Capture Test               ║");
    ESP_LOGI(TAG, "║     Single frame capture & diagnostic       ║");
    ESP_LOGI(TAG, "╚══════════════════════════════════════════════╝");
    ESP_LOGI(TAG, "");

    esp_err_t ret;

    /* Phase 1: 电源锁存 */
    ret = phase1_power_hold();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 1 FAILED, aborting");
        return;
    }

    /* Phase 2: 初始化 NVS */
    ret = phase2_init_nvs();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 2 FAILED, aborting");
        return;
    }

    /* Phase 3: I2C 总线 + esp_video_init */
    ret = phase3_init_i2c_and_video();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 3 FAILED — check camera wiring and sensor");
        return;
    }

    /* Phase 4: V4L2 设备打开 + 格式协商 */
    int video_fd = -1;
    struct v4l2_format negotiated_fmt = {0};
    ret = phase4_v4l2_open_and_config(&video_fd, &negotiated_fmt);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 4 FAILED");
        esp_video_deinit();
        return;
    }

    /* Phase 5: 申请 buffer + 启动流 */
    int buf_count = 0;
    void* mmap_addrs[4] = {0};   /* 最多支持 4 个 buffer */
    size_t mmap_lengths[4] = {0};
    ret = phase5_request_buffers_and_streamon(video_fd, &buf_count,
                                              mmap_addrs, mmap_lengths);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 5 FAILED");
        close(video_fd);
        esp_video_deinit();
        return;
    }

    /* 等待 500ms，让传感器稳定输出 */
    ESP_LOGI(TAG, "Waiting 500ms for sensor to stabilize...");
    vTaskDelay(pdMS_TO_TICKS(500));

    /* Phase 5.5: 诊断 GC2145 流寄存器 */
    phase55_check_gc2145_stream();

    /* Phase 6: 抓取一帧 */
    ret = phase6_capture_one_frame(video_fd, buf_count, mmap_addrs, mmap_lengths);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Phase 6 FAILED — no frame received");
    }

    /* Phase 7: 清理资源 */
    phase7_cleanup(video_fd, buf_count, mmap_addrs, mmap_lengths);

    ESP_LOGI(TAG, "");
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "╔══════════════════════════════════════════════╗");
        ESP_LOGI(TAG, "║  TEST PASSED — Camera pipeline is OK!       ║");
        ESP_LOGI(TAG, "╚══════════════════════════════════════════════╝");
    } else {
        ESP_LOGE(TAG, "╔══════════════════════════════════════════════╗");
        ESP_LOGE(TAG, "║  TEST FAILED — Check logs above             ║");
        ESP_LOGE(TAG, "╚══════════════════════════════════════════════╝");
    }
    ESP_LOGI(TAG, "");
}
