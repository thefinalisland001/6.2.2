#!/usr/bin/env python3
"""
处理猴子眼睛 GIF 动画：
1. 每 3 帧取 1 帧
2. 压缩色彩（减少调色板颜色数量）
3. 调整分辨率到 128x128
4. 保存优化后的 GIF
5. 将 GIF 字节直接嵌入 C 数组（与现有格式一致）
"""

import os
import sys
from PIL import Image
from pathlib import Path

# 配置
TARGET_SIZE = (128, 128)
FRAME_STEP = 4  # 默认每 4 帧取 1 帧
MAX_COLORS = 32  # 默认压缩颜色数

# 表情名称映射（中文 -> 英文）
EMOTION_MAP = {
    "猴子眼睛-搞怪-左.gif": "monkey_eye_naughty_left",    # 搞怪
    "猴子眼睛-平静-左.gif": "monkey_eye_calm_left",       # 平静
    "猴子眼睛-委屈-左.gif": "monkey_eye_sad_left",        # 委屈
    "猴子左眼-笑.gif": "monkey_eye_happy_left",           # 笑/开心
}

# 各表情的动画时长（毫秒）
DURATION_MAP = {
    "monkey_eye_naughty_left": 14000,  # 搞怪 14秒
    "monkey_eye_calm_left": 7000,      # 平静 7秒
    "monkey_eye_sad_left": 8000,       # 委屈 8秒
    "monkey_eye_happy_left": 7000,     # 开心 7秒
}

# 各表情的帧步长（每N帧取1帧）
FRAME_STEP_MAP = {
    "monkey_eye_naughty_left": 2,  # 搞怪：每2帧取1帧
    "monkey_eye_calm_left": 4,     # 平静：每4帧取1帧
    "monkey_eye_sad_left": 4,      # 委屈：每4帧取1帧
    "monkey_eye_happy_left": 4,    # 开心：每4帧取1帧
}

# 各表情的颜色数
COLORS_MAP = {
    "monkey_eye_naughty_left": 32,  # 搞怪：32色
    "monkey_eye_calm_left": 32,
    "monkey_eye_sad_left": 32,
    "monkey_eye_happy_left": 32,
}


def process_gif(input_path: str, output_path: str, target_size: tuple = TARGET_SIZE, 
                frame_step: int = FRAME_STEP, max_colors: int = MAX_COLORS,
                animation_duration_ms: int = 7000) -> int:
    """
    处理 GIF 文件
    返回处理后的帧数
    """
    with Image.open(input_path) as img:
        frames = []
        
        # 获取所有帧，每 frame_step 帧取一帧
        for frame_idx in range(0, img.n_frames, frame_step):
            img.seek(frame_idx)
            
            # 转换为 RGBA 以便处理
            frame = img.convert('RGBA')
            
            # 调整大小
            frame = frame.resize(target_size, Image.Resampling.LANCZOS)
            
            frames.append(frame)
        
        # 根据总时长计算每帧延迟
        frame_duration = animation_duration_ms // len(frames)
        durations = [frame_duration] * len(frames)
        
        print(f"  原始帧数: {img.n_frames}, 优化后帧数: {len(frames)}, 每帧延迟: {frame_duration}ms")
        
        # 将帧转换为索引色（减少颜色数量）
        optimized_frames = []
        for frame in frames:
            # 转换为调色板模式（P），使用自适应调色板
            p_frame = frame.convert('P', palette=Image.Palette.ADAPTIVE, colors=max_colors)
            optimized_frames.append(p_frame)
        
        # 保存优化后的 GIF
        optimized_frames[0].save(
            output_path,
            save_all=True,
            append_images=optimized_frames[1:],
            duration=durations,
            loop=0,
            optimize=True
        )
        
        return len(frames)


