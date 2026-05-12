#include "dual_network_board.h"
#include "audio/codecs/es8311_audio_codec.h"
#include "display/dual_eye_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "boards/common/touch_button.h"
#include "esp32_camera.h"
#include "mcp_server.h"
#include <adc_battery_estimation.h>
#include "assets/lang_config.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <driver/i2c_master.h>
#include <esp_lcd_gc9a01.h>
#include <font_emoji.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <vector>
#include <string>
#include <inttypes.h>

#define TAG "DoitAiEyeVision"

class Pn532Nfc {
public:
    struct TagInfo {
        bool present = false;
        uint16_t atqa = 0;
        uint8_t sak = 0;
        std::vector<uint8_t> uid;
    };

    Pn532Nfc(i2c_master_bus_handle_t i2c_bus, uint8_t addr, gpio_num_t reset_pin)
        : reset_pin_(reset_pin) {
        i2c_device_config_t i2c_device_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addr,
            .scl_speed_hz = NFC_I2C_CLK_HZ,
            .scl_wait_us = 0,
            .flags = {
                .disable_ack_check = 0,
            },
        };
        ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus, &i2c_device_cfg, &i2c_device_));
    }

    bool Initialize() {
        if (initialized_) {
            return true;
        }

        HardwareReset();
        Wakeup();

        uint32_t version = 0;
        if (!ReadFirmwareVersion(version)) {
            ESP_LOGW(TAG, "PN532 not detected on I2C address 0x%02X", NFC_I2C_ADDR);
            return false;
        }

        if (!SamConfiguration()) {
            ESP_LOGW(TAG, "PN532 SAMConfiguration failed");
            return false;
        }

        firmware_version_ = version;
        initialized_ = true;
        ESP_LOGI(TAG, "PN532 initialized, firmware=0x%08" PRIX32, firmware_version_);
        return true;
    }

    bool IsReady() const {
        return initialized_;
    }

    bool GetFirmwareVersion(uint32_t& version) {
        if (firmware_version_ != 0) {
            version = firmware_version_;
            return true;
        }
        return ReadFirmwareVersion(version);
    }

    bool ReadPassiveTargetUid(TagInfo& tag, int timeout_ms) {
        tag = {};
        if (!Initialize()) {
            return false;
        }

        std::vector<uint8_t> response;
        const uint8_t command[] = {
            kCommandInListPassiveTarget,
            0x01, // max one target
            0x00, // 106 kbps type A
        };
        if (!ReadResponse(command, sizeof(command), response, timeout_ms)) {
            return true;
        }

        if (response.empty() || response[0] == 0) {
            return true;
        }
        if (response.size() < 6) {
            ESP_LOGW(TAG, "PN532 target response too short: %u", static_cast<unsigned>(response.size()));
            return false;
        }

        const uint8_t uid_len = response[5];
        if (response.size() < static_cast<size_t>(6 + uid_len)) {
            ESP_LOGW(TAG, "PN532 UID response truncated");
            return false;
        }

        tag.present = true;
        tag.atqa = (static_cast<uint16_t>(response[2]) << 8) | response[3];
        tag.sak = response[4];
        tag.uid.assign(response.begin() + 6, response.begin() + 6 + uid_len);
        return true;
    }

