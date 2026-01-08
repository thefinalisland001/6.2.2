#include "dual_network_board.h"
// TODO: 需要实现或移植 VbAduioCodec (vb6824_audio_codec)
// 暂时使用 NoAudioCodec 作为替代
#include "audio/codecs/no_audio_codec.h"
#include "display/lcd_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "boards/common/esp32_camera.h"
#include "boards/common/touch_button.h"

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/spi_common.h>
#include <esp_lcd_gc9a01.h>
#include <font_emoji.h>
#include <esp_video_init.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

#define TAG "DoitAiEyeVision"

// TODO: 需要适配字体
// LV_FONT_DECLARE(font_puhui_20_4);
// LV_FONT_DECLARE(font_awesome_20_4);

class DoitAiEyeVisionBoard : public DualNetworkBoard {
private:
    Button boot_button_;
    // TODO: 需要实现 VbAduioCodec，暂时使用 NoAudioCodec
    // VbAduioCodec audio_codec;
    NoAudioCodecSimplex audio_codec_;
    Display* display_;
    Esp32Camera* camera_;

    std::unique_ptr<TouchButton> touch_button_;

    /* LCD IO and panel */
    esp_lcd_panel_io_handle_t lcd_io1 = NULL;
    esp_lcd_panel_handle_t lcd_panel1 = NULL;
    esp_lcd_panel_io_handle_t lcd_io2 = NULL;
    esp_lcd_panel_handle_t lcd_panel2 = NULL;

    // LCD 互斥锁，用于保护双屏访问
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

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnClick)");
            auto& app = Application::GetInstance();
            app.ToggleChatState();
        });
        boot_button_.OnMultipleClick([this]() {
            ESP_LOGI(TAG, "Button boot_button_ pressed (OnMultipleClick, 3 times)");
            // TODO: 需要适配音频编解码器的 OTA 模式检查
            // if (audio_codec.InOtaMode(1) == true) {
            //     ESP_LOGI(TAG, "OTA mode, do not enter chat");
            //     return;
            // }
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
            
            if (esp_timer_get_time() > 20 * 1000 * 1000) {
                ESP_LOGI(TAG, "Long press, do not enter OTA mode %ld", (uint32_t)esp_timer_get_time());
                return;
            }
            // TODO: 需要适配音频编解码器的 OTA 启动
            // int ret = audio_codec.OtaStart(0); 
            // if(ret == VbAduioCodec::OTA_ERR_NOT_SUPPORT){
            //     ESP_LOGW(TAG, "Please enable VB6824_OTA_SUPPORT");
            // }
        });
        
        if (BOOT_BUTTON_GPIO == GPIO_NUM_NC) {
            ESP_LOGI(TAG, "Physical button not available. Touch button events will be logged when triggered.");
        }
    }

    // GC9A01-SPI1初始化-用于显示小智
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

    // GC9A01-SPI1初始化-用于显示小智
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
        esp_lcd_panel_set_gap(lcd_panel1, 0, -10);
        esp_lcd_panel_invert_color(lcd_panel1, true);
        esp_lcd_panel_disp_on_off(lcd_panel1, true);
    }

    // GC9A01-SPI2初始化-用于显示魔眼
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

    // GC9A01-SPI2初始化-用于显示魔眼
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
        esp_lcd_panel_set_gap(lcd_panel2, 0, -10);
        esp_lcd_panel_invert_color(lcd_panel2, true);
        esp_lcd_panel_disp_on_off(lcd_panel2, true);
    }

    //初始化双屏
    void InitializeDualScreenEye(){
        InitializeSpiEye1();
        InitializeSpiEye2();
        InitializeGc9a01DisplayEye1();
        InitializeGc9a01DisplayEye2();

        // 创建双屏显示对象
        display_ = new DualScreenDisplay(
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
            // 启动触摸板数据监测
            // TouchButton::StartTouchPadMonitor(1000);
            ESP_LOGI(TAG, "Monitor task start requested");
        } else {
            ESP_LOGI(TAG, "TouchButton already exists");
        }
    }

    void InitializeCamera() {
        // TODO: 目标项目的 Esp32Camera 使用不同的接口 (esp_video_init_config_t)
        // 需要适配相机配置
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
            .init_sccb = true,
            .i2c_config = {
                .port = 1,
                .scl_pin = CAMERA_PIN_SIOC,
                .sda_pin = CAMERA_PIN_SIOD,
            },
            .freq = 100000,
        };

        esp_video_init_dvp_config_t dvp_config = {
            .sccb_config = sccb_config,
            .reset_pin = CAMERA_PIN_RESET == -1 ? GPIO_NUM_NC : (gpio_num_t)CAMERA_PIN_RESET,
            .pwdn_pin = CAMERA_PIN_PWDN == -1 ? GPIO_NUM_NC : (gpio_num_t)CAMERA_PIN_PWDN,
            .dvp_pin = dvp_pin_config,
            .xclk_freq = XCLK_FREQ_HZ,
        };

        esp_video_init_config_t video_config = {
            .dvp = &dvp_config,
        };

        camera_ = new Esp32Camera(video_config);
    }

public:
    DoitAiEyeVisionBoard() : DualNetworkBoard(ML307_TX_PIN, ML307_RX_PIN),
        boot_button_(BOOT_BUTTON_GPIO),
        audio_codec_(24000, 24000, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC) {

        InitializeButtons();
        // TODO: 需要适配物联网初始化
        // InitializeIot();
        lcd_mutex_init();
        InitializeDualScreenEye();
        InitializeTouchButton();
        ESP_LOGI(TAG, "Touch button initialization completed");
        InitializeCamera();

        // TODO: 需要适配音频编解码器的唤醒词回调
        // audio_codec.OnWakeUp([this](const std::string& command) {
        //     if (command == std::string(vb6824_get_wakeup_word())){
        //         if(Application::GetInstance().GetDeviceState() != kDeviceStateListening){
        //             Application::GetInstance().WakeWordInvoke("你好小智");
        //         }
        //     }else if (command == "开始配网"){
        //         auto& wifi_board = static_cast<WifiBoard&>(GetCurrentBoard());
        //         wifi_board.ResetWifiConfiguration();
        //     }
        // });
    }

    virtual AudioCodec* GetAudioCodec() override {
        return &audio_codec_;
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