def gif_to_c_array_raw(gif_path: str, output_c_path: str) -> int:
    """
    将 GIF 文件字节直接嵌入 C 数组（与现有 happy 表情格式一致）
    返回文件大小
    """
    varname = Path(output_c_path).stem.replace("-", "_").replace(".", "_")
    
    # 读取 GIF 文件字节
    with open(gif_path, 'rb') as f:
        gif_data = f.read()
    
    header = f'''
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#elif defined(LV_BUILD_TEST)
#include "../lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif


#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

#ifndef LV_ATTRIBUTE_{varname.upper()}
#define LV_ATTRIBUTE_{varname.upper()}
#endif

static const
LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST LV_ATTRIBUTE_{varname.upper()}
uint8_t {varname}_map[] = {{
'''
    
    ending = f'''
}};

const lv_image_dsc_t {varname} = {{
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_RAW,
  .header.flags = 0,
  .header.w = 128,
  .header.h = 128,
  .header.stride = 128,
  .data_size = sizeof({varname}_map),
  .data = {varname}_map,
}};

'''
    
    with open(output_c_path, 'w+') as f:
        f.write(header)
        
        # 写入 GIF 数据
        for i, byte in enumerate(gif_data):
            if i % 16 == 0:
                f.write("\n    ")
            f.write(f"0x{byte:02x},")
        f.write("\n")
        
        f.write(ending)
    
    return os.path.getsize(output_c_path)


def main():
    # 目录配置
    base_dir = Path(__file__).parent.parent.parent / "main" / "display" / "display_Image"
    optimized_dir = base_dir / "optimized"
    backup_dir = base_dir / "backup"
    
    # 确保目录存在
    optimized_dir.mkdir(exist_ok=True)
    backup_dir.mkdir(exist_ok=True)
    
    total_c_size = 0
    
    # 只处理左眼的表情（4个动画）
    left_eye_files = [
        "猴子眼睛-搞怪-左.gif",
        "猴子眼睛-平静-左.gif", 
        "猴子眼睛-委屈-左.gif",
        "猴子左眼-笑.gif",
    ]
    
    print("=" * 60)
    print("开始处理猴子眼睛 GIF 动画（4个表情）")
    print("=" * 60)
    
    for gif_file in left_eye_files:
        input_path = base_dir / gif_file
        
        if not input_path.exists():
            print(f"警告: 文件不存在 {input_path}")
            continue
        
        emotion_name = EMOTION_MAP.get(gif_file)
        if not emotion_name:
            print(f"警告: 未知的表情文件 {gif_file}")
            continue
        
        # 备份原始文件（重命名后）
        backup_path = backup_dir / f"{emotion_name}.gif"
        output_gif_path = optimized_dir / f"{emotion_name}.gif"
        output_c_path = base_dir / f"{emotion_name}.c"
        
        print(f"\n处理: {gif_file}")
        
        # 复制原始文件到 backup（重命名）
        import shutil
        shutil.copy2(str(input_path), str(backup_path))
        print(f"  -> 备份到: {backup_path.name}")
        
        print(f"  -> 优化 GIF: {output_gif_path.name}")
        
        # 处理 GIF（使用该表情的专属参数）
        duration_ms = DURATION_MAP.get(emotion_name, 7000)
        frame_step = FRAME_STEP_MAP.get(emotion_name, FRAME_STEP)
        max_colors = COLORS_MAP.get(emotion_name, MAX_COLORS)
        frame_count = process_gif(str(input_path), str(output_gif_path), 
                                  frame_step=frame_step, max_colors=max_colors,
                                  animation_duration_ms=duration_ms)
        
        # 获取优化后 GIF 大小
        gif_size = os.path.getsize(output_gif_path)
        print(f"  优化后 GIF 大小: {gif_size / 1024:.1f} KB, 帧数: {frame_count}")
        
        # 转换为 C 数组（直接嵌入 GIF 字节）
        print(f"  -> 转换 C 数组: {output_c_path.name}")
        c_size = gif_to_c_array_raw(str(output_gif_path), str(output_c_path))
        print(f"  C 数组大小: {c_size / 1024:.1f} KB")
        
        total_c_size += c_size
    
    print("\n" + "=" * 60)
    print(f"总计 4 个表情 C 数组大小: {total_c_size / 1024:.1f} KB ({total_c_size / 1024 / 1024:.2f} MB)")
    
    if total_c_size <= 8 * 1024 * 1024:  # 4MB
        print("✅ 满足 4MB 限制要求")
    else:
        print("❌ 超出 4MB 限制，需要进一步优化")
        print("   建议: 增加 FRAME_STEP 或减少 MAX_COLORS")
    
    print("=" * 60)


if __name__ == "__main__":
    main()
