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
esp_timer_handle_t TouchButton::tim3_handle_ = nullptr;
bool TouchButton::multiple_touch_flag_ = false;
int64_t TouchButton::last_touch_time_ms_ = 0;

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

        /* Set LongPress event trigger threshold time */
        ESP_ERROR_CHECK(touch_button_set_longpress(button_handle[i], 3000)); // Set long press to 3 seconds
    }
    ESP_LOGI(TAG, "Touch buttons created");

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
    if (tim3_handle_) {
        esp_timer_stop(tim3_handle_);
        esp_timer_delete(tim3_handle_);
        tim3_handle_ = nullptr;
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
    
    // Tim3 - 两次触摸间隔定时器 (500ms)
    esp_timer_create_args_t tim3_args = {
        .callback = Tim3Callback,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "touch_tim3",
        .skip_unhandled_events = true
    };
    ESP_ERROR_CHECK(esp_timer_create(&tim3_args, &tim3_handle_));
    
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

// Tim3 回调函数 - 连续触摸超时，重置 multiple 标志位
void TouchButton::Tim3Callback(void* arg) {
    ESP_LOGI(TAG, "Tim3 callback: Multiple touch timeout (500ms), resetting multiple flag");
    
    // 触发连续触摸超时事件位
    auto& app = Application::GetInstance();
    app.TriggerTouchTimeout();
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

// 重置并启动 Tim3
void TouchButton::ResetAndStartTim3() {
    if (tim3_handle_) {
        esp_timer_stop(tim3_handle_);
        esp_timer_start_once(tim3_handle_, TIM3_TIMEOUT_US);
        ESP_LOGI(TAG, "Tim3 reset and started (500ms)");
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

// 停止 Tim3
void TouchButton::StopTim3() {
    if (tim3_handle_) {
        esp_timer_stop(tim3_handle_);
        ESP_LOGI(TAG, "Tim3 stopped");
    }
}

// 获取多次触摸标志位状态
bool TouchButton::IsMultipleTouchActive() {
    return multiple_touch_flag_;
}

// 设置多次触摸标志位
void TouchButton::SetMultipleTouchFlag(bool value) {
    multiple_touch_flag_ = value;
    ESP_LOGI(TAG, "Multiple touch flag set to: %s", value ? "true" : "false");
}

// 触摸判断函数
void TouchButton::HandleTouchJudgment() {
    auto& app = Application::GetInstance();
    
    if (!multiple_touch_flag_) {
        // 单次触摸：multiple == false
        ESP_LOGI(TAG, "Single touch detected");
        
        // 置位多次触摸标志位为 true
        multiple_touch_flag_ = true;
        
        // 播放搞怪 UI、音频
        app.SetFunnyEmotion();
        
        // 停止 Tim2（如果正在运行）
        StopTim2();
        
        // 重置并重启 Tim3、Tim1
        ResetAndStartTim3();
        ResetAndStartTim1();
        
    } else {
        // 多次触摸：multiple == true
        ESP_LOGI(TAG, "Multiple touch detected");
        
        // 保持多次触摸标志位为 true
        multiple_touch_flag_ = true;
        
        // 播放开心 UI、音频
        app.SetHappyEmotion();
        
        // 停止 Tim2（如果正在运行）
        StopTim2();
        
        // 重置并重启 Tim3、Tim1
        ResetAndStartTim3();
        ResetAndStartTim1();
    }
}

/*
    按钮事件处理函数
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
    
    // 软件消抖：仅对 PRESS 事件进行消抖处理
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        int64_t current_time_ms = esp_timer_get_time() / 1000;  // 微秒转毫秒
        int64_t time_diff = current_time_ms - last_touch_time_ms_;
        
        if (time_diff < TOUCH_DEBOUNCE_MS && last_touch_time_ms_ != 0) {
            ESP_LOGI(TAG, "Touch debounced: interval=%lld ms (< %d ms), ignored", 
                     time_diff, TOUCH_DEBOUNCE_MS);
            return;
        }
        
        // 更新上次触摸时间
        last_touch_time_ms_ = current_time_ms;
        ESP_LOGI(TAG, "Touch accepted: interval=%lld ms", time_diff);
    }
    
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
    ESP_LOGI(TAG, "Channel: TP%d (GPIO%d)", (int)(intptr_t)arg == TP4_NUM_4 ? 14 : (int)(intptr_t)arg == TP3_NUM_5 ? 13 : (int)(intptr_t)arg == TP2_NUM_6 ? 12 : 11, 
             (int)(intptr_t)arg == TP4_NUM_4 ? 14 : (int)(intptr_t)arg == TP3_NUM_5 ? 13 : (int)(intptr_t)arg == TP2_NUM_6 ? 12 : 11);
    ESP_LOGI(TAG, "===========================================");

    // 触摸片按下处理 (GPIO13/GPIO14 - TP3_NUM_5/TP4_NUM_4)
    if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {
        int channel = (int)(intptr_t)arg;
        
        // GPIO13 和 GPIO14 是触摸片
        if (channel == TP4_NUM_4 || channel == TP3_NUM_5) {
            ESP_LOGI(TAG, "Touch Pad Pressed! Calling HandleTouchJudgment...");
            // 触发触摸事件位并调用触摸判断函数
            app.TriggerTouchDetected();
            HandleTouchJudgment();
        }
    }

    // 根据不同的触摸通道处理特定逻辑（日志输出）
    switch ((int)(intptr_t)arg) {
        case TP4_NUM_4:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "TouchPad[GPIO14] Press");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "TouchPad[GPIO14] Release");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "TouchPad[GPIO14] LongPress");
            }
            break;
        case TP3_NUM_5:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "TouchPad[GPIO13] Press");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "TouchPad[GPIO13] Release");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "TouchPad[GPIO13] LongPress");
            }
            break;
        case TP2_NUM_6:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[GPIO12] Press");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[GPIO12] Release");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[GPIO12] LongPress");
            }
            break;
        case TP1_NUM_7:
            if (out_message->event == TOUCH_BUTTON_EVT_ON_PRESS) {  
                ESP_LOGI(TAG, "Button[GPIO11] Press");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_RELEASE) { 
                ESP_LOGI(TAG, "Button[GPIO11] Release");
            } else if (out_message->event == TOUCH_BUTTON_EVT_ON_LONGPRESS) {   
                ESP_LOGI(TAG, "Button[GPIO11] LongPress");
            }
            break;
        default:
            ESP_LOGW(TAG, "Unknown button: %d", (int)(intptr_t)arg);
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