private:
    static constexpr uint8_t kPreamble = 0x00;
    static constexpr uint8_t kStartCode1 = 0x00;
    static constexpr uint8_t kStartCode2 = 0xFF;
    static constexpr uint8_t kHostToPn532 = 0xD4;
    static constexpr uint8_t kPn532ToHost = 0xD5;
    static constexpr uint8_t kPostamble = 0x00;
    static constexpr uint8_t kI2cReady = 0x01;
    static constexpr uint8_t kCommandGetFirmwareVersion = 0x02;
    static constexpr uint8_t kCommandSamConfiguration = 0x14;
    static constexpr uint8_t kCommandInListPassiveTarget = 0x4A;

    i2c_master_dev_handle_t i2c_device_ = nullptr;
    gpio_num_t reset_pin_ = GPIO_NUM_NC;
    bool initialized_ = false;
    uint32_t firmware_version_ = 0;

    static uint8_t Checksum(uint8_t value) {
        return static_cast<uint8_t>(~value + 1);
    }

    void HardwareReset() {
        if (reset_pin_ == GPIO_NUM_NC) {
            return;
        }

        gpio_config_t reset_cfg = {
            .pin_bit_mask = (1ULL << reset_pin_),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&reset_cfg));
        gpio_set_level(reset_pin_, 0);
        vTaskDelay(pdMS_TO_TICKS(100));
        gpio_set_level(reset_pin_, 1);
        vTaskDelay(pdMS_TO_TICKS(400));
    }

    void Wakeup() {
        uint8_t wakeup = 0x00;
        i2c_master_transmit(i2c_device_, &wakeup, sizeof(wakeup), 100);
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    bool WaitReady(int timeout_ms) {
        const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
        do {
            uint8_t status = 0;
            esp_err_t err = i2c_master_receive(i2c_device_, &status, sizeof(status), 20);
            if (err == ESP_OK && status == kI2cReady) {
                return true;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        } while (esp_timer_get_time() < deadline);
        return false;
    }

    bool ReadAck() {
        static const uint8_t kAckFrame[] = {0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00};
        if (!WaitReady(1000)) {
            return false;
        }

        uint8_t ack[sizeof(kAckFrame) + 1] = {};
        esp_err_t err = i2c_master_receive(i2c_device_, ack, sizeof(ack), 100);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "PN532 ACK read failed: %s", esp_err_to_name(err));
            return false;
        }
        if (ack[0] != kI2cReady) {
            return false;
        }
        for (size_t i = 0; i < sizeof(kAckFrame); ++i) {
            if (ack[i + 1] != kAckFrame[i]) {
                return false;
            }
        }
        return true;
    }

    bool SendCommand(const uint8_t* command, size_t command_len) {
        const uint8_t len = static_cast<uint8_t>(command_len + 1);
        std::vector<uint8_t> frame;
        frame.reserve(command_len + 8);
        frame.push_back(kPreamble);
        frame.push_back(kStartCode1);
        frame.push_back(kStartCode2);
        frame.push_back(len);
        frame.push_back(Checksum(len));
        frame.push_back(kHostToPn532);

        uint8_t sum = kHostToPn532;
        for (size_t i = 0; i < command_len; ++i) {
            frame.push_back(command[i]);
            sum = static_cast<uint8_t>(sum + command[i]);
        }
        frame.push_back(Checksum(sum));
        frame.push_back(kPostamble);

        esp_err_t err = i2c_master_transmit(i2c_device_, frame.data(), frame.size(), 1000);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "PN532 command write failed: %s", esp_err_to_name(err));
            return false;
        }
        return ReadAck();
    }

    bool ReadResponse(const uint8_t* command, size_t command_len, std::vector<uint8_t>& response, int timeout_ms) {
        response.clear();
        if (command_len == 0 || !SendCommand(command, command_len)) {
            return false;
        }
        if (!WaitReady(timeout_ms)) {
            return false;
        }

        uint8_t raw[64] = {};
        esp_err_t err = i2c_master_receive(i2c_device_, raw, sizeof(raw), 1000);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "PN532 response read failed: %s", esp_err_to_name(err));
            return false;
        }

        if (raw[0] != kI2cReady || raw[1] != kPreamble || raw[2] != kStartCode1 || raw[3] != kStartCode2) {
            return false;
        }

        const uint8_t len = raw[4];
        if (len < 2 || static_cast<uint8_t>(len + raw[5]) != 0 || len + 8 > sizeof(raw)) {
            return false;
        }
        if (raw[6] != kPn532ToHost || raw[7] != static_cast<uint8_t>(command[0] + 1)) {
            return false;
        }

        uint8_t sum = 0;
        for (size_t i = 0; i < len; ++i) {
            sum = static_cast<uint8_t>(sum + raw[6 + i]);
        }
        if (static_cast<uint8_t>(sum + raw[6 + len]) != 0) {
            return false;
        }

        const size_t data_len = len - 2;
        response.assign(raw + 8, raw + 8 + data_len);
        return true;
    }

    bool ReadFirmwareVersion(uint32_t& version) {
        std::vector<uint8_t> response;
        const uint8_t command[] = {kCommandGetFirmwareVersion};
        if (!ReadResponse(command, sizeof(command), response, 1000) || response.size() < 4) {
            return false;
        }

        version = (static_cast<uint32_t>(response[0]) << 24) |
                  (static_cast<uint32_t>(response[1]) << 16) |
                  (static_cast<uint32_t>(response[2]) << 8) |
                  response[3];
        return true;
    }

    bool SamConfiguration() {
        std::vector<uint8_t> response;
        const uint8_t command[] = {
            kCommandSamConfiguration,
            0x01, // normal mode
            0x14, // timeout: about one second
            0x01,
        };
        return ReadResponse(command, sizeof(command), response, 1000);
    }
};

static std::string BytesToHex(const std::vector<uint8_t>& data) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(data.size() * 2);
    for (uint8_t byte : data) {
        out.push_back(kHex[(byte >> 4) & 0x0F]);
        out.push_back(kHex[byte & 0x0F]);
    }
    return out;
}


