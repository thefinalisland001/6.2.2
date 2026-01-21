#include "dual_network_board.h"
#include "audio/codecs/es8311_audio_codec.h"
#include "display/dual_eye_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "boards/common/touch_button.h"
#include "boards/common/adc_battery_monitor.h"

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/spi_common.h>
#include <driver/i2c_master.h>
#include <esp_lcd_gc9a01.h>
#include <font_emoji.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

#define TAG "DoitAiEyeVision"

// TODO: ��Ҫ��������
// LV_FONT_DECLARE(font_puhui_20_4);
// LV_FONT_DECLARE(font_awesome_20_4);

class DoitAiEyeVisionBoard : public DualNetworkBoard {
private:
    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    Button boot_button_;
    Display* display_ = nullptr;
    AdcBatteryMonitor* battery_monitor_ = nullptr;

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

    void InitializeBatteryMonitor() {
        // Initialize battery ADC monitor (IO9 = ADC1_CHANNEL_8)
        // Using 1:1 voltage divider (both resistors same value based on schematic with GS8331-TR op-amp buffer)
        battery_monitor_ = new AdcBatteryMonitor(BATTERY_ADC_UNIT, BATTERY_ADC_CHANNEL, 100000, 100000, GPIO_NUM_NC);
        ESP_LOGI(TAG, "Battery monitor initialized on GPIO%d", BATTERY_ADC_PIN);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnClick)");
            auto& app = Application::GetInstance();
            app.ToggleChatState();
        });
        boot_button_.OnMultipleClick([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnMultipleClick, 3 times)");
            auto& wifi_board = static_cast<WifiBoard&>(GetCurrentBoard());
            wifi_board.EnterWifiConfigMode();
        }, 3);
        boot_button_.OnDoubleClick([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnDoubleClick)");
            SwitchNetworkType();
        });
        boot_button_.OnLongPress([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnLongPress)");
            auto& app = Application::GetInstance();
            app.OnLongPress();
        });
        
        ESP_LOGI(TAG, "Button initialized on GPIO%d", BOOT_BUTTON_GPIO);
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
        esp_lcd_panel_disp_on_off(lcd_panel1, true);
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
        esp_lcd_panel_disp_on_off(lcd_panel2, true);
    }

    // 初始化双屏
    void InitializeDualScreenEye(){
        InitializeSpiEye1();
        InitializeSpiEye2();
        InitializeGc9a01DisplayEye1();
        InitializeGc9a01DisplayEye2();

        // 创建双眼 GIF 显示对象（自动初始化 GIF 表情和全屏显示）
        display_ = new DualEyeDisplay(
            lcd_io1, lcd_panel1,
            lcd_io2, lcd_panel2,
            DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY
        );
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
        boot_button_(BOOT_BUTTON_GPIO) {

        // Initialize I2C bus first (required for ES8311)
        InitializeI2c();
        InitializeButtons();
        InitializeBatteryMonitor();
        lcd_mutex_init();
        InitializeDualScreenEye();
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

