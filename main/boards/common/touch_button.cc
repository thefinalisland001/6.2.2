#include "touch_button.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/touch_pad.h>
#include <driver/touch_sensor.h>
#include "application.h"
#include "board.h"

static const char *TAG = "TouchButton";
#define TOUCH_BUTTON_NUM     2 // 触摸按钮的数量

#define TP4_NUM_4 TOUCH_PAD_NUM14
#define TP3_NUM_5 TOUCH_PAD_NUM13
#define TP2_NUM_6 TOUCH_PAD_NUM12
#define TP1_NUM_7 TOUCH_PAD_NUM11

static touch_button_handle_t button_handle[TOUCH_BUTTON_NUM];

// 静态成员变量初始化
esp_timer_handle_t TouchButton::tim1_handle_ = nullptr;
esp_timer_handle_t TouchButton::tim2_handle_ = nullptr;
int64_t TouchButton::touch_press_time_ms_ = 0;
bool TouchButton::long_touch_triggered_ = false;
int64_t TouchButton::last_touch_time_ms_ = 0;

/* Touch buttons channel array */
static const touch_pad_t channel_array[TOUCH_BUTTON_NUM] = {
    TP4_NUM_4,  // GPIO14
    TP3_NUM_5,  // GPIO13
};

/* Touch buttons channel sensitivity array */
static const float channel_sens_array[TOUCH_BUTTON_NUM] = {
    0.1F,
    0.1F,
};

// 回调函数的方式注册按键事件
TouchButton::TouchButton() {
    ESP_LOGI(TAG, "TouchButton constructor started");
    
    // 初始化定时器
    InitializeTimers();
    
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

        /* Set LongPress event trigger threshold time to 1 second */
        ESP_ERROR_CHECK(touch_button_set_longpress(button_handle[i], LONG_TOUCH_THRESHOLD_MS));
    }
    ESP_LOGI(TAG, "Touch buttons created with long press threshold: %d ms", LONG_TOUCH_THRESHOLD_MS);

    touch_element_start();
    ESP_LOGI(TAG, "Touch element library started");
    ESP_LOGI(TAG, "TouchButton constructor completed");
}

TouchButton::~TouchButton() {
    // 停止并删除定时器
    if (tim1_handle_) {
        esp_timer_stop(tim1_handle_);
        esp_timer_delete(tim1_handle_);
        tim1_handle_ = nullptr;
    }
    if (tim2_handle_) {
        esp_timer_stop(tim2_handle_);
        esp_timer_delete(tim2_handle_);
        tim2_handle_ = nullptr;
    }
}

// 初始化定时器
void TouchButton::InitializeTimers() {
    ESP_LOGI(TAG, "Initializing touch timers");
    
    // Tim1 - 表情持续时间定时器 (5秒)
    esp_timer_create_args_t tim1_args = {
        .callback = Tim1Callback,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "touch_tim1",
        .skip_unhandled_events = true
    };
    ESP_ERROR_CHECK(esp_timer_create(&tim1_args, &tim1_handle_));
    
    // Tim2 - 表情结束后等待定时器 (30秒)
    esp_timer_create_args_t tim2_args = {
        .callback = Tim2Callback,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "touch_tim2",
        .skip_unhandled_events = true
    };
    ESP_ERROR_CHECK(esp_timer_create(&tim2_args, &tim2_handle_));
    
    ESP_LOGI(TAG, "Touch timers initialized");
}

// Tim1 回调函数 - 表情恢复，启动 Tim2
void TouchButton::Tim1Callback(void* arg) {
    ESP_LOGI(TAG, "Tim1 callback: Expression duration timeout (5s), triggering emotion restore");
    
    // 触发表情恢复事件位
    auto& app = Application::GetInstance();
    app.TriggerEmotionRestore();
    
    // 启动 Tim2
    ResetAndStartTim2();
}

// Tim2 回调函数 - 难过表情，重置Tim1并启用
void TouchButton::Tim2Callback(void* arg) {
    ESP_LOGI(TAG, "Tim2 callback: Idle timeout (30s), triggering sad emotion");
    
    // 触发难过表情事件位
    auto& app = Application::GetInstance();
    app.TriggerEmotionSad();
    
    // 重置Tim1并启用（准备下次触摸后的计时）
    ResetAndStartTim1();
}

// 重置并启动 Tim1
void TouchButton::ResetAndStartTim1() {
    if (tim1_handle_) {
        esp_timer_stop(tim1_handle_);
        esp_timer_start_once(tim1_handle_, TIM1_TIMEOUT_US);
        ESP_LOGI(TAG, "Tim1 reset and started (5s)");
    }
}