class DoitAiEyeVisionBoard : public DualNetworkBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_;
    Display* display_ = nullptr;
    Esp32Camera* camera_ = nullptr;
    Pn532Nfc* nfc_ = nullptr;
    adc_battery_estimation_handle_t battery_handle_ = nullptr;
    esp_timer_handle_t battery_check_timer_ = nullptr;
    bool low_battery_warned_ = false;  // 防止重复播放
    bool low_battery_notice_pending_ = false;
    
    // 自定义电压-电量映射表 (3.5V-4.2V 线性映射)
    // 只需首尾两点，库会自动线性插值
    // 计算公式: capacity = (voltage - 3.5) / (4.2 - 3.5) * 100
    static constexpr battery_point_t custom_battery_points_[] = {
        {4.20f, 100},  // 满电
        {3.50f, 0},    // 空电
    };
    
    // 休眠定时器（4分钟 idle 后触发）
    esp_timer_handle_t hibernation_timer_ = nullptr;
    static constexpr int HIBERNATION_TIMEOUT_MS = 4 * 60 * 1000;  // 4分钟

    std::unique_ptr<TouchButton> touch_button_;

    /* LCD IO and panel */
    esp_lcd_panel_io_handle_t lcd_io1 = NULL;
    esp_lcd_panel_handle_t lcd_panel1 = NULL;
    esp_lcd_panel_io_handle_t lcd_io2 = NULL;
    esp_lcd_panel_handle_t lcd_panel2 = NULL;

    // LCD �����������ڱ���˫������
    SemaphoreHandle_t lcd_mutex = NULL;
    void lcd_mutex_init(void) {
        if (lcd_mutex == NULL) {
            lcd_mutex = xSemaphoreCreateMutex();
            if (lcd_mutex == NULL) {
                ESP_LOGE(TAG, "Failed to create LCD mutex");
                abort();
            }
        }
    }

    bool IsCameraPin(gpio_num_t pin) const {
        if (pin == GPIO_NUM_NC) {
            return false;
        }

        const gpio_num_t camera_pins[] = {
            CAMERA_PIN_XCLK,
            CAMERA_PIN_PCLK,
            CAMERA_PIN_VSYNC,
            CAMERA_PIN_HREF,
            CAMERA_PIN_D0,
            CAMERA_PIN_D1,
            CAMERA_PIN_D2,
            CAMERA_PIN_D3,
            CAMERA_PIN_D4,
            CAMERA_PIN_D5,
            CAMERA_PIN_D6,
            CAMERA_PIN_D7,
        };
        for (gpio_num_t camera_pin : camera_pins) {
            if (pin == camera_pin) {
                return true;
            }
        }
        return false;
    }

    bool CameraOverlapsLcd2Pins() const {
        const gpio_num_t lcd2_pins[] = {
            GC9A01_SPI2_LCD_GPIO_SCLK,
            GC9A01_SPI2_LCD_GPIO_MOSI,
            GC9A01_SPI2_LCD_GPIO_RST,
            GC9A01_SPI2_LCD_GPIO_DC,
            GC9A01_SPI2_LCD_GPIO_CS,
        };
        for (gpio_num_t lcd_pin : lcd2_pins) {
            if (IsCameraPin(lcd_pin)) {
                return true;
            }
        }
        return false;
    }

    void InitializeI2c() {
        // Initialize shared I2C bus for ES8311, camera SCCB and PN532
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
        ESP_LOGI(TAG, "Shared I2C bus initialized");
    }

    // 独立的 ADC 调试函数 - 直接读取 GPIO9 原始 ADC 数据
    void DebugBatteryAdc() {
        ESP_LOGI(TAG, "========== GPIO9 ADC 原始数据调试 ==========");
        
        // 创建独立的 ADC 句柄进行调试
        adc_oneshot_unit_handle_t adc_handle;
        adc_oneshot_unit_init_cfg_t init_cfg = {
            .unit_id = BATTERY_ADC_UNIT,
        };
        esp_err_t err = adc_oneshot_new_unit(&init_cfg, &adc_handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ADC 初始化失败: %s", esp_err_to_name(err));
            return;
        }
        
        // 配置 ADC 通道
        adc_oneshot_chan_cfg_t chan_cfg = {
            .atten = ADC_ATTEN_DB_12,  // 12dB 衰减，支持 0-3.3V
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        err = adc_oneshot_config_channel(adc_handle, BATTERY_ADC_CHANNEL, &chan_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ADC 通道配置失败: %s", esp_err_to_name(err));
            adc_oneshot_del_unit(adc_handle);
            return;
        }
        
        // 创建 ADC 校准句柄
        adc_cali_handle_t cali_handle = NULL;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_curve_fitting_config_t cali_cfg = {
            .unit_id = BATTERY_ADC_UNIT,
            .chan = BATTERY_ADC_CHANNEL,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        err = adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
        adc_cali_line_fitting_config_t cali_cfg = {
            .unit_id = BATTERY_ADC_UNIT,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        err = adc_cali_create_scheme_line_fitting(&cali_cfg, &cali_handle);
#endif
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "ADC 校准创建失败: %s (将使用未校准值)", esp_err_to_name(err));
        }
        
        // 多次采样并打印
        ESP_LOGI(TAG, "GPIO9 (ADC1_CH%d) 采样 5 次:", BATTERY_ADC_CHANNEL);
        ESP_LOGI(TAG, "-------------------------------------------");
        
        int total_raw = 0;
        int total_mv = 0;
        for (int i = 0; i < 5; i++) {
            int adc_raw = 0;
            err = adc_oneshot_read(adc_handle, BATTERY_ADC_CHANNEL, &adc_raw);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "第 %d 次 ADC 读取失败: %s", i + 1, esp_err_to_name(err));
                continue;
            }
            
            int voltage_mv = 0;
            if (cali_handle) {
                adc_cali_raw_to_voltage(cali_handle, adc_raw, &voltage_mv);
            }
            
            // 计算实际电池电压 (使用 4.7k:9.1k 分压比)
            // V_bat = V_adc * (4700 + 9100) / 9100 ≈ V_adc * 1.5165
            float battery_voltage = (float)voltage_mv / 1000.0f * 13800.0f / 9100.0f;
            
            ESP_LOGI(TAG, "第 %d 次: 原始值=%d, 采样电压=%dmV, 电池电压=%.3fV", 
                     i + 1, adc_raw, voltage_mv, battery_voltage);
            
            total_raw += adc_raw;
            total_mv += voltage_mv;
            vTaskDelay(pdMS_TO_TICKS(100));  // 间隔 100ms
        }
        
        // 打印平均值
        float avg_raw = total_raw / 5.0f;
        float avg_mv = total_mv / 5.0f;
        float avg_battery_v = avg_mv / 1000.0f * 13800.0f / 9100.0f;
        
        ESP_LOGI(TAG, "-------------------------------------------");
        ESP_LOGI(TAG, "平均值: 原始值=%.1f, 采样电压=%.1fmV, 电池电压=%.3fV", 
                 avg_raw, avg_mv, avg_battery_v);
        
        // 判断读取是否正常的参考标准
        ESP_LOGI(TAG, "-------------------------------------------");
        if (avg_raw < 100) {
            ESP_LOGW(TAG, "⚠️ 原始值过低，可能 GPIO9 未连接或接地");
        } else if (avg_raw > 4000) {
            ESP_LOGW(TAG, "⚠️ 原始值过高，可能 GPIO9 接到 3.3V 或 ADC 饱和");
        } else {
            ESP_LOGI(TAG, "✓ ADC 读取看起来正常");
        }
        
        if (avg_battery_v < 2.5f) {
            ESP_LOGW(TAG, "⚠️ 计算电池电压过低 (%.2fV < 2.5V)，检查分压电路", avg_battery_v);
        } else if (avg_battery_v > 4.5f) {
            ESP_LOGW(TAG, "⚠️ 计算电池电压过高 (%.2fV > 4.5V)，检查分压比是否正确", avg_battery_v);
        } else if (avg_battery_v >= 3.0f && avg_battery_v <= 4.2f) {
            ESP_LOGI(TAG, "✓ 电池电压在正常锂电池范围内 (3.0V - 4.2V)");
        }
        
        ESP_LOGI(TAG, "==============================================");
        
        // 清理资源
        if (cali_handle) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
            adc_cali_delete_scheme_curve_fitting(cali_handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
            adc_cali_delete_scheme_line_fitting(cali_handle);
#endif
        }
        adc_oneshot_del_unit(adc_handle);
    }

    void InitializeBatteryMonitor() {
        if (IsCameraPin(BATTERY_ADC_PIN)) {
            ESP_LOGW(TAG, "Skip battery ADC on GPIO%d because it overlaps with camera DVP pins", BATTERY_ADC_PIN);
            return;
        }

        // 先执行独立的 ADC 调试
        DebugBatteryAdc();
        
        // 使用自定义 3.5V-4.2V 电压映射表初始化电池监控
        // Using 4.7k:9.1k voltage divider based on hardware schematic
        adc_battery_estimation_t battery_cfg = {
            .internal = {
                .adc_unit = BATTERY_ADC_UNIT,
                .adc_bitwidth = ADC_BITWIDTH_DEFAULT,
                .adc_atten = ADC_ATTEN_DB_12,
            },
            .adc_channel = BATTERY_ADC_CHANNEL,
            .upper_resistor = 4700,
            .lower_resistor = 9100,
            .battery_points = custom_battery_points_,
            .battery_points_count = sizeof(custom_battery_points_) / sizeof(custom_battery_points_[0]),
            .charging_detect_cb = nullptr,
            .charging_detect_user_data = nullptr,
        };
        battery_handle_ = adc_battery_estimation_create(&battery_cfg);
        ESP_LOGI(TAG, "Battery monitor initialized on GPIO%d (3.5V-4.2V range)", BATTERY_ADC_PIN);
        
        // 调试：测试电量读取功能
        float battery_capacity = 0;
        esp_err_t err = adc_battery_estimation_get_capacity(battery_handle_, &battery_capacity);
        ESP_LOGI(TAG, "========== 电池监控读取结果 ==========");
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "电池电量: %.1f%%", battery_capacity);
        } else {
            ESP_LOGE(TAG, "电量读取失败: %s", esp_err_to_name(err));
        }
        ESP_LOGI(TAG, "电压范围: 3.5V (0%%) - 4.2V (100%%)");
        ESP_LOGI(TAG, "========================================");
        
        // 创建低电量检测定时器（每 60 秒检查一次）
        esp_timer_create_args_t timer_args = {
            .callback = [](void* arg) {
                auto* board = static_cast<DoitAiEyeVisionBoard*>(arg);
                board->CheckBatteryLevel();
            },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "battery_check",
            .skip_unhandled_events = true,
        };
        esp_timer_create(&timer_args, &battery_check_timer_);
        esp_timer_start_periodic(battery_check_timer_, 60 * 1000 * 1000);  // 60秒
        ESP_LOGI(TAG, "低电量检测定时器已启动（每60秒）");
    }
    
    void CheckBatteryLevel() {
        if (battery_handle_ == nullptr) return;
        
        float capacity = 0;
        esp_err_t err = adc_battery_estimation_get_capacity(battery_handle_, &capacity);
        if (err != ESP_OK) return;
        
        uint8_t level = (uint8_t)capacity;
        
        if (level < 20) {
            auto& app = Application::GetInstance();
            if (!low_battery_warned_) {
                ESP_LOGW(TAG, "电量过低: %d%%", level);
                low_battery_warned_ = true;
                low_battery_notice_pending_ = true;
            }
            if (low_battery_notice_pending_ && app.GetDeviceState() == kDeviceStateIdle) {
                ESP_LOGW(TAG, "播放低电量提示音");
                app.PlaySound(Lang::Sounds::OGG_POWER_LOW);
                low_battery_notice_pending_ = false;
            }
        }
        
        // 电量恢复时重置警告标志
        if (level >= 25) {
            low_battery_warned_ = false;
            low_battery_notice_pending_ = false;
        }
    }
    
    void InitializeHibernationTimer() {
        esp_timer_create_args_t timer_args = {
            .callback = [](void* arg) {
                auto* board = static_cast<DoitAiEyeVisionBoard*>(arg);
                board->TriggerHibernation();
            },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "hibernation",
            .skip_unhandled_events = true,
        };
        esp_timer_create(&timer_args, &hibernation_timer_);
        ESP_LOGI(TAG, "休眠定时器已创建（4分钟超时）");
    }
    
    void StartHibernationTimer() {
        if (hibernation_timer_ != nullptr) {
            esp_timer_stop(hibernation_timer_);
            esp_timer_start_once(hibernation_timer_, HIBERNATION_TIMEOUT_MS * 1000);  // 转换为微秒
            ESP_LOGI(TAG, "休眠定时器已启动（4分钟后触发）");
        }
    }
    
    void StopHibernationTimer() {
        if (hibernation_timer_ != nullptr) {
            esp_timer_stop(hibernation_timer_);
            ESP_LOGI(TAG, "休眠定时器已停止");
        }
    }
    
    void TriggerHibernation() {
        ESP_LOGW(TAG, "4分钟 idle 超时，播放休眠提醒");
        Application::GetInstance().PlaySound(Lang::Sounds::OGG_HIBERNATION);
        // TODO: 可在此添加实际休眠/深度睡眠逻辑
    }

    void InitializeButtons() {
        // IO46 按键配置：
        // - 上拉，按下为低电平 (active_high = false)
        // - 单击：打断或开始聆听（清除之前的聆听内容）
        // - 长按 3s：进入配网模式
        // - 配网模式中长按 3s：切换 4G 和 WiFi
        
        // 单击事件：使用事件位触发
        boot_button_.OnClick([]() {
            ESP_LOGI(TAG, "Button IO46 clicked (single click)");
            auto& app = Application::GetInstance();
            app.TriggerButtonClick();
        });
        
        // 长按事件：使用事件位触发（3s 长按）
        boot_button_.OnLongPress([]() {
            ESP_LOGI(TAG, "Button IO46 long pressed (3s)");
            auto& app = Application::GetInstance();
            app.TriggerButtonLongPress();
        });
        
        ESP_LOGI(TAG, "Button initialized on GPIO%d (pull-up, active low)", BOOT_BUTTON_GPIO);
    }

    void DelayDisplayStartupForPowerStabilize() {
#if GC9A01_LCD_POWER_STABILIZE_DELAY_MS > 0
        gpio_config_t reset_cfg = {
            .pin_bit_mask = (1ULL << GC9A01_SPI1_LCD_GPIO_RST) | (1ULL << GC9A01_SPI2_LCD_GPIO_RST),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&reset_cfg));
        gpio_set_level(GC9A01_SPI1_LCD_GPIO_RST, 0);
        gpio_set_level(GC9A01_SPI2_LCD_GPIO_RST, 0);
        ESP_LOGI(TAG, "Hold LCD reset low for %d ms while power stabilizes",
            GC9A01_LCD_POWER_STABILIZE_DELAY_MS);
        vTaskDelay(pdMS_TO_TICKS(GC9A01_LCD_POWER_STABILIZE_DELAY_MS));
