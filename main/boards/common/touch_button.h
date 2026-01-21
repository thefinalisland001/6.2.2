#ifndef TOUCH_BUTTON_H
#define TOUCH_BUTTON_H

#include <string>
#include <functional>
#include "touch_element/touch_button.h"

class TouchButton {
public:
    TouchButton();
    static void handleButtonEvent(touch_button_handle_t out_handle, touch_button_message_t *out_message, void *arg);
    
    /**
     * 打印触摸板原始数据（用于调试）
     * 通过串口输出所有触摸通道的原始值
     */
    static void PrintTouchPadData();
    
    /**
     * 启动触摸板数据监测任务
     * @param interval_ms 打印间隔（毫秒），默认500ms
     */
    static void StartTouchPadMonitor(int interval_ms = 500);
};

#endif // TOUCH_BUTTON_H




