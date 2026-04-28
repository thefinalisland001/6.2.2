#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>
#include <esp_codec_dev_defaults.h>

#define BOOT_BUTTON_GPIO        GPIO_NUM_46

// ML307 4G Module Pins
#define ML307_TX_PIN            GPIO_NUM_11 // Connect to module RX
#define ML307_RX_PIN            GPIO_NUM_12 // Connect to module TX
 
/*==========ES8311 Audio Codec============ */
#define AUDIO_INPUT_SAMPLE_RATE  24000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// I2C pins for ES8311
#define AUDIO_CODEC_I2C_SDA_PIN  GPIO_NUM_5
#define AUDIO_CODEC_I2C_SCL_PIN  GPIO_NUM_4
#define AUDIO_CODEC_ES8311_ADDR  ES8311_CODEC_DEFAULT_ADDR

// I2S pins for ES8311
#define AUDIO_I2S_GPIO_MCLK     GPIO_NUM_17     // I2S_MCLK
#define AUDIO_I2S_GPIO_BCLK     GPIO_NUM_16     // I2S_SCLK (Serial Clock)
#define AUDIO_I2S_GPIO_WS       GPIO_NUM_7      // I2S_LRCK (Left/Right Clock)
#define AUDIO_I2S_GPIO_DOUT     GPIO_NUM_6     // I2S_ASDOUT (Speaker Data Out)
#define AUDIO_I2S_GPIO_DIN      GPIO_NUM_15      // I2S_DSDIN (Mic Data In)

// PA (Power Amplifier) control pin
#define AUDIO_CODEC_PA_PIN      GPIO_NUM_18

/*==========Battery ADC============ */
#define BATTERY_ADC_PIN         GPIO_NUM_9
#define BATTERY_ADC_UNIT        ADC_UNIT_1
#define BATTERY_ADC_CHANNEL     ADC_CHANNEL_8

/*==========双眼圆形LCD (0.99寸 128x128)============ */
/* LCD size - 0.99寸圆形TFT LCD */
#define GC9A01_LCD_H_RES   (128)
#define GC9A01_LCD_V_RES   (128)
/* LCD settings */
#define GC9A01_LCD_SPI1_NUM         (SPI3_HOST)
#define GC9A01_LCD_SPI2_NUM         (SPI2_HOST)
#define GC9A01_LCD_POWER_STABILIZE_DELAY_MS 150
#define GC9A01_LCD_FIRST_FRAME_DELAY_MS 30
#define GC9A01_LCD_PIXEL_CLK_HZ    (20 * 1000 * 1000)
#define GC9A01_LCD_CMD_BITS        (8)
#define GC9A01_LCD_PARAM_BITS      (8)
#define GC9A01_LCD_COLOR_SPACE     (ESP_LCD_COLOR_SPACE_RGB)
#define GC9A01_LCD_BITS_PER_PIXEL  (16)
#define GC9A01_LCD_DRAW_BUFF_DOUBLE (1)
#define GC9A01_LCD_DRAW_BUFF_HEIGHT (128)
#define GC9A01_LCD_BL_ON_LEVEL     (1)

/* LCD-SPI2 pins */
#define GC9A01_SPI2_LCD_GPIO_SCLK       (GPIO_NUM_38)
#define GC9A01_SPI2_LCD_GPIO_MOSI       (GPIO_NUM_39)
#define GC9A01_SPI2_LCD_GPIO_RST        (GPIO_NUM_40)
#define GC9A01_SPI2_LCD_GPIO_DC         (GPIO_NUM_0)
#define GC9A01_SPI2_LCD_GPIO_CS         (GPIO_NUM_NC)
#define GC9A01_SPI2_LCD_GPIO_BL         (GPIO_NUM_NC)
#define GC9A01_SPI2_LCD_GPIO_MISO       (GPIO_NUM_NC)

/* LCD-SPI1 pins */
#define GC9A01_SPI1_LCD_GPIO_SCLK       (GPIO_NUM_42)
#define GC9A01_SPI1_LCD_GPIO_MOSI       (GPIO_NUM_2)
#define GC9A01_SPI1_LCD_GPIO_RST        (GPIO_NUM_1)
#define GC9A01_SPI1_LCD_GPIO_DC         (GPIO_NUM_41)
#define GC9A01_SPI1_LCD_GPIO_CS         (GPIO_NUM_NC)
#define GC9A01_SPI1_LCD_GPIO_BL         (GPIO_NUM_NC)
#define GC9A01_SPI1_LCD_GPIO_MISO       (GPIO_NUM_NC)


// 分辨率 (0.99寸 128x128 圆形LCD)
#define DISPLAY_WIDTH  128
#define DISPLAY_HEIGHT  128
// 显示翻转
#define DISPLAY_MIRROR_X false
#define DISPLAY_MIRROR_Y false
#define DISPLAY_SWAP_XY false
// 默认颜色倒转
#define DISPLAY_INVERT_COLOR    true
// RGB顺序 - 注意：在目前的板子中，该值需要根据实际显示效果进行调试
// #define DISPLAY_RGB_ORDER  LCD_RGB_ENDIAN_BGR
// 偏移量
#define DISPLAY_OFFSET_X  0
#define DISPLAY_OFFSET_Y  -13
// 背光亮度控制
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT true
#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_NC 
#define DISPLAY_SPI_SCLK_HZ     (40 * 1000 * 1000)

#endif // _BOARD_CONFIG_H_
