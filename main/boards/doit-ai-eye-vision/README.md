# DOIT AI Eye Vision 板级配置移植说明


## 板级信息

- **板级名称**: doit-ai-eye-vision
- **目标芯片**: ESP32-S3

## 已完成的移植工作

### 1. 目录结构
- 创建了板级配置目录 `xiaozhi-esp32/main/boards/doit-ai-eye-vision/`
- 创建了必要的配置文件

### 2. 配置文件

#### `config.h`
- 移植了所有 GPIO 引脚定义
- 移植了 LCD 显示配置（GC9A01 双屏）
- 移植了摄像头引脚配置
- 移植了 ML307 4G 模块引脚配置
- 适配了目标项目的配置格式

#### `config.json`
- 创建了板级配置元数据
- 设置了目标芯片为 ESP32-S3

### 3. 板级实现文件

#### `doit-ai-eye-vision.cc`
- 移植了基本的板级类结构
-  适配了 `DualNetworkBoard` 基类
-  实现了 SPI 总线初始化（SPI1 和 SPI2）
-  实现了 GC9A01 显示屏初始化（双屏）
-  适配了 `Esp32Camera` 接口（使用目标项目的新接口）
-  实现了按钮初始化
-  适配了显示系统

### 4. 构建系统配置

#### `Kconfig.projbuild`
-  添加了 `BOARD_TYPE_DOIT_AI_EYE_VISION` 配置选项
-  设置了依赖关系（ESP32-S3）

#### `CMakeLists.txt`
-  添加了板级配置的条件编译
-  配置了字体设置：
  - `BUILTIN_TEXT_FONT`: `font_puhui_basic_20_4`
  - `BUILTIN_ICON_FONT`: `font_awesome_20_4`
  - `DEFAULT_EMOJI_COLLECTION`: `twemoji_64`

## 需要实现的接口（TODO）

以下接口在代码中已用 `// TODO:` 标记，需要根据实际需求实现：

### 1. DualScreenDisplay 类 
**已完成移植**

**位置**: `doit-ai-eye-vision.cc` 第 185 行

**状态**:  **已完成移植**

**实现说明**:
- 已在 `lcd_display.h` 中添加 `DualScreenDisplay` 类声明
- 已在 `lcd_display.cc` 中实现 `DualScreenDisplay` 类
- 使用第一个屏幕（panel1）作为主显示进行 LVGL 初始化
- 第二个屏幕（panel2）的句柄已保存，可供将来使用（如魔眼显示）
- 在 `doit-ai-eye-vision.cc` 中使用 `DualScreenDisplay` 替代单屏显示

### 2. VbAduioCodec 

**位置**: `doit-ai-eye-vision.cc` 第 26-28 行，第 61-92 行

**当前状态**: 
- 使用 `NoAudioCodecSimplex` 作为占位符
- 所有音频编解码器相关功能被注释


### 3. TouchButton 类
 **已完成移植**

**位置**: `xiaozhi-esp32/main/boards/common/touch_button.h` 和 `touch_button.cc`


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

### 4. 物联网初始化 

**位置**: `doit-ai-eye-vision.cc` 第 260 行

**问题**: 源项目使用了 `iot::ThingManager`，需要检查目标项目是否有类似功能

**当前状态**: 
- 相关代码已注释

**需要检查**:
- 目标项目是否有物联网设备管理功能
- 是否需要移植 `iot::ThingManager` 相关代码


### 5. 音频编解码器唤醒词回调 

**位置**: `doit-ai-eye-vision.cc` 第 268-277 行

**问题**: 需要 `VbAduioCodec` 的 `OnWakeUp` 方法

**当前状态**: 
- 唤醒词回调代码已注释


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


## 移植参考

### 相关源文件
- `ESPS3_AI_EYE_Vision_1/main/display/lcd_display.h` - DualScreenDisplay 类定义
- `ESPS3_AI_EYE_Vision_1/main/audio_codecs/vb6824_audio_codec.h` - VB6824 音频编解码器
- `ESPS3_AI_EYE_Vision_1/main/boards/doit-ai-eye-vision/doit-ai-01-kit-lcd.cc` - 原始实现



