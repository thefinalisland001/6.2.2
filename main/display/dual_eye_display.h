#pragma once

#include "lcd_display.h"

/**
 * @brief 双眼 GIF 表情显示类
 * 继承 DualScreenDisplay，专门用于双眼圆形屏幕显示 GIF 动画
 * 
 * 特点：
 * - 全屏显示 GIF 动画眼睛
 * - 隐藏时间、状态栏等 UI 元素
 * - 自动缩放 GIF 到屏幕尺寸
 */
class DualEyeDisplay : public DualScreenDisplay {
public:
    DualEyeDisplay(esp_lcd_panel_io_handle_t panel_io1, esp_lcd_panel_handle_t panel1,
                   esp_lcd_panel_io_handle_t panel_io2, esp_lcd_panel_handle_t panel2,
                   int width, int height, int offset_x, int offset_y,
                   bool mirror_x, bool mirror_y, bool swap_xy);

    virtual ~DualEyeDisplay() = default;
    
    // 重写 SetEmotion 以支持全屏 GIF 缩放
    virtual void SetEmotion(const char* emotion) override;

private:
    // 初始化 GIF 眼睛表情
    void InitializeEyeEmojis();
    
    // 设置全屏 GIF 显示（隐藏其他 UI 元素）
    void SetupFullScreenGif();
};
