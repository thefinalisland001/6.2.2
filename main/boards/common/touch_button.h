#ifndef TOUCH_BUTTON_H
#define TOUCH_BUTTON_H

#include <string>
#include <functional>
#include "touch_element/touch_button.h"
#include <esp_timer.h>

// 定时器时间配置（单位：微秒）
#define TIM1_TIMEOUT_US     (5 * 1000 * 1000)     // Tim1: 5秒 - 表情持续时间
#define TIM2_TIMEOUT_US     (30 * 1000 * 1000)    // Tim2: 30秒 - 表情结束后等待时间

// 长触摸阈值（单位：毫秒）
#define LONG_TOUCH_THRESHOLD_MS  1000             // 长触摸阈值: 1秒

// 软件消抖时间配置（单位：毫秒）
#define TOUCH_DEBOUNCE_MS   100                   // 触摸消抖时间: 100ms

class TouchButton {
public:
    TouchButton();
    ~TouchButton();
    
    static void handleButtonEvent(touch_button_handle_t out_handle, touch_button_message_t *out_message, void *arg);
    
    /**
     * 打印触摸板原始数据（用于调试）
     */
    static void PrintTouchPadData();
    
    /**
     * 启动触摸板数据监测任务
     */
    static void StartTouchPadMonitor(int interval_ms = 500);
    
    /**
     * 重置并启动 Tim1（表情持续时间定时器）
     */
    static void ResetAndStartTim1();
    
    /**
     * 重置并启动 Tim2（表情结束后等待定时器）
     */
    static void ResetAndStartTim2();
    
    /**
     * 停止 Tim1
     */
    static void StopTim1();
    
    /**
     * 停止 Tim2
     */
    static void StopTim2();

private:
    // 定时器句柄
    static esp_timer_handle_t tim1_handle_;  // 表情持续时间定时器
    static esp_timer_handle_t tim2_handle_;  // 表情结束后等待定时器
    
    // 触摸状态
    static int64_t touch_press_time_ms_;     // 按下时间戳（毫秒）
    static bool long_touch_triggered_;        // 长触摸是否已触发
    
    // 软件消抖：上次触摸时间戳（单位：毫秒）
    static int64_t last_touch_time_ms_;
    
    // 定时器回调函数
    static void Tim1Callback(void* arg);  // 表情恢复回调
    static void Tim2Callback(void* arg);  // 难过表情回调
    
    // 初始化定时器
    void InitializeTimers();
};

#endif // TOUCH_BUTTON_H
