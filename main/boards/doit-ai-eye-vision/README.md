# DOIT AI Eye Vision 板级配置移植说明

## 概述

本文档说明了将 `ESPS3_AI_EYE_Vision_1` 项目中的 `doit-ai-eye-vision` 板级配置移植到 `xiaozhi-esp32` 项目的过程和状态。

## 板级信息

- **板级名称**: doit-ai-eye-vision
- **目标芯片**: ESP32-S3
- **功能特性**: 
  - 双屏显示（小智+魔眼）
  - ML307 4G 模块支持
  - 摄像头支持
  - 音频编解码器（VB6824）

## 已完成的移植工作

### 1. 目录结构
- ? 创建了板级配置目录 `xiaozhi-esp32/main/boards/doit-ai-eye-vision/`
- ? 创建了必要的配置文件

### 2. 配置文件

#### `config.h`
- ? 移植了所有 GPIO 引脚定义
- ? 移植了 LCD 显示配置（GC9A01 双屏）
- ? 移植了摄像头引脚配置
- ? 移植了 ML307 4G 模块引脚配置
- ? 适配了目标项目的配置格式

#### `config.json`
- ? 创建了板级配置元数据
- ? 设置了目标芯片为 ESP32-S3

### 3. 板级实现文件

#### `doit-ai-eye-vision.cc`
- ? 移植了基本的板级类结构
- ? 适配了 `DualNetworkBoard` 基类
- ? 实现了 SPI 总线初始化（SPI1 和 SPI2）
- ? 实现了 GC9A01 显示屏初始化（双屏）
- ? 适配了 `Esp32Camera` 接口（使用目标项目的新接口）
- ? 实现了按钮初始化
- ? 适配了显示系统（暂时使用单屏作为占位符）

### 4. 构建系统配置

#### `Kconfig.projbuild`
- ? 添加了 `BOARD_TYPE_DOIT_AI_EYE_VISION` 配置选项
- ? 设置了依赖关系（ESP32-S3）

#### `CMakeLists.txt`
- ? 添加了板级配置的条件编译
- ? 配置了字体设置：
  - `BUILTIN_TEXT_FONT`: `font_puhui_basic_20_4`
  - `BUILTIN_ICON_FONT`: `font_awesome_20_4`
  - `DEFAULT_EMOJI_COLLECTION`: `twemoji_64`

## 需要实现的接口（TODO）

以下接口在代码中已用 `// TODO:` 标记，需要根据实际需求实现：

### 1. DualScreenDisplay 类 ??

**位置**: `doit-ai-eye-vision.cc` 第 175-185 行

**问题**: 目标项目 `xiaozhi-esp32` 没有 `DualScreenDisplay` 类

**当前状态**: 
- 使用单屏 `SpiLcdDisplay` 作为占位符
- 双屏硬件初始化已完成，但显示系统只使用第一个屏幕

**需要实现**:
```cpp
// 需要实现 DualScreenDisplay 类或使用替代方案
// 参考源项目: ESPS3_AI_EYE_Vision_1/main/display/lcd_display.h
class DualScreenDisplay : public LcdDisplay {
    // 需要实现双屏同步显示逻辑
};
```

**建议方案**:
1. 从源项目移植 `DualScreenDisplay` 类
2. 或者修改为使用两个独立的 `SpiLcdDisplay` 实例
3. 或者实现自定义的双屏显示包装类

### 2. VbAduioCodec (VB6824 音频编解码器) ??

**位置**: `doit-ai-eye-vision.cc` 第 26-28 行，第 61-92 行

**问题**: 目标项目没有 `VbAduioCodec` 类

**当前状态**: 
- 使用 `NoAudioCodecSimplex` 作为占位符
- 所有音频编解码器相关功能被注释

**需要实现的方法**:
```cpp
class VbAduioCodec : public AudioCodec {
    bool InOtaMode(int mode);  // 检查是否在 OTA 模式
    int OtaStart(int mode);    // 启动 OTA 模式
    void OnWakeUp(std::function<void(const std::string&)> callback);  // 唤醒词回调
    // ... 其他方法
};
```

**建议方案**:
1. 从源项目移植 `vb6824_audio_codec.h` 和 `vb6824_audio_codec.cc`
2. 或者使用目标项目中其他可用的音频编解码器（如 ES8311, ES8374 等）
3. 或者实现 VB6824 的驱动接口

### 3. TouchButton 类 ?

**位置**: `xiaozhi-esp32/main/boards/common/touch_button.h` 和 `touch_button.cc`

**状态**: ? **已完成移植**

**实现说明**:
- 已从源项目移植 `TouchButton` 类到目标项目
- 适配了目标项目的接口：
  - `app.OnTouch()` → `app.ToggleChatState()`
  - `app.ResetWifiConfiguration()` → `wifi_board.EnterWifiConfigMode()`
