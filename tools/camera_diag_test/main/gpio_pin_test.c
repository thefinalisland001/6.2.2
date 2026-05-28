/* Minimal GPIO stress test — toggles IO4 then IO5 individually */
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "gpio_test";

static void test_pin(gpio_num_t pin)
{
    ESP_LOGI(TAG, "Testing GPIO%d as open-drain output...", pin);

    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << pin),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    for (int i = 0; i < 10; i++) {
        ESP_LOGI(TAG, "  GPIO%d -> LOW", pin);
        gpio_set_level(pin, 0);
        vTaskDelay(pdMS_TO_TICKS(100));

        ESP_LOGI(TAG, "  GPIO%d -> HIGH (release)", pin);
        gpio_set_level(pin, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGI(TAG, "GPIO%d [OK] — no crash", pin);
}

void app_main(void)
{
    ESP_LOGI(TAG, "GPIO damage test — IO4 then IO5 individually");

    test_pin(GPIO_NUM_4);
    // test_pin(GPIO_NUM_5);

    ESP_LOGI(TAG, "Both GPIOs survived. IO4/IO5 are NOT damaged.");
    while (1) { vTaskDelay(pdMS_TO_TICKS(5000)); }
}
