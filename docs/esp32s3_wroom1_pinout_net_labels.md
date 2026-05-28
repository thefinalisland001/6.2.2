# ESP32-S3-WROOM-1-N16R8 引脚网络标签对照表 — DOIT AI Eye Vision

## 模块引脚排列 (按嘉立创EDA符号顺序)

### 左侧引脚 (Left Side)

| 模块引脚 | GPIO | 网络标签 | 连接外设 | 备注 |
|---|---|---|---|---|
| 1  | GND | GND | 地 | |
| 2  | 3V3 | +3V3 | 电源 | |
| 3  | EN | EN | 复位 | |
| 4  | IO4 | I2C_SCL | ES8311 / GC2145 / MFRC522 | 共享 I2C 总线 |
| 5  | IO5 | I2C_SDA | ES8311 / GC2145 / MFRC522 | 共享 I2C 总线 |
| 6  | IO6 | I2S_DSDIN | ES8311 DSDIN | JTAG默认功能，代码中gpio_reset_pin |
| 7  | IO7 | I2S_LRCK | ES8311 LRCK | JTAG默认功能，代码中gpio_reset_pin |
| 8  | IO15 | I2S_ASDOUT | ES8311 ASDOUT | |
| 9  | IO16 | I2S_BCLK | ES8311 BCLK/SCLK | |
| 10 | IO17 | I2S_MCLK | ES8311 MCLK | |
| 11 | IO18 | CAM_D2 | GC2145 DVP D2 | |
| 12 | IO8 | CAM_D1 | GC2145 DVP D1 | |
| 13 | IO19 | USB_D- | USB OTG | |
| 14 | IO20 | USB_D+ | USB OTG | |
| 15 | IO3 | LCD_CS2 | ST7735 右眼 CS | 与JTAG复用 |
| 16 | IO46 | BOOT_BTN | 启动按键 | 低电平有效，内部上拉 |
| 17 | IO9 | CAM_D3 / BAT_ADC | GC2145 D3 / 电池ADC | 复用引脚，摄像头初始化后电池检测跳过 |
| 18 | IO10 | PWR_HOLD | 电源锁存 | 高电平保持供电 |
| 19 | IO11 | ML307_TX | 4G模块 TX | |
| 20 | IO12 | ML307_RX | 4G模块 RX | |

### 右侧引脚 (Right Side)

| 模块引脚 | GPIO | 网络标签 | 连接外设 | 备注 |
|---|---|---|---|---|
| 21 | IO13 | CAM_D0 | GC2145 DVP D0 | |
| 22 | IO14 | LCD_SCLK | ST7735 SPI时钟 | 双屏共享 |
| 23 | IO21 | CAM_D4 | GC2145 DVP D4 | |
| 24 | IO47 | LCD_MOSI | ST7735 SPI MOSI | 双屏共享 |
| 25 | IO48 | LCD_RST | ST7735 复位 | 双屏共享，上电拉低150ms |
| 26 | IO45 | NC / IO45 | 未使用 | 可预留测试点 |
| 27 | IO0 | LCD_CS1 | ST7735 左眼 CS | Strapping pin，复位时拉低进下载模式 |
| 28 | IO35 | NC / IO35 | 未使用 (PSRAM OCT) | Octal PSRAM占用 |
| 29 | IO36 | NC / IO36 | 未使用 (PSRAM OCT) | Octal PSRAM占用 |
| 30 | IO37 | NC / IO37 | 未使用 (PSRAM OCT) | Octal PSRAM占用 |
| 31 | IO38 | CAM_D5 | GC2145 DVP D5 | |
| 32 | IO39 | CAM_D6 | GC2145 DVP D6 | |
| 33 | IO40 | CAM_D7 | GC2145 DVP D7 | |
| 34 | IO41 | LCD_DC | ST7735 数据/命令 | 双屏共享 |
| 35 | IO42 | TOUCH_IN | 外部触摸模块 | 高电平有效 |
| 36 | IO1 | CAM_PCLK | GC2145 DVP PCLK | |
| 37 | IO2 | CAM_XCLK | GC2145 DVP XCLK | 20MHz LEDC 输出 |
| 38 | IO43 | CAM_VSYNC | GC2145 DVP VSYNC | |
| 39 | IO44 | CAM_HREF | GC2145 DVP HREF | |
| —  | GND PAD | GND | 底部散热焊盘 | |