- 支持双网络板（DualNetworkBoard）的 WiFi 配置模式进入
- 触摸按钮配置：
  - TP4 (GPIO14) - 触摸按钮 1
  - TP3 (GPIO13) - 触摸按钮 2
  - 长按时间：3秒
  - 灵敏度：0.1

**功能**:
- 短按：切换聊天状态（ToggleChatState）
- 长按：进入 WiFi 配置模式（EnterWifiConfigMode）

### 4. 物联网初始化 ??

**位置**: `doit-ai-eye-vision.cc` 第 260 行

**问题**: 源项目使用了 `iot::ThingManager`，需要检查目标项目是否有类似功能

**当前状态**: 
- 相关代码已注释

**需要检查**:
- 目标项目是否有物联网设备管理功能
- 是否需要移植 `iot::ThingManager` 相关代码

### 5. LCD 互斥锁 ??

**位置**: `doit-ai-eye-vision.cc` 第 50-59 行（已注释）

**问题**: 源项目使用了 `lcd_mutex` 来保护双屏访问

**当前状态**: 
- 互斥锁初始化代码已注释

**需要实现**:
- 如果使用双屏显示，需要实现互斥锁保护
- 如果只使用单屏，可以忽略

### 6. 音频编解码器唤醒词回调 ??

**位置**: `doit-ai-eye-vision.cc` 第 268-277 行

**问题**: 需要 `VbAduioCodec` 的 `OnWakeUp` 方法

**当前状态**: 
- 唤醒词回调代码已注释

**需要实现**:
- 实现 `VbAduioCodec` 后，取消注释并测试唤醒词功能

## 硬件配置

### GPIO 引脚配置

#### ML307 4G 模块
- TX: GPIO_NUM_12
- RX: GPIO_NUM_11

#### 音频编解码器（VB6824）
- TX: GPIO_NUM_45
- RX: GPIO_NUM_48

#### LCD 显示屏 1 (SPI1 - 小智)
- SCLK: GPIO_NUM_42
- MOSI: GPIO_NUM_2
- RST: GPIO_NUM_1
- DC: GPIO_NUM_41

#### LCD 显示屏 2 (SPI2 - 魔眼)
- SCLK: GPIO_NUM_38
- MOSI: GPIO_NUM_39
- RST: GPIO_NUM_40
- DC: GPIO_NUM_0

#### 摄像头
- XCLK: GPIO_NUM_16
- SIOD: GPIO_NUM_4
- SIOC: GPIO_NUM_5
- D0-D7: GPIO_NUM_21, 9, 3, 10, 47, 18, 17, 15
- VSYNC: GPIO_NUM_6
- HREF: GPIO_NUM_7
- PCLK: GPIO_NUM_8

## 编译和配置

### 1. 选择板级类型

在 `idf.py menuconfig` 中：
```
Xiaozhi Assistant
  └─> Board Type
      └─> DOIT AI Eye Vision (小智+魔眼)
```

### 2. 编译项目

```bash
cd xiaozhi-esp32
idf.py build
```

### 3. 烧录固件

```bash
idf.py flash
```

## 已知问题和限制

1. **双屏显示**: 当前只使用单屏显示，双屏功能需要实现 `DualScreenDisplay` 类
2. **音频功能**: 使用占位符音频编解码器，需要实现 `VbAduioCodec`
3. **触摸功能**: 触摸按钮功能未实现
4. **OTA 功能**: 音频编解码器的 OTA 功能需要 `VbAduioCodec` 支持

## 移植参考

### 源项目文件位置
- 源项目: `ESPS3_AI_EYE_Vision_1/main/boards/doit-ai-eye-vision/`
- 目标项目: `xiaozhi-esp32/main/boards/doit-ai-eye-vision/`

### 相关源文件
- `ESPS3_AI_EYE_Vision_1/main/display/lcd_display.h` - DualScreenDisplay 类定义
- `ESPS3_AI_EYE_Vision_1/main/audio_codecs/vb6824_audio_codec.h` - VB6824 音频编解码器
- `ESPS3_AI_EYE_Vision_1/main/boards/doit-ai-eye-vision/doit-ai-01-kit-lcd.cc` - 原始实现

## 下一步工作

1. ? 完成基本移植（已完成）
2. ? 实现 `DualScreenDisplay` 类或替代方案
3. ? 移植或实现 `VbAduioCodec` 音频编解码器
4. ? 实现触摸按钮功能（已完成）
5. ? 测试编译和基本功能
6. ? 硬件测试和调试

## 贡献者

- 移植日期: 2025-01-07
- 移植者: AI Assistant

## 许可证

请参考项目的 LICENSE 文件。