#endif
    }

    void ClearPanelToBlack(esp_lcd_panel_handle_t panel) {
        if (panel == nullptr) {
            return;
        }

        std::vector<uint16_t> buffer(DISPLAY_WIDTH, 0x0000);
        for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
            ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, y, DISPLAY_WIDTH, y + 1, buffer.data()));
        }
    }

    void ClearDisplaysToBlack() {
        ClearPanelToBlack(lcd_panel1);
        ClearPanelToBlack(lcd_panel2);
    }

    void SetDisplaysOn(bool on) {
        if (lcd_panel1 != nullptr) {
            ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd_panel1, on));
        }
        if (lcd_panel2 != nullptr) {
            ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd_panel2, on));
        }
    }

    // GC9A01-SPI1��ʼ��-������ʾС��
    void InitializeSpiEye1() {
        const spi_bus_config_t buscfg = {       
            .mosi_io_num = GC9A01_SPI1_LCD_GPIO_MOSI,
            .miso_io_num = GPIO_NUM_NC,
            .sclk_io_num = GC9A01_SPI1_LCD_GPIO_SCLK,
            .quadwp_io_num = GPIO_NUM_NC,
            .quadhd_io_num = GPIO_NUM_NC,
            .max_transfer_sz = GC9A01_LCD_H_RES * GC9A01_LCD_V_RES * sizeof(uint16_t),
        };
        ESP_ERROR_CHECK(spi_bus_initialize(GC9A01_LCD_SPI1_NUM, &buscfg, SPI_DMA_CH_AUTO));
    }

    // GC9A01-SPI1��ʼ��-������ʾС��
    void InitializeGc9a01DisplayEye1() {
        ESP_LOGI(TAG, "Init GC9A01 display1");

        ESP_LOGI(TAG, "Install panel IO1");
        const esp_lcd_panel_io_spi_config_t io_config = {
            .cs_gpio_num = GC9A01_SPI1_LCD_GPIO_CS,
            .dc_gpio_num = GC9A01_SPI1_LCD_GPIO_DC,
            .spi_mode = 0,
            .pclk_hz = GC9A01_LCD_PIXEL_CLK_HZ,
            .trans_queue_depth = 10,
            .lcd_cmd_bits = GC9A01_LCD_CMD_BITS,
            .lcd_param_bits = GC9A01_LCD_PARAM_BITS,
        };
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)GC9A01_LCD_SPI1_NUM, &io_config, &lcd_io1);

        ESP_LOGI(TAG, "Install LCD1 driver");
        esp_lcd_panel_dev_config_t panel_config = {
            .reset_gpio_num = GC9A01_SPI1_LCD_GPIO_RST,
            .color_space = GC9A01_LCD_COLOR_SPACE,
            .bits_per_pixel = GC9A01_LCD_BITS_PER_PIXEL,
        };
        panel_config.rgb_endian = LCD_RGB_ENDIAN_BGR;
        esp_lcd_new_panel_gc9a01(lcd_io1, &panel_config, &lcd_panel1);
        
        esp_lcd_panel_reset(lcd_panel1);
        esp_lcd_panel_init(lcd_panel1);
        // 0.99寸 128x128 屏幕不需要偏移（硬件已居中）
        esp_lcd_panel_set_gap(lcd_panel1, 0, 0);
        esp_lcd_panel_invert_color(lcd_panel1, true);
        esp_lcd_panel_disp_on_off(lcd_panel1, false);
    }

    // GC9A01-SPI2��ʼ��-������ʾħ��
    void InitializeSpiEye2() {
        const spi_bus_config_t buscfg = {       
            .mosi_io_num = GC9A01_SPI2_LCD_GPIO_MOSI,
            .miso_io_num = GPIO_NUM_NC,
            .sclk_io_num = GC9A01_SPI2_LCD_GPIO_SCLK,
            .quadwp_io_num = GPIO_NUM_NC,
            .quadhd_io_num = GPIO_NUM_NC,
            .max_transfer_sz = GC9A01_LCD_H_RES * GC9A01_LCD_V_RES * sizeof(uint16_t),
        };
        ESP_ERROR_CHECK(spi_bus_initialize(GC9A01_LCD_SPI2_NUM, &buscfg, SPI_DMA_CH_AUTO));
    }

    // GC9A01-SPI2��ʼ��-������ʾħ��
    void InitializeGc9a01DisplayEye2() {
        ESP_LOGI(TAG, "Init GC9A01 display2");

        ESP_LOGI(TAG, "Install panel IO2");
        const esp_lcd_panel_io_spi_config_t io_config = {
            .cs_gpio_num = GC9A01_SPI2_LCD_GPIO_CS,
            .dc_gpio_num = GC9A01_SPI2_LCD_GPIO_DC,
            .spi_mode = 0,
            .pclk_hz = GC9A01_LCD_PIXEL_CLK_HZ,
            .trans_queue_depth = 10,
            .lcd_cmd_bits = GC9A01_LCD_CMD_BITS,
            .lcd_param_bits = GC9A01_LCD_PARAM_BITS,
        };
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)GC9A01_LCD_SPI2_NUM, &io_config, &lcd_io2);

        ESP_LOGI(TAG, "Install LCD2 driver");
        esp_lcd_panel_dev_config_t panel_config = {
            .reset_gpio_num = GC9A01_SPI2_LCD_GPIO_RST,
            .color_space = GC9A01_LCD_COLOR_SPACE,
            .bits_per_pixel = GC9A01_LCD_BITS_PER_PIXEL
        };
        panel_config.rgb_endian = LCD_RGB_ENDIAN_BGR;
        esp_lcd_new_panel_gc9a01(lcd_io2, &panel_config, &lcd_panel2);
        esp_lcd_panel_reset(lcd_panel2);
        esp_lcd_panel_init(lcd_panel2);
        // 0.99寸 128x128 屏幕不需要偏移（硬件已居中）
        esp_lcd_panel_set_gap(lcd_panel2, 0, 0);
        esp_lcd_panel_invert_color(lcd_panel2, true);
        // 水平镜像，实现双眼对称显示（左眼正常，右眼镜像）
        esp_lcd_panel_mirror(lcd_panel2, true, false);
        esp_lcd_panel_disp_on_off(lcd_panel2, false);
    }

    // 初始化双屏
    void InitializeDualScreenEye(){
        InitializeSpiEye1();
        InitializeGc9a01DisplayEye1();

        if (CameraOverlapsLcd2Pins()) {
            ESP_LOGW(TAG, "LCD2 pins overlap with camera DVP pins; initialize LCD1 only");
            ClearPanelToBlack(lcd_panel1);
            display_ = new SpiLcdDisplay(
                lcd_io1, lcd_panel1,
                DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
                DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY
            );
            vTaskDelay(pdMS_TO_TICKS(GC9A01_LCD_FIRST_FRAME_DELAY_MS));
            SetDisplaysOn(true);
            return;
        }

        InitializeSpiEye2();
        InitializeGc9a01DisplayEye2();
        ClearDisplaysToBlack();

        // 创建双眼 GIF 显示对象（自动初始化 GIF 表情和全屏显示）
        display_ = new DualEyeDisplay(
            lcd_io1, lcd_panel1,
            lcd_io2, lcd_panel2,
            DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY
        );
        vTaskDelay(pdMS_TO_TICKS(GC9A01_LCD_FIRST_FRAME_DELAY_MS));
        SetDisplaysOn(true);
    }

    void InitializeTouchButton() {
        if (IsCameraPin(GPIO_NUM_13) || IsCameraPin(GPIO_NUM_14)) {
            ESP_LOGW(TAG, "Skip touch buttons because their GPIOs overlap with camera DVP pins");
            return;
        }

        ESP_LOGI(TAG, "InitializeTouchButton called");
        if (!touch_button_) {
            ESP_LOGI(TAG, "Creating TouchButton instance");
            touch_button_ = std::make_unique<TouchButton>();
            ESP_LOGI(TAG, "TouchButton created, starting monitor task");
            // �������������ݼ��
            // TouchButton::StartTouchPadMonitor(1000);
            ESP_LOGI(TAG, "Monitor task start requested");
        } else {
            ESP_LOGI(TAG, "TouchButton already exists");
        }
    }

    void InitializeCamera() {
        static esp_cam_ctlr_dvp_pin_config_t dvp_pin_config = {
            .data_width = CAM_CTLR_DATA_WIDTH_8,
            .data_io = {
                [0] = CAMERA_PIN_D0,
                [1] = CAMERA_PIN_D1,
                [2] = CAMERA_PIN_D2,
                [3] = CAMERA_PIN_D3,
                [4] = CAMERA_PIN_D4,
                [5] = CAMERA_PIN_D5,
                [6] = CAMERA_PIN_D6,
                [7] = CAMERA_PIN_D7,
            },
            .vsync_io = CAMERA_PIN_VSYNC,
            .de_io = CAMERA_PIN_HREF,
            .pclk_io = CAMERA_PIN_PCLK,
            .xclk_io = CAMERA_PIN_XCLK,
        };

        esp_video_init_sccb_config_t sccb_config = {
            .init_sccb = false,
            .i2c_handle = i2c_bus_,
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

        camera_ = new Esp32Camera(video_config);
        ESP_LOGI(TAG, "Camera initialized");
    }

    void InitializeNfc() {
        nfc_ = new Pn532Nfc(i2c_bus_, NFC_I2C_ADDR, NFC_RESET_PIN);
        if (!nfc_->Initialize()) {
            ESP_LOGW(TAG, "NFC is not ready; tools will retry when called");
        }
    }

    cJSON* CreateNfcFirmwareJson() {
        cJSON* root = cJSON_CreateObject();
        if (nfc_ == nullptr || !nfc_->Initialize()) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "PN532 not detected");
            return root;
        }

        uint32_t version = 0;
        if (!nfc_->GetFirmwareVersion(version)) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "Failed to read PN532 firmware");
            return root;
        }

        cJSON_AddBoolToObject(root, "ready", true);
        cJSON_AddStringToObject(root, "chip", "PN532");
        cJSON_AddNumberToObject(root, "ic", (version >> 24) & 0xFF);
        cJSON_AddNumberToObject(root, "version", (version >> 16) & 0xFF);
        cJSON_AddNumberToObject(root, "revision", (version >> 8) & 0xFF);
        cJSON_AddNumberToObject(root, "support", version & 0xFF);
        return root;
    }

    cJSON* CreateNfcTagJson(int timeout_ms) {
        cJSON* root = cJSON_CreateObject();
        if (nfc_ == nullptr || !nfc_->Initialize()) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "PN532 not detected");
            return root;
        }

        Pn532Nfc::TagInfo tag;
        if (!nfc_->ReadPassiveTargetUid(tag, timeout_ms)) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "Failed to scan NFC tag");
            return root;
        }

        cJSON_AddBoolToObject(root, "ready", true);
        cJSON_AddBoolToObject(root, "present", tag.present);
        if (!tag.present) {
            return root;
        }

        cJSON_AddStringToObject(root, "uid", BytesToHex(tag.uid).c_str());
        cJSON_AddNumberToObject(root, "uid_length", tag.uid.size());
        cJSON_AddNumberToObject(root, "atqa", tag.atqa);
        cJSON_AddNumberToObject(root, "sak", tag.sak);

        cJSON* uid_bytes = cJSON_CreateArray();
        for (uint8_t byte : tag.uid) {
            cJSON_AddItemToArray(uid_bytes, cJSON_CreateNumber(byte));
        }
        cJSON_AddItemToObject(root, "uid_bytes", uid_bytes);
        return root;
    }

    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();

        mcp_server.AddTool("self.nfc.get_firmware",
            "Get PN532 NFC reader firmware information.",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                return CreateNfcFirmwareJson();
            });

        mcp_server.AddTool("self.nfc.read_uid",
            "Scan an ISO14443A NFC card and return its UID.",
            PropertyList({
                Property("timeout_ms", kPropertyTypeInteger, 1000, 100, 5000)
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                int timeout_ms = properties["timeout_ms"].value<int>();
                return CreateNfcTagJson(timeout_ms);
            });
    }