---

## 按外设分组的网络标签

### 系统控制
```
PWR_HOLD    → IO10
BOOT_BTN    → IO46
TOUCH_IN    → IO42
```

### 共享 I2C 总线 (I2C_NUM_0)
```
I2C_SCL     → IO4   (ES8311 + GC2145 SCCB + MFRC522)
I2C_SDA     → IO5   (ES8311 + GC2145 SCCB + MFRC522)
```

### ES8311 音频 (I2S)
```
I2S_MCLK    → IO17
I2S_BCLK    → IO16
I2S_LRCK    → IO7
I2S_DSDIN   → IO6
I2S_ASDOUT  → IO15
```

### GC2145 摄像头 (DVP + SCCB)
```
CAM_XCLK    → IO2
CAM_PCLK    → IO1
CAM_VSYNC   → IO43
CAM_HREF    → IO44
CAM_D0      → IO13
CAM_D1      → IO8
CAM_D2      → IO18
CAM_D3      → IO9
CAM_D4      → IO21
CAM_D5      → IO38
CAM_D6      → IO39
CAM_D7      → IO40
```

### ST7735 双LCD (SPI3_HOST)
```
LCD_SCLK    → IO14
LCD_MOSI    → IO47
LCD_RST     → IO48
LCD_DC      → IO41
LCD_CS1     → IO0   (左眼)
LCD_CS2     → IO3   (右眼)
```

### ML307 4G 模块 (UART)
```
ML307_TX    → IO11
ML307_RX    → IO12
```

### 未使用 / 可预留测试点
```
IO45        → 空闲
IO19/IO20   → USB OTG (通常不接)
IO35/IO36/IO37 → Octal PSRAM 占用
```

---

## 嘉立创EDA操作步骤

1. 打开 [lceda.cn](https://lceda.cn) → 新建工程 → 新建原理图
2. 搜索元件 `ESP32-S3-WROOM-1-N16R8`，放置到画布
3. 使用 **网络标签** 工具（快捷键 `N`），依次放置以下标签到对应引脚：

```
IO4  → I2C_SCL
IO5  → I2C_SDA
IO6  → I2S_DSDIN
IO7  → I2S_LRCK
IO10 → PWR_HOLD
IO15 → I2S_ASDOUT
IO16 → I2S_BCLK
IO17 → I2S_MCLK
IO18 → CAM_D2
IO8  → CAM_D1
IO3  → LCD_CS2
IO46 → BOOT_BTN
IO9  → CAM_D3/BAT_ADC
IO11 → ML307_TX
IO12 → ML307_RX
IO13 → CAM_D0
IO14 → LCD_SCLK
IO21 → CAM_D4
IO47 → LCD_MOSI
IO48 → LCD_RST
IO0  → LCD_CS1
IO38 → CAM_D5
IO39 → CAM_D6
IO40 → CAM_D7
IO41 → LCD_DC
IO42 → TOUCH_IN
IO1  → CAM_PCLK
IO2  → CAM_XCLK
IO43 → CAM_VSYNC
IO44 → CAM_HREF
```

4. 对于每个外设，从网络标签引出导线，连接到对应的模块框图
5. I2C 总线要特别注意 — IO4/IO5 分别用 `I2C_SCL` 和 `I2C_SDA`，然后并接到 ES8311、GC2145、MFRC522 三个模块

---

## I2C 总线设备地址

| 设备 | 7-bit 地址 | 备注 |
|---|---|---|
| GC2145 摄像头 | 0x3C | SCCB 接口 |
| MFRC522 NFC | 0x28 | EA=LOW, ADR=000 |
| ES8311 音频 | 0x18 (默认) | ES8311_CODEC_DEFAULT_ADDR |
