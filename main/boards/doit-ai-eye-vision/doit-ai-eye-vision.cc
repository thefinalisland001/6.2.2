#include "dual_network_board.h"
#include "audio/codecs/es8311_audio_codec.h"
#include "display/dual_eye_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "esp_lcd_st7735p_boe.h"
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

class Mfrc522Nfc {
public:
    struct TagInfo {
        bool present = false;
        uint16_t atqa = 0;
        uint8_t sak = 0;
        std::vector<uint8_t> uid;
    };

    Mfrc522Nfc(i2c_master_bus_handle_t i2c_bus, uint8_t addr, gpio_num_t reset_pin)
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
        if (!SoftReset()) {
            ESP_LOGW(TAG, "MFRC522 soft reset failed on I2C address 0x%02X", NFC_I2C_ADDR);
            return false;
        }

        WriteRegister(kTModeReg, 0x80);
        WriteRegister(kTPrescalerReg, 0xA9);
        WriteRegister(kTReloadRegH, 0x03);
        WriteRegister(kTReloadRegL, 0xE8);
        WriteRegister(kTxASKReg, 0x40);
        WriteRegister(kModeReg, 0x3D);
        WriteRegister(kRFCfgReg, 0x70);
        AntennaOn();

        uint8_t version = 0;
        if (!ReadFirmwareVersion(version)) {
            ESP_LOGW(TAG, "MFRC522 not detected on I2C address 0x%02X", NFC_I2C_ADDR);
            return false;
        }
        if (version == 0x00 || version == 0xFF) {
            ESP_LOGW(TAG, "MFRC522 VersionReg returned invalid value 0x%02X", version);
            return false;
        }

        firmware_version_ = version;
        initialized_ = true;
        ESP_LOGI(TAG, "MFRC522 initialized, VersionReg=0x%02X", firmware_version_);
        return true;
    }

    bool IsReady() const {
        return initialized_;
    }

    bool GetFirmwareVersion(uint8_t& version) {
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

        const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
        do {
            uint16_t atqa = 0;
            auto status = RequestA(atqa);
            if (status == PiccStatus::kOk) {
                tag.atqa = atqa;
                return Select(tag);
            }
            if (status == PiccStatus::kError) {
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(25));
        } while (esp_timer_get_time() < deadline);
        return true;
    }

