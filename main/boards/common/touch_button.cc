#include "touch_button.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/touch_pad.h>
#include <driver/touch_sensor.h>
#include "application.h"
#include "wifi_board.h"
#include "dual_network_board.h"
#include "board.h"

static const char *TAG = "TouchButton";
#define TOUCH_BUTTON_NUM     2 // 触摸按钮的数量

#define TP4_NUM_4 TOUCH_PAD_NUM14
#define TP3_NUM_5 TOUCH_PAD_NUM13
#define TP2_NUM_6 TOUCH_PAD_NUM12
#define TP1_NUM_7 TOUCH_PAD_NUM11

static touch_button_handle_t button_handle[TOUCH_BUTTON_NUM];

/* Touch buttons channel array */
static const touch_pad_t channel_array[TOUCH_BUTTON_NUM] = {
    TP4_NUM_4,  // GPIO14
    TP3_NUM_5,  // GPIO13
    // TP2_NUM_6,  // GPIO12 (Disabled for ML307)
    // TP1_NUM_7,  // GPIO11 (Disabled for ML307)
};

/* Touch buttons channel sensitivity array */
static const float channel_sens_array[TOUCH_BUTTON_NUM] = {
    0.1F,
    0.1F,
    // 0.1F,
    // 0.1F,
};

// 回调函数的方式注册按键事件
TouchButton::TouchButton() {
    ESP_LOGI(TAG, "TouchButton constructor started");
    /* Initialize Touch Element library */
    touch_elem_global_config_t global_config = TOUCH_ELEM_GLOBAL_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(touch_element_install(&global_config));
    ESP_LOGI(TAG, "Touch element library installed");
    
    touch_button_global_config_t button_global_config = TOUCH_BUTTON_GLOBAL_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(touch_button_install(&button_global_config));
    ESP_LOGI(TAG, "Touch button installed");
    
    for (int i = 0; i < TOUCH_BUTTON_NUM; i++) {
        touch_button_config_t button_config = {
            .channel_num = channel_array[i],
            .channel_sens = channel_sens_array[i]
        };
        /* Create Touch buttons */
        ESP_ERROR_CHECK(touch_button_create(&button_config, &button_handle[i]));
        /* Subscribe touch button events (On Press, On Release, On LongPress) */
        ESP_ERROR_CHECK(touch_button_subscribe_event(button_handle[i],
                                                     TOUCH_ELEM_EVENT_ON_PRESS | TOUCH_ELEM_EVENT_ON_RELEASE | TOUCH_ELEM_EVENT_ON_LONGPRESS,
                                                     (void *)channel_array[i]));
        /* Set EVENT as the dispatch method */
        ESP_ERROR_CHECK(touch_button_set_dispatch_method(button_handle[i], TOUCH_ELEM_DISP_CALLBACK));
        /* Register a handler function to handle event messages */
        ESP_ERROR_CHECK(touch_button_set_callback(button_handle[i], handleButtonEvent));

        /* Set LongPress event trigger threshold time */
        ESP_ERROR_CHECK(touch_button_set_longpress(button_handle[i], 3000)); // Set long press to 3 seconds
    }
    ESP_LOGI(TAG, "Touch buttons created");

    touch_element_start();
    ESP_LOGI(TAG, "Touch element library started");
    ESP_LOGI(TAG, "TouchButton constructor completed");
}

/*
    按钮事件处理函数
*/
void TouchButton::handleButtonEvent(touch_button_handle_t out_handle, touch_button_message_t *out_message, void *arg) {
    (void) out_handle; // Unused
    auto& app = Application::GetInstance();
    
    // 打印详细的触摸事件信息
    const char* event_name = "UNKNOWN";
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        event_name = "PRESS";
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) {
        event_name = "RELEASE";
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {
        event_name = "LONGPRESS";
    }
    
    ESP_LOGI(TAG, "========== Touch Event Detected ==========");
    ESP_LOGI(TAG, "Event: %s (code=%d)", event_name, out_message->event);
    ESP_LOGI(TAG, "Channel: TP%d (GPIO%d)", (int)arg == TP4_NUM_4 ? 14 : (int)arg == TP3_NUM_5 ? 13 : (int)arg == TP2_NUM_6 ? 12 : 11, 
             (int)arg == TP4_NUM_4 ? 14 : (int)arg == TP3_NUM_5 ? 13 : (int)arg == TP2_NUM_6 ? 12 : 11);
    ESP_LOGI(TAG, "===========================================");

    // 全局触摸处理 - 任何按钮按下时触发
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        ESP_LOGI(TAG, "Touch Button Pressed! Calling ToggleChatState...");
        // 适配目标项目：使用 ToggleChatState 替代 OnTouch
        app.ToggleChatState();
    }
    
    // 长按重置 WiFi 配置
    if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {
        ESP_LOGI(TAG, "Touch Button Long Pressed! Entering Wifi Configuration Mode...");
        // 适配目标项目：使用 EnterWifiConfigMode 替代 ResetWifiConfiguration
        auto& board = Board::GetInstance();
        // 检查是否是 WifiBoard
        WifiBoard* wifi_board = dynamic_cast<WifiBoard*>(&board);
        if (wifi_board) {
            wifi_board->EnterWifiConfigMode();
        } else {
            // 检查是否是 DualNetworkBoard
            DualNetworkBoard* dual_board = dynamic_cast<DualNetworkBoard*>(&board);
            if (dual_board) {
                // 如果是双网络板，获取当前的 WiFi 板并调用 EnterWifiConfigMode
                Board& current_board = dual_board->GetCurrentBoard();
                WifiBoard* current_wifi_board = dynamic_cast<WifiBoard*>(&current_board);
                if (current_wifi_board) {
                    current_wifi_board->EnterWifiConfigMode();
                }
            }
        }
    }

    // 根据不同的触摸通道处理特定逻辑
    switch ((int)arg) {
        case TP4_NUM_4:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[%d] Press", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[%d] Release", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[%d] LongPress", (int)arg);
            }
            break;
        case TP3_NUM_5:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[%d] Press", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[%d] Release", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[%d] LongPress", (int)arg);
            }
            break;
        case TP2_NUM_6:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[%d] Press", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[%d] Release", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[%d] LongPress", (int)arg);
            }
            break;
        case TP1_NUM_7:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[%d] Press", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[%d] Release", (int)arg);
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[%d] LongPress", (int)arg);
            }
            break;
        default:
            ESP_LOGW(TAG, "Unknown button: %d", (int)arg);
    }
}

