#include "dual_network_board.h"
#include "audio/codecs/es8311_audio_codec.h"
#include "display/dual_eye_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "boards/common/touch_button.h"
#include <adc_battery_estimation.h>
#include "assets/lang_config.h"

#include <esp_log.h>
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

#define TAG "DoitAiEyeVision"


class DoitAiEyeVisionBoard : public DualNetworkBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_;
    Display* display_ = nullptr;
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

    void InitializeI2c() {
        // Initialize I2C bus for ES8311 audio codec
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
        ESP_LOGI(TAG, "I2C bus initialized for ES8311");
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
        InitializeSpiEye2();
        InitializeGc9a01DisplayEye1();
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

public:
    DoitAiEyeVisionBoard() : DualNetworkBoard(ML307_TX_PIN, ML307_RX_PIN, GPIO_NUM_NC, 0),  // 默认使用 WiFi 模式 (0=WiFi, 1=4G)
        boot_button_(BOOT_BUTTON_GPIO, false, 3000) {  // GPIO46, 上拉(active_low=false), 长按3秒

        // 修复 IO6/IO7 上电默认 JTAG 功能导致的 I2S 信号冲突
        gpio_reset_pin(AUDIO_I2S_GPIO_DOUT);
        gpio_reset_pin(AUDIO_I2S_GPIO_WS);

        // Initialize I2C bus first (required for ES8311)
        InitializeI2c();
        InitializeButtons();
        InitializeBatteryMonitor();
        InitializeHibernationTimer();
        lcd_mutex_init();
        DelayDisplayStartupForPowerStabilize();
        InitializeDualScreenEye();
        // ESP_LOGW(TAG, "Dual screen initialization disabled due to pin conflict with Audio");
        
        if (display_ == nullptr) {
            display_ = new NoDisplay();
        }

        InitializeTouchButton();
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
};

DECLARE_BOARD(DoitAiEyeVisionBoard);