private:
    enum class PiccStatus {
        kOk,
        kTimeout,
        kError,
    };

    static constexpr uint8_t kCommandIdle = 0x00;
    static constexpr uint8_t kCommandCalcCRC = 0x03;
    static constexpr uint8_t kCommandTransceive = 0x0C;
    static constexpr uint8_t kCommandSoftReset = 0x0F;

    static constexpr uint8_t kCommandReg = 0x01;
    static constexpr uint8_t kComIrqReg = 0x04;
    static constexpr uint8_t kDivIrqReg = 0x05;
    static constexpr uint8_t kErrorReg = 0x06;
    static constexpr uint8_t kFIFODataReg = 0x09;
    static constexpr uint8_t kFIFOLevelReg = 0x0A;
    static constexpr uint8_t kControlReg = 0x0C;
    static constexpr uint8_t kBitFramingReg = 0x0D;
    static constexpr uint8_t kModeReg = 0x11;
    static constexpr uint8_t kTxControlReg = 0x14;
    static constexpr uint8_t kTxASKReg = 0x15;
    static constexpr uint8_t kRFCfgReg = 0x26;
    static constexpr uint8_t kTModeReg = 0x2A;
    static constexpr uint8_t kTPrescalerReg = 0x2B;
    static constexpr uint8_t kTReloadRegH = 0x2C;
    static constexpr uint8_t kTReloadRegL = 0x2D;
    static constexpr uint8_t kVersionReg = 0x37;
    static constexpr uint8_t kCRCResultRegH = 0x21;
    static constexpr uint8_t kCRCResultRegL = 0x22;

    static constexpr uint8_t kPiccCmdREQA = 0x26;
    static constexpr uint8_t kPiccCmdSELCL1 = 0x93;
    static constexpr uint8_t kPiccCmdSELCL2 = 0x95;
    static constexpr uint8_t kPiccCmdSELCL3 = 0x97;
    static constexpr uint8_t kPiccCmdCT = 0x88;

    i2c_master_dev_handle_t i2c_device_ = nullptr;
    gpio_num_t reset_pin_ = GPIO_NUM_NC;
    bool initialized_ = false;
    uint8_t firmware_version_ = 0;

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

    bool WriteRegister(uint8_t reg, uint8_t value) {
        const uint8_t data[] = {
            static_cast<uint8_t>(reg & 0x3F),
            value,
        };
        esp_err_t err = i2c_master_transmit(i2c_device_, data, sizeof(data), 100);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "MFRC522 write reg 0x%02X failed: %s", reg, esp_err_to_name(err));
            return false;
        }
        return true;
    }

    bool WriteRegister(uint8_t reg, const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            if (!WriteRegister(reg, data[i])) {
                return false;
            }
        }
        return true;
    }

    bool ReadRegister(uint8_t reg, uint8_t& value) {
        uint8_t addr = static_cast<uint8_t>(reg & 0x3F);
        esp_err_t err = i2c_master_transmit_receive(i2c_device_, &addr, sizeof(addr), &value, sizeof(value), 100);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "MFRC522 read reg 0x%02X failed: %s", reg, esp_err_to_name(err));
            return false;
        }
        return true;
    }

    bool ReadRegister(uint8_t reg, uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            if (!ReadRegister(reg, data[i])) {
                return false;
            }
        }
        return true;
    }

    bool SetBitMask(uint8_t reg, uint8_t mask) {
        uint8_t value = 0;
        if (!ReadRegister(reg, value)) {
            return false;
        }
        return WriteRegister(reg, value | mask);
    }

    bool ClearBitMask(uint8_t reg, uint8_t mask) {
        uint8_t value = 0;
        if (!ReadRegister(reg, value)) {
            return false;
        }
        return WriteRegister(reg, value & ~mask);
    }

    bool SoftReset() {
        if (!WriteRegister(kCommandReg, kCommandSoftReset)) {
            return false;
        }

        const int64_t deadline = esp_timer_get_time() + 100 * 1000;
        uint8_t command = 0;
        do {
            vTaskDelay(pdMS_TO_TICKS(5));
            if (!ReadRegister(kCommandReg, command)) {
                return false;
            }
            if ((command & (1 << 4)) == 0) {
                return true;
            }
        } while (esp_timer_get_time() < deadline);
        return false;
    }

    bool AntennaOn() {
        return SetBitMask(kTxControlReg, 0x03);
    }

    bool ReadFirmwareVersion(uint8_t& version) {
        return ReadRegister(kVersionReg, version);
    }

    bool CalculateCrc(const uint8_t* data, size_t len, uint8_t result[2]) {
        if (!WriteRegister(kCommandReg, kCommandIdle) ||
            !WriteRegister(kDivIrqReg, 0x04) ||
            !SetBitMask(kFIFOLevelReg, 0x80) ||
            !WriteRegister(kFIFODataReg, data, len) ||
            !WriteRegister(kCommandReg, kCommandCalcCRC)) {
            return false;
        }

        const int64_t deadline = esp_timer_get_time() + 90 * 1000;
        uint8_t irq = 0;
        do {
            if (!ReadRegister(kDivIrqReg, irq)) {
                return false;
            }
            if (irq & 0x04) {
                WriteRegister(kCommandReg, kCommandIdle);
                return ReadRegister(kCRCResultRegL, result[0]) &&
                       ReadRegister(kCRCResultRegH, result[1]);
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        } while (esp_timer_get_time() < deadline);

        WriteRegister(kCommandReg, kCommandIdle);
        return false;
    }

    PiccStatus CommunicateWithPicc(uint8_t command, uint8_t wait_irq, const uint8_t* send_data,
                                   size_t send_len, std::vector<uint8_t>& back_data,
                                   uint8_t& valid_bits, int timeout_ms = 50) {
        if (!WriteRegister(kCommandReg, kCommandIdle) ||
            !WriteRegister(kComIrqReg, 0x7F) ||
            !SetBitMask(kFIFOLevelReg, 0x80) ||
            !WriteRegister(kFIFODataReg, send_data, send_len) ||
            !WriteRegister(kBitFramingReg, valid_bits) ||
            !WriteRegister(kCommandReg, command)) {
            return PiccStatus::kError;
        }

        if (command == kCommandTransceive && !SetBitMask(kBitFramingReg, 0x80)) {
            return PiccStatus::kError;
        }

        const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000;
        uint8_t irq = 0;
        bool completed = false;
        do {
            if (!ReadRegister(kComIrqReg, irq)) {
                ClearBitMask(kBitFramingReg, 0x80);
                return PiccStatus::kError;
            }
            if (irq & wait_irq) {
                completed = true;
                break;
            }
            if (irq & 0x01) {
                ClearBitMask(kBitFramingReg, 0x80);
                return PiccStatus::kTimeout;
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        } while (esp_timer_get_time() < deadline);

        ClearBitMask(kBitFramingReg, 0x80);
        if (!completed) {
            return PiccStatus::kTimeout;
        }

        uint8_t error = 0;
        if (!ReadRegister(kErrorReg, error)) {
            return PiccStatus::kError;
        }
        if (error & 0x13) {
            return PiccStatus::kError;
        }

        uint8_t fifo_level = 0;
        uint8_t control = 0;
        if (!ReadRegister(kFIFOLevelReg, fifo_level) || !ReadRegister(kControlReg, control)) {
            return PiccStatus::kError;
        }

        valid_bits = control & 0x07;
        back_data.assign(fifo_level, 0);
        if (!back_data.empty() && !ReadRegister(kFIFODataReg, back_data.data(), back_data.size())) {
            back_data.clear();
            return PiccStatus::kError;
        }
        return PiccStatus::kOk;
    }

    PiccStatus Transceive(const uint8_t* send_data, size_t send_len, std::vector<uint8_t>& back_data,
                          uint8_t& valid_bits, int timeout_ms = 50) {
        return CommunicateWithPicc(kCommandTransceive, 0x30, send_data, send_len,
                                   back_data, valid_bits, timeout_ms);
    }

    PiccStatus RequestA(uint16_t& atqa) {
        std::vector<uint8_t> response;
        const uint8_t request[] = {kPiccCmdREQA};
        uint8_t valid_bits = 7;
        auto status = Transceive(request, sizeof(request), response, valid_bits, 50);
        if (status != PiccStatus::kOk) {
            return status;
        }
        if (response.size() != 2 || valid_bits != 0) {
            return PiccStatus::kError;
        }
        atqa = (static_cast<uint16_t>(response[0]) << 8) | response[1];
        return PiccStatus::kOk;
    }

    bool Select(TagInfo& tag) {
        static const uint8_t cascade_levels[] = {
            kPiccCmdSELCL1,
            kPiccCmdSELCL2,
            kPiccCmdSELCL3,
        };

        tag.uid.clear();
        for (uint8_t sel : cascade_levels) {
            const uint8_t anticollision[] = {sel, 0x20};
            std::vector<uint8_t> response;
            uint8_t valid_bits = 0;
            auto status = Transceive(anticollision, sizeof(anticollision), response, valid_bits, 50);
            if (status != PiccStatus::kOk || response.size() != 5 || valid_bits != 0) {
                return false;
            }

            uint8_t bcc = response[0] ^ response[1] ^ response[2] ^ response[3];
            if (bcc != response[4]) {
                ESP_LOGW(TAG, "MFRC522 anticollision BCC mismatch");
                return false;
            }

            const bool cascade_tag = response[0] == kPiccCmdCT;
            if (cascade_tag) {
                tag.uid.insert(tag.uid.end(), response.begin() + 1, response.begin() + 4);
            } else {
                tag.uid.insert(tag.uid.end(), response.begin(), response.begin() + 4);
            }

            uint8_t select_frame[9] = {
                sel,
                0x70,
                response[0],
                response[1],
                response[2],
                response[3],
                response[4],
                0x00,
                0x00,
            };
            if (!CalculateCrc(select_frame, 7, select_frame + 7)) {
                return false;
            }

            response.clear();
            valid_bits = 0;
            status = Transceive(select_frame, sizeof(select_frame), response, valid_bits, 50);
            if (status != PiccStatus::kOk || response.size() != 1 || valid_bits != 0) {
                return false;
            }

            tag.sak = response[0];
            if ((tag.sak & 0x04) == 0) {
                tag.present = true;
                return true;
            }
        }

        return false;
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
    Mfrc522Nfc* nfc_ = nullptr;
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

    std::unique_ptr<Button> touch_button_;
    esp_timer_handle_t touch_restore_timer_ = nullptr;

    esp_lcd_panel_io_handle_t lcd_io1_ = nullptr;
    esp_lcd_panel_handle_t lcd_panel1_ = nullptr;
    esp_lcd_panel_io_handle_t lcd_io2_ = nullptr;
    esp_lcd_panel_handle_t lcd_panel2_ = nullptr;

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

    bool LcdPinsOverlapCameraPins() const {
        const gpio_num_t lcd_pins[] = {
            ST7735_LCD_GPIO_SCLK,
            ST7735_LCD_GPIO_MOSI,
            ST7735_LCD_GPIO_RST,
            ST7735_LCD_GPIO_DC,
            ST7735_LCD_GPIO_CS1,
            ST7735_LCD_GPIO_CS2,
        };
        for (gpio_num_t lcd_pin : lcd_pins) {
            if (IsCameraPin(lcd_pin)) {
                return true;
            }
        }
        return false;
    }

    void InitializeI2c() {
        // Initialize shared I2C bus for ES8311, camera SCCB and MFRC522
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

    void InitializePowerHold() {
        if (POWER_HOLD_GPIO == GPIO_NUM_NC) {
            return;
        }

        gpio_config_t power_hold_cfg = {
            .pin_bit_mask = (1ULL << POWER_HOLD_GPIO),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_ERROR_CHECK(gpio_config(&power_hold_cfg));
        gpio_set_level(POWER_HOLD_GPIO, 1);
        ESP_LOGI(TAG, "Power hold enabled on GPIO%d", POWER_HOLD_GPIO);
    }

    void InitializeButtons() {
        // IO46: pull-up, active-low. Single click talks, long press enters config mode.
        boot_button_.OnClick([]() {
            ESP_LOGI(TAG, "Button IO46 clicked (single click)");
            auto& app = Application::GetInstance();
            app.TriggerButtonClick();
        });

        boot_button_.OnLongPress([]() {
            ESP_LOGI(TAG, "Button IO46 long pressed (3s)");
            auto& app = Application::GetInstance();
            app.TriggerButtonLongPress();
        });

        ESP_LOGI(TAG, "Button initialized on GPIO%d (pull-up, active low)", BOOT_BUTTON_GPIO);
    }

    void DelayDisplayStartupForPowerStabilize() {
#if ST7735_LCD_POWER_STABILIZE_DELAY_MS > 0
        if (ST7735_LCD_GPIO_RST != GPIO_NUM_NC) {
            gpio_config_t reset_cfg = {
                .pin_bit_mask = (1ULL << ST7735_LCD_GPIO_RST),
                .mode = GPIO_MODE_OUTPUT,
                .pull_up_en = GPIO_PULLUP_DISABLE,
                .pull_down_en = GPIO_PULLDOWN_DISABLE,
                .intr_type = GPIO_INTR_DISABLE,
            };
            ESP_ERROR_CHECK(gpio_config(&reset_cfg));
            gpio_set_level(ST7735_LCD_GPIO_RST, 0);
            ESP_LOGI(TAG, "Hold ST7735 LCD reset GPIO%d low for %d ms while power stabilizes",
                ST7735_LCD_GPIO_RST, ST7735_LCD_POWER_STABILIZE_DELAY_MS);
            vTaskDelay(pdMS_TO_TICKS(ST7735_LCD_POWER_STABILIZE_DELAY_MS));
            gpio_set_level(ST7735_LCD_GPIO_RST, 1);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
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
        ClearPanelToBlack(lcd_panel1_);
        ClearPanelToBlack(lcd_panel2_);
    }

    void SetPanelOn(esp_lcd_panel_handle_t panel, bool on) {
        if (panel == nullptr) {
            return;
        }

        esp_err_t err = esp_lcd_panel_disp_on_off(panel, on);
        if (err == ESP_ERR_NOT_SUPPORTED) {
            ESP_LOGW(TAG, "Panel does not support disp_on_off; assuming ON");
            return;
        }
        ESP_ERROR_CHECK(err);
    }

    void SetDisplaysOn(bool on) {
        SetPanelOn(lcd_panel1_, on);
        SetPanelOn(lcd_panel2_, on);
    }

    void InitializeSpiDisplay(spi_host_device_t host, gpio_num_t sclk, gpio_num_t mosi) {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = mosi;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = sclk;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(host, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeSt7735Panel(spi_host_device_t host, gpio_num_t dc, gpio_num_t cs, bool mirror_x,
                               esp_lcd_panel_io_handle_t* lcd_io,
                               esp_lcd_panel_handle_t* lcd_panel) {
        if (cs == GPIO_NUM_0) {
            ESP_LOGW(TAG, "LCD CS is GPIO0 — a strapping pin. If pulled LOW at reset, ESP32-S3 enters download mode.");
        }
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = cs;
        io_config.dc_gpio_num = dc;
        io_config.spi_mode = ST7735_LCD_SPI_MODE;
        io_config.pclk_hz = ST7735_LCD_PIXEL_CLK_HZ;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = ST7735_LCD_CMD_BITS;
        io_config.lcd_param_bits = ST7735_LCD_PARAM_BITS;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)host, &io_config, lcd_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.rgb_ele_order = ST7735_LCD_RGB_ORDER;
        panel_config.bits_per_pixel = ST7735_LCD_BITS_PER_PIXEL;
        panel_config.data_endian = ST7735_LCD_DATA_ENDIAN;

        // ESP-IDF's ST7789 panel driver is also used by the existing boards for ST7735 SPI panels.
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(*lcd_io, &panel_config, lcd_panel));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(*lcd_panel));
        ESP_ERROR_CHECK(esp_lcd_panel_st7735p_boe_init(*lcd_io));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(*lcd_panel, DISPLAY_INVERT_COLOR));
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(*lcd_panel, DISPLAY_SWAP_XY));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(*lcd_panel, mirror_x, DISPLAY_MIRROR_Y));
        SetPanelOn(*lcd_panel, false);
    }

    void InitializeDualSt7735ScreenEye() {
        if (LcdPinsOverlapCameraPins()) {
            ESP_LOGW(TAG, "LCD pins overlap with camera DVP pins; initializing dual LCD as requested");
        }

        InitializeSpiDisplay(ST7735_LCD_SPI_NUM, ST7735_LCD_GPIO_SCLK, ST7735_LCD_GPIO_MOSI);
        InitializeSt7735Panel(ST7735_LCD_SPI_NUM, ST7735_LCD_GPIO_DC, ST7735_LCD_GPIO_CS1,
                              DISPLAY_MIRROR_X, &lcd_io1_, &lcd_panel1_);

        InitializeSt7735Panel(ST7735_LCD_SPI_NUM, ST7735_LCD_GPIO_DC, ST7735_LCD_GPIO_CS2,
                              !DISPLAY_MIRROR_X, &lcd_io2_, &lcd_panel2_);

        ClearDisplaysToBlack();

        display_ = new DualEyeDisplay(
            lcd_io1_, lcd_panel1_,
            lcd_io2_, lcd_panel2_,
            DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY
        );
        vTaskDelay(pdMS_TO_TICKS(ST7735_LCD_FIRST_FRAME_DELAY_MS));
        SetDisplaysOn(true);
    }

    void StartTouchRestoreTimer() {
        if (touch_restore_timer_ == nullptr) {
            return;
        }

        esp_timer_stop(touch_restore_timer_);
        esp_timer_start_once(touch_restore_timer_, 5 * 1000 * 1000);
    }

    void InitializeTouchRestoreTimer() {
        if (touch_restore_timer_ != nullptr) {
            return;
        }

        esp_timer_create_args_t timer_args = {
            .callback = [](void* arg) {
                Application::GetInstance().TriggerEmotionRestore();
            },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "touch_restore",
            .skip_unhandled_events = true,
        };
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, &touch_restore_timer_));
    }

    void InitializeTouchButton() {
        if (TOUCH_BUTTON_GPIO == GPIO_NUM_NC) {
            return;
        }
        if (IsCameraPin(TOUCH_BUTTON_GPIO)) {
            ESP_LOGW(TAG, "Skip touch button because GPIO%d overlaps with camera DVP pins", TOUCH_BUTTON_GPIO);
            return;
        }

        InitializeTouchRestoreTimer();
        if (!touch_button_) {
            touch_button_ = std::make_unique<Button>(
                TOUCH_BUTTON_GPIO,
                TOUCH_BUTTON_ACTIVE_HIGH,
                TOUCH_BUTTON_LONG_PRESS_MS);

            touch_button_->OnClick([this]() {
                auto& app = Application::GetInstance();
                app.Schedule([this, &app]() {
                    app.SetFunnyEmotion();
                    StartTouchRestoreTimer();
                });
            });

            touch_button_->OnLongPress([this]() {
                auto& app = Application::GetInstance();
                app.Schedule([this, &app]() {
                    app.SetHappyEmotion();
                    StartTouchRestoreTimer();
                });
            });

            ESP_LOGI(TAG, "Touch button initialized on GPIO%d (active %s)",
                TOUCH_BUTTON_GPIO, TOUCH_BUTTON_ACTIVE_HIGH ? "high" : "low");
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
        nfc_ = new Mfrc522Nfc(i2c_bus_, NFC_I2C_ADDR, NFC_RESET_PIN);
        if (!nfc_->Initialize()) {
            ESP_LOGW(TAG, "NFC is not ready; tools will retry when called");
        }
    }

    cJSON* CreateNfcFirmwareJson() {
        cJSON* root = cJSON_CreateObject();
        if (nfc_ == nullptr || !nfc_->Initialize()) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "MFRC522 not detected");
            return root;
        }

        uint8_t version = 0;
        if (!nfc_->GetFirmwareVersion(version)) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "Failed to read MFRC522 version");
            return root;
        }

        cJSON_AddBoolToObject(root, "ready", true);
        cJSON_AddStringToObject(root, "chip", "MFRC522");
        cJSON_AddNumberToObject(root, "raw_version", version);
        cJSON_AddNumberToObject(root, "ic", (version >> 4) & 0x0F);
        cJSON_AddNumberToObject(root, "version", version & 0x0F);
        return root;
    }

    cJSON* CreateNfcTagJson(int timeout_ms) {
        cJSON* root = cJSON_CreateObject();
        if (nfc_ == nullptr || !nfc_->Initialize()) {
            cJSON_AddBoolToObject(root, "ready", false);
            cJSON_AddStringToObject(root, "error", "MFRC522 not detected");
            return root;
        }

        Mfrc522Nfc::TagInfo tag;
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
            "Get MFRC522 NFC reader version information.",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                return CreateNfcFirmwareJson();
            });

        mcp_server.AddTool("self.nfc.read_uid",
            "Scan an ISO14443A NFC card with MFRC522 and return its UID.",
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
        boot_button_(BOOT_BUTTON_GPIO, false, POWER_BUTTON_LONG_PRESS_MS) {

        // 修复 IO6/IO7 上电默认 JTAG 功能导致的 I2S 信号冲突
        gpio_reset_pin(AUDIO_I2S_GPIO_DOUT);
        gpio_reset_pin(AUDIO_I2S_GPIO_WS);

        InitializePowerHold();

        // Initialize I2C bus first (required for ES8311)
        InitializeI2c();
        InitializeNfc();
        InitializeButtons();
        InitializeBatteryMonitor();
        InitializeHibernationTimer();
        DelayDisplayStartupForPowerStabilize();
        InitializeDualSt7735ScreenEye();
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