/*
 * 打印触摸板原始数据
 */
void TouchButton::PrintTouchPadData() {
    ESP_LOGI(TAG, "========== Touch Pad Raw Data ==========");
    
    for (int i = 0; i < TOUCH_BUTTON_NUM; i++) {
        touch_pad_t channel = channel_array[i];
        uint32_t raw_value = 0;
        uint32_t filtered_value = 0;
        
        // 读取触摸板原始数据（未滤波）
        esp_err_t ret1 = touch_pad_read_raw_data(channel, &raw_value);
        // 读取触摸板滤波后的数据
        esp_err_t ret2 = touch_pad_filter_read_smooth(channel, &filtered_value);
        
        int gpio_num = (channel == TP4_NUM_4) ? 14 : 
                      (channel == TP3_NUM_5) ? 13 : 
                      (channel == TP2_NUM_6) ? 12 : 11;
        
        if (ret1 == ESP_OK) {
            ESP_LOGI(TAG, "Channel TP%d (GPIO%d): Raw Value = %d", 
                     gpio_num, gpio_num, raw_value);
        } else {
            ESP_LOGW(TAG, "Channel TP%d (GPIO%d): Failed to read raw value (error: %s)", 
                     gpio_num, gpio_num, esp_err_to_name(ret1));
        }
        
        if (ret2 == ESP_OK) {
            ESP_LOGI(TAG, "Channel TP%d (GPIO%d): Filtered Value = %d", 
                     gpio_num, gpio_num, filtered_value);
        } else {
            ESP_LOGD(TAG, "Channel TP%d (GPIO%d): Filtered value not available (error: %s)", 
                     gpio_num, gpio_num, esp_err_to_name(ret2));
        }
    }
    
    ESP_LOGI(TAG, "========================================");
}

/*
 * 触摸板监测任务
 */
static void touch_pad_monitor_task(void* arg) {
    int interval_ms = (int)(intptr_t)arg;
    TickType_t delay_ticks = pdMS_TO_TICKS(interval_ms);
    int count = 0;
    
    // 先等待一下，确保系统稳定
    vTaskDelay(pdMS_TO_TICKS(500));
    
    ESP_LOGI(TAG, "=== Touch pad monitor task started, interval=%d ms ===", interval_ms);
    ESP_LOGI(TAG, "Task running on core %d", xPortGetCoreID());
    ESP_LOGI(TAG, "--- Touch pad data (count=%d) ---", count);

    while (true) {
        TouchButton::PrintTouchPadData();
        vTaskDelay(delay_ticks);
    }
}

/*
 * 启动触摸板数据监测任务
 */
void TouchButton::StartTouchPadMonitor(int interval_ms) {
    static bool task_started = false;
    if (task_started) {
        ESP_LOGW(TAG, "Touch pad monitor task already started");
        return;
    }
    
    ESP_LOGI(TAG, "Creating touch pad monitor task (interval=%d ms)...", interval_ms);
    
    TaskHandle_t task_handle = NULL;
    BaseType_t ret = xTaskCreatePinnedToCore(
        touch_pad_monitor_task,
        "touch_monitor",
        2048,
        (void*)(intptr_t)interval_ms,
        5,
        &task_handle,
        1  // 运行在核心1上
    );
    
    if (ret == pdPASS && task_handle != NULL) {
        task_started = true;
        ESP_LOGI(TAG, "Touch pad monitor task created successfully (handle=%p)", task_handle);
    } else {
        ESP_LOGE(TAG, "Failed to create touch pad monitor task (ret=%d, handle=%p)", ret, task_handle);
    }
}

