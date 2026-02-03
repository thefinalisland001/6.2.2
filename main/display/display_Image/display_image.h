/**
 * @file display_image.h
 * @brief 双眼显示 GIF 表情资源
 *
 * 四种表情，左右眼共用同一个资源。
 */

#pragma once

#include <libs/gif/lv_gif.h>

#ifdef __cplusplus
extern "C" {
#endif

// 平静表情
LV_IMAGE_DECLARE(monkey_eye_calm_left);

// 开心表情
LV_IMAGE_DECLARE(monkey_eye_happy_left);

// 调皮表情
LV_IMAGE_DECLARE(monkey_eye_naughty_left);

// 悲伤表情
LV_IMAGE_DECLARE(monkey_eye_sad_left);

#ifdef __cplusplus
}
#endif