public:
    DoitAiEyeVisionBoard() : DualNetworkBoard(ML307_TX_PIN, ML307_RX_PIN, GPIO_NUM_NC, 0),  // 默认使用 WiFi 模式 (0=WiFi, 1=4G)
        boot_button_(BOOT_BUTTON_GPIO, false, 3000) {  // GPIO46, 上拉(active_low=false), 长按3秒

        // 修复 IO6/IO7 上电默认 JTAG 功能导致的 I2S 信号冲突
        gpio_reset_pin(AUDIO_I2S_GPIO_DOUT);
        gpio_reset_pin(AUDIO_I2S_GPIO_WS);

        // Initialize I2C bus first (required for ES8311)
        InitializeI2c();
        InitializeNfc();
        InitializeButtons();
        InitializeBatteryMonitor();
        InitializeHibernationTimer();
        lcd_mutex_init();
        DelayDisplayStartupForPowerStabilize();
        InitializeDualScreenEye();
        InitializeCamera();
        // ESP_LOGW(TAG, "Dual screen initialization disabled due to pin conflict with Audio");
        
        if (display_ == nullptr) {
            display_ = new NoDisplay();
        }

        InitializeTouchButton();
        InitializeTools();
        ESP_LOGI(TAG, "Board initialization completed");
    }

    virtual AudioCodec* GetAudioCodec() override {
        static Es8311AudioCodec audio_codec(
            i2c_bus_, 
            I2C_NUM_0, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR, 
            true,   // use_mclk = true
            false); // pa_inverted = false (NS4150B 高电平有效)
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual Backlight* GetBacklight() override {
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
            return &backlight;
        }
        return nullptr;
    }

    virtual Camera* GetCamera() override {
        return camera_;
    }
};

DECLARE_BOARD(DoitAiEyeVisionBoard);
