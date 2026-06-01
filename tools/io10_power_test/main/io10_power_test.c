#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifndef OUTPUT_GPIO
#define OUTPUT_GPIO 10
#endif

#ifndef INPUT_GPIO
#define INPUT_GPIO 46
#endif

#ifndef INPUT_PULL_MODE
#define INPUT_PULL_MODE 1
#endif

#ifndef INPUT_SAMPLE_MS
#define INPUT_SAMPLE_MS 20
#endif

#define BUTTON_ACTIVE_LEVEL 0
#define DEBOUNCE_MS 40
#define LONG_PRESS_MS 3000
#define DOUBLE_CLICK_GAP_MS 400

static const char *TAG = "io10_power_test";

static int64_t uptime_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static esp_err_t configure_output_gpio(gpio_num_t gpio)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "configure output GPIO%d failed", gpio);

    if (rtc_gpio_is_valid_gpio(gpio))
    {
        rtc_gpio_hold_dis(gpio);
    }

    ESP_RETURN_ON_ERROR(gpio_set_level(gpio, 1), TAG, "set GPIO%d high failed", gpio);
    ESP_LOGI(TAG, "GPIO%d is HIGH: power hold enabled", gpio);
    return ESP_OK;
}

static esp_err_t configure_input_gpio(gpio_num_t gpio)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = INPUT_PULL_MODE ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "configure input GPIO%d failed", gpio);
    ESP_LOGI(TAG, "GPIO%d is active-low key input%s", gpio,
             INPUT_PULL_MODE ? " with internal pull-up" : "");
    return ESP_OK;
}

static void power_off(gpio_num_t output_gpio)
{
    ESP_LOGW(TAG, "Long press detected: release GPIO%d to power off", output_gpio);
    gpio_set_level(output_gpio, 0);

    if (rtc_gpio_is_valid_gpio(output_gpio))
    {
        rtc_gpio_set_level(output_gpio, 0);
        rtc_gpio_hold_en(output_gpio);
    }

    esp_deep_sleep_start();
}

void app_main(void)
{
    const gpio_num_t output_gpio = (gpio_num_t)OUTPUT_GPIO;
    const gpio_num_t input_gpio = (gpio_num_t)INPUT_GPIO;
    const int sample_ms = INPUT_SAMPLE_MS <= 0 ? 20 : (INPUT_SAMPLE_MS > 50 ? 20 : INPUT_SAMPLE_MS);

    ESP_ERROR_CHECK(configure_output_gpio(output_gpio));
    ESP_ERROR_CHECK(configure_input_gpio(input_gpio));

    ESP_LOGI(TAG, "IO10 power test ready");
    ESP_LOGI(TAG, "Single click: log only");
    ESP_LOGI(TAG, "Double click: custom action placeholder");
    ESP_LOGI(TAG, "Long press %d ms: GPIO%d LOW then deep sleep", LONG_PRESS_MS, output_gpio);

    bool stable_pressed = gpio_get_level(input_gpio) == BUTTON_ACTIVE_LEVEL;
    bool last_raw_pressed = stable_pressed;
    int64_t last_raw_change_ms = uptime_ms();
    int64_t press_start_ms = stable_pressed ? uptime_ms() : 0;
    int64_t last_release_ms = 0;
    int click_count = 0;
    bool long_press_fired = false;

    while (true)
    {
        const int64_t now = uptime_ms();
        const bool raw_pressed = gpio_get_level(input_gpio) == BUTTON_ACTIVE_LEVEL;

        if (raw_pressed != last_raw_pressed)
        {
            last_raw_pressed = raw_pressed;
            last_raw_change_ms = now;
        }

        if (raw_pressed != stable_pressed && now - last_raw_change_ms >= DEBOUNCE_MS)
        {
            stable_pressed = raw_pressed;
            ESP_LOGI(TAG, "GPIO%d=%d", input_gpio, gpio_get_level(input_gpio));

            if (stable_pressed)
            {
                press_start_ms = now;
                long_press_fired = false;
            }
            else
            {
                if (!long_press_fired)
                {
                    click_count++;
                    if (click_count == 2)
                    {
                        ESP_LOGI(TAG, "GPIO%d double click: custom action placeholder", input_gpio);
                        click_count = 0;
                    }
                    else
                    {
                        last_release_ms = now;
                    }
                }
            }
        }

        if (stable_pressed && !long_press_fired && now - press_start_ms >= LONG_PRESS_MS)
        {
            long_press_fired = true;
            power_off(output_gpio);
        }

        if (click_count == 1 && now - last_release_ms > DOUBLE_CLICK_GAP_MS)
        {
            ESP_LOGI(TAG, "GPIO%d single click", input_gpio);
            click_count = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(sample_ms));
    }
}
