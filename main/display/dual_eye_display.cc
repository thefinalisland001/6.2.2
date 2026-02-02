#include "dual_eye_display.h"

#include <esp_log.h>
#include <cstring>

#include "lvgl_display/emoji_collection.h"
#include "lvgl_display/lvgl_image.h"
#include "lvgl_display/lvgl_theme.h"
#include "lvgl_display/gif/lvgl_gif.h"

#include "display_Image/display_image.h"

#define TAG "DualEyeDisplay"

DualEyeDisplay::DualEyeDisplay(esp_lcd_panel_io_handle_t panel_io1, esp_lcd_panel_handle_t panel1,
                               esp_lcd_panel_io_handle_t panel_io2, esp_lcd_panel_handle_t panel2,
                               int width, int height, int offset_x, int offset_y,
                               bool mirror_x, bool mirror_y, bool swap_xy)
    : DualScreenDisplay(panel_io1, panel1, panel_io2, panel2, width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy) {
    
    // 设置全屏 GIF 显示模式
    SetupFullScreenGif();
    
    // 初始化 GIF 眼睛表情
    InitializeEyeEmojis();
    
    // 设置深色主题
    SetTheme(LvglThemeManager::GetInstance().GetTheme("dark"));
}

void DualEyeDisplay::SetupFullScreenGif() {
    DisplayLockGuard lock(this);
    
    // 隐藏所有不需要的 UI 元素，只保留 emoji_box_
    if (top_bar_ != nullptr) {
        lv_obj_add_flag(top_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    if (status_bar_ != nullptr) {
        lv_obj_add_flag(status_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    if (bottom_bar_ != nullptr) {
        lv_obj_add_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    if (container_ != nullptr) {
        lv_obj_add_flag(container_, LV_OBJ_FLAG_HIDDEN);
    }
    
    // 设置屏幕背景为黑色
    auto screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    
    // 设置 emoji_box_ 全屏居中
    if (emoji_box_ != nullptr) {
        lv_obj_set_size(emoji_box_, width_, height_);
        lv_obj_align(emoji_box_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_opa(emoji_box_, LV_OPA_TRANSP, 0);
    }
    
    // 隐藏文字 emoji 标签，只显示图片
    if (emoji_label_ != nullptr) {
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }
    
    // 设置 emoji_image_ 居中并准备全屏显示
    if (emoji_image_ != nullptr) {
        lv_obj_align(emoji_image_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    }
    
    ESP_LOGI(TAG, "全屏 GIF 显示模式已设置");
}

void DualEyeDisplay::InitializeEyeEmojis() {
    ESP_LOGI(TAG, "初始化双眼 GIF 表情 - 使用不同心情的眼睛动画");
    
    auto gif_emoji_collection = std::make_shared<EmojiCollection>();
    
    // 中性/平静类表情 - 使用 monkey_eye_calm
    gif_emoji_collection->AddEmoji("staticstate", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("neutral", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("relaxed", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("sleepy", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("idle", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    
    // 积极/开心类表情 - 使用 monkey_eye_happy (笑眼)
    gif_emoji_collection->AddEmoji("happy", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("laughing", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("funny", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("loving", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("confident", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("winking", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("cool", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("delicious", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("kissy", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("silly", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("good", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));
    gif_emoji_collection->AddEmoji("ok", new LvglRawImage((void*)monkey_eye_happy_left.data, monkey_eye_happy_left.data_size));

    // 悲伤类表情 - 使用 monkey_eye_sad (难过眼)
    gif_emoji_collection->AddEmoji("sad", new LvglRawImage((void*)monkey_eye_sad_left.data, monkey_eye_sad_left.data_size));
    gif_emoji_collection->AddEmoji("crying", new LvglRawImage((void*)monkey_eye_sad_left.data, monkey_eye_sad_left.data_size));
    
    // 愤怒/搞怪类表情 - 使用 monkey_eye_calm (可以后续替换为专门的愤怒眼)
    gif_emoji_collection->AddEmoji("anger", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("angry", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    
    // 惊讶类表情 - 使用 monkey_eye_calm
    gif_emoji_collection->AddEmoji("scare", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("surprised", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("shocked", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    
    // 思考/困惑类表情 - 使用 monkey_eye_calm
    gif_emoji_collection->AddEmoji("buxue", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("thinking", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("confused", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    gif_emoji_collection->AddEmoji("embarrassed", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));

    // 默认/启动图标映射 - 使用 monkey_eye_calm
    gif_emoji_collection->AddEmoji("microchip_ai", new LvglRawImage((void*)monkey_eye_calm_left.data, monkey_eye_calm_left.data_size));
    ESP_LOGI(TAG, "Added emojis: calm for neutral/default, happy for positive, sad for negative");


    
    // 将 GIF 表情集合添加到主题中
    auto& theme_manager = LvglThemeManager::GetInstance();
    auto light_theme = theme_manager.GetTheme("light");
    auto dark_theme = theme_manager.GetTheme("dark");
    
    if (light_theme != nullptr) {
        light_theme->set_emoji_collection(gif_emoji_collection);
    }
    if (dark_theme != nullptr) {
        dark_theme->set_emoji_collection(gif_emoji_collection);
    }
    
    // 设置默认表情为 monkey_eye_calm (眼睛动画)
    SetEmotion("staticstate");
    
    ESP_LOGI(TAG, "双眼 GIF 表情初始化完成");
}

void DualEyeDisplay::SetEmotion(const char* emotion) {
    // 停止当前 GIF 动画
    if (gif_controller_) {
        DisplayLockGuard lock(this);
        gif_controller_->Stop();
        gif_controller_.reset();
    }
    
    if (emoji_image_ == nullptr) {
        return;
    }

    auto emoji_collection = static_cast<LvglTheme*>(current_theme_)->emoji_collection();
    auto image = emoji_collection != nullptr ? emoji_collection->GetEmojiImage(emotion) : nullptr;
    
    if (image == nullptr) {
        ESP_LOGW(TAG, "未找到表情: %s", emotion);
        return;
    }

    DisplayLockGuard lock(this);
    
    if (image->IsGif()) {
        // 创建 GIF 控制器
        gif_controller_ = std::make_unique<LvglGif>(image->image_dsc());
        
        if (gif_controller_->IsLoaded()) {
            // 获取 GIF 尺寸
            uint16_t gif_width = gif_controller_->width();
            uint16_t gif_height = gif_controller_->height();
            
            ESP_LOGI(TAG, "加载 GIF: %s, 尺寸: %dx%d, 屏幕: %dx%d", 
                     emotion, gif_width, gif_height, width_, height_);
            
            // 计算缩放比例，使 GIF 适应屏幕
            // LVGL 缩放: 256 = 100%, 512 = 200%, 128 = 50%
            int scale_x = (256 * width_) / gif_width;
            int scale_y = (256 * height_) / gif_height;
            int scale = (scale_x < scale_y) ? scale_x : scale_y;  // 取较小值保持比例
            
            // 设置帧回调
            gif_controller_->SetFrameCallback([this]() {
                lv_image_set_src(emoji_image_, gif_controller_->image_dsc());
            });
            
            // 设置初始帧
            lv_image_set_src(emoji_image_, gif_controller_->image_dsc());
            
            // 设置缩放
            lv_image_set_scale(emoji_image_, scale);
            
            // 居中显示
            lv_obj_align(emoji_image_, LV_ALIGN_CENTER, 0, 0);
            
            // 启动动画
            gif_controller_->Start();
            
            // 显示 GIF
            lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
            if (emoji_label_ != nullptr) {
                lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
            }
            
            ESP_LOGI(TAG, "GIF 动画已启动, 缩放: %d%%", (scale * 100) / 256);
        } else {
            ESP_LOGE(TAG, "加载 GIF 失败: %s", emotion);
            gif_controller_.reset();
        }
    } else {
        // 静态图片
        auto img_dsc = image->image_dsc();
        lv_image_set_src(emoji_image_, img_dsc);
        
        // 计算缩放
        if (img_dsc->header.w > 0 && img_dsc->header.h > 0) {
            int scale_x = (256 * width_) / img_dsc->header.w;
            int scale_y = (256 * height_) / img_dsc->header.h;
            int scale = (scale_x < scale_y) ? scale_x : scale_y;
            lv_image_set_scale(emoji_image_, scale);
        }
        
        lv_obj_align(emoji_image_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_remove_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
        if (emoji_label_ != nullptr) {
            lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}