// 重置并启动 Tim2
void TouchButton::ResetAndStartTim2() {
    if (tim2_handle_) {
        esp_timer_stop(tim2_handle_);
        esp_timer_start_once(tim2_handle_, TIM2_TIMEOUT_US);
        ESP_LOGI(TAG, "Tim2 reset and started (30s)");
    }
}

// 停止 Tim1
void TouchButton::StopTim1() {
    if (tim1_handle_) {
        esp_timer_stop(tim1_handle_);
        ESP_LOGI(TAG, "Tim1 stopped");
    }
}

// 停止 Tim2
void TouchButton::StopTim2() {
    if (tim2_handle_) {
        esp_timer_stop(tim2_handle_);
        ESP_LOGI(TAG, "Tim2 stopped");
    }
}

/*
    按钮事件处理函数 - 短触摸/长触摸逻辑
*/
void TouchButton::handleButtonEvent(touch_button_handle_t out_handle, touch_button_message_t *out_message, void *arg) {
    (void) out_handle; // Unused
    auto& app = Application::GetInstance();
    
    // 在对话状态或聆听状态下，忽略金属触摸片的功能
    auto state = app.GetDeviceState();
    if (state == kDeviceStateListening || state == kDeviceStateSpeaking) {
        ESP_LOGI(TAG, "Touch ignored: device is in listening or speaking state");
        return;
    }
    
    int channel = (int)(intptr_t)arg;
    
    // 只处理触摸片通道 (GPIO13/GPIO14)
    if (channel != TP4_NUM_4 && channel != TP3_NUM_5) {
        return;
    }
    
    // 打印触摸事件信息
    const char* event_name = "UNKNOWN";
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        event_name = "PRESS";
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) {
        event_name = "RELEASE";
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {
        event_name = "LONGPRESS";
    }
    
    int gpio_num = (channel == TP4_NUM_4) ? 14 : 13;
    ESP_LOGI(TAG, "Touch Event: %s on GPIO%d", event_name, gpio_num);

    // 处理触摸事件
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        // 软件消抖
        int64_t current_time_ms = esp_timer_get_time() / 1000;
        int64_t time_diff = current_time_ms - last_touch_time_ms_;
        
        if (time_diff < TOUCH_DEBOUNCE_MS && last_touch_time_ms_ != 0) {
            ESP_LOGI(TAG, "Touch debounced: interval=%lld ms, ignored", time_diff);
            return;
        }
        
        // 记录按下时间
        touch_press_time_ms_ = current_time_ms;
        last_touch_time_ms_ = current_time_ms;
        long_touch_triggered_ = false;
        
        ESP_LOGI(TAG, "Touch PRESS: waiting for release or long press...");
        
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {
        // 长触摸：触发开心表情
        if (!long_touch_triggered_) {
            long_touch_triggered_ = true;
            ESP_LOGI(TAG, "Long touch detected -> Happy emotion");
            
            // 停止 Tim2
            StopTim2();
            
            // 使用 Schedule 在主任务中异步执行，避免阻塞触摸回调
            app.Schedule([&app]() {
                app.SetHappyEmotion();
            });
            
            // 启动 Tim1（5秒后恢复默认表情）
            ResetAndStartTim1();
        }
        
    } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) {
        // 释放事件：如果没有触发长触摸，则认为是短触摸
        if (!long_touch_triggered_) {
            ESP_LOGI(TAG, "Short touch detected -> Naughty emotion");
            
            // 停止 Tim2
            StopTim2();
            
            // 使用 Schedule 在主任务中异步执行，避免阻塞触摸回调
            app.Schedule([&app]() {
                app.SetFunnyEmotion();
            });
            
            // 启动 Tim1（5秒后恢复默认表情）
            ResetAndStartTim1();
        } else {
            ESP_LOGI(TAG, "Touch released after long press, no action");
        }
        
        // 重置状态
        long_touch_triggered_ = false;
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
        
        int gpio_num = (channel == TP4_NUM_4) ? 14 : 13;
        
        if (ret1 == ESP_OK) {
            ESP_LOGI(TAG, "Channel TP%d (GPIO%d): Raw Value = %lu", 
                     gpio_num, gpio_num, raw_value);
        } else {
            ESP_LOGW(TAG, "Channel TP%d (GPIO%d): Failed to read raw value (error: %s)", 
                     gpio_num, gpio_num, esp_err_to_name(ret1));
        }
        
        if (ret2 == ESP_OK) {
            ESP_LOGI(TAG, "Channel TP%d (GPIO%d): Filtered Value = %lu", 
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
