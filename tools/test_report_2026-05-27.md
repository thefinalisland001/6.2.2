# DOIT AI Eye Vision 板卡外设测试报告

## 0. 摘要 (TL;DR)

测试 DOIT AI Eye Vision 板卡的 5 个外设模块：GPIO10 电源保持+按键、LCD×2 (ST7735P BOE)、GC2145 摄像头 (esp_video 驱动 / bit-bang I2C 两套固件)、MFRC522 NFC。**GPIO 供电与按键功能正常；双 LCD 显示正常但 PCB 座子接触不良需更换；摄像头两套固件均在 I2C 通信阶段崩溃，根因待定位（摄像头与 NFC 共用 I2C 总线 GPIO4/5，存在总线冲突/硬件故障两种可能）。NFC 待测（被摄像头问题阻塞）。**

## 1. 测试目标

- 验证项 1：GPIO10 电源保持 + GPIO46 按键单击/双击/长按关机逻辑正常
- 验证项 2：双 LCD (CS1=GPIO0, CS2=GPIO3) 均能正确显示彩色图案
- 验证项 3：GC2145 摄像头 I2C 通信正常，能读取 CHIP ID (0x2145)
- 验证项 4：GC2145 摄像头通过 esp_video 驱动完成初始化、格式查询、帧抓取
- 验证项 5：MFRC522 NFC 芯片 I2C 通信正常，能读取 VersionReg 并扫描 ISO14443A 标签

## 2. 测试环境与对象

| 项 | 值 |
|---|---|
| 测试日期 | 2026-05-27 |
| 硬件版本 | DOIT AI Eye Vision  |
| 摄像头 | GC2145 (DVP 接口) |
| LCD | ST7735P BOE 128×128 ×2 |
| NFC | MFRC522 (I2C 地址 0x28) |
| 固件版本 | Git commit `4830988` (test/camera-nfc 分支) |
| 工具链 | `tools/` 目录下 5 个独立测试工程 + `read_serial.py` |


### 被测固件清单

| 测试固件 | 路径 | 通信方式 |
|----------|------|----------|
| io10_power_test | `tools/io10_power_test/` | GPIO |
| lcd_only_test | `tools/lcd_only_test/` | SPI (SPI3_HOST) |
| camera_test | `tools/camera_test/` | GPIO bit-bang I2C (GPIO4/5) |
| camera_only_test | `tools/camera_only_test/` | I2C 驱动 (GPIO4/5) + esp_video |
| nfc_only_test | `tools/nfc_only_test/` | I2C 驱动 (GPIO4/5) + bit-bang 摄像 |

> **关键约束**：摄像头 (GC2145 @ 0x3C) 与 NFC (MFRC522 @ 0x28) 共用 I2C 总线：SDA=GPIO5, SCL=GPIO4。

## 3. 测试方法 / 步骤

### 3.1 GPIO10 电源保持 + 按键测试
1. 烧录 `io10_power_test` 固件，上电
2. 观察串口日志：确认 `GPIO10 is HIGH: power hold enabled`
3. 短按按键（单击）：确认 `GPIO46 single click` 日志
4. 快速连按两次（双击）：确认 `GPIO46 double click` 日志
5. 长按 3 秒以上：确认 `Long press detected: release GPIO10 to power off` 后芯片进入 deep sleep

### 3.2 LCD 显示测试
1. 烧录 `lcd_only_test` 固件，上电
2. 等待 LCD 初始化完成（约 150ms 电源稳定 + 30ms 首帧延迟）
3. 观察两块 LCD 是否显示彩色方块图案
4. 轻触 PCB LCD 座子，观察是否有闪烁/灭屏（接触不良判定）

### 3.3 摄像头 bit-bang I2C 测试 (camera_test)
1. 烧录 `camera_test` 固件，上电
2. 观察串口日志：确认 XCLK 启动，I2C 引脚状态（SDA/SCL 是否被拉低）
3. 若总线正常，确认 ACK 和 CHIP ID 读取结果
4. 预期：`RESULT: PASS — GC2145 camera OK` 且 Chip ID = 0x2145

### 3.4 摄像头 esp_video 驱动测试 (camera_only_test)
1. 烧录 `camera_only_test` 固件，上电
2. 观察串口日志：确认 esp_video_init 完成、V4L2 设备打开、格式查询、帧抓取计数
3. 预期：每秒约 30 帧，`Captured N frames` 日志持续输出

### 3.5 NFC + 摄像头联合探测测试 (nfc_only_test) — 待测
1. 烧录 `nfc_only_test` 固件，上电
2. 先 bit-bang 探测 GC2145，再初始化 I2C 驱动探测 MFRC522
3. 靠近 ISO14443A 卡片，确认 UID 读取

## 4. 测试数据

### 4.1 io10_power_test

| 指标 | 结果 |
|------|------|
| GPIO10 power hold | ✅ 正常拉高 |
| 单击检测 | ✅ 日志 `GPIO46 single click` |
| 双击检测 | ✅ 日志 `GPIO46 double click` |
| 长按关机 | ✅ 日志 `Long press detected` → deep sleep |

原始串口日志：(待补充附件)

### 4.2 lcd_only_test

| 指标 | 结果 |
|------|------|
| SPI 总线初始化 | ✅ 正常 |
| LCD1 (CS=GPIO0) 初始化 | ✅ ST7735 BOE vendor init 完成，图案显示正常 |
| LCD2 (CS=GPIO3) 初始化 | ✅ ST7735 BOE vendor init 完成，图案显示正常 |
| LCD 接触可靠性 | ❌ PCB FPC 座子接触不良，轻触会导致显示异常 |

原始串口日志：(待补充附件)

### 4.3 camera_test (bit-bang I2C)

| 指标 | 结果 |
|------|------|
| XCLK 启动 | (待确认) |
| I2C 总线 SDA/SCL 状态 | (待确认) |
| GC2145 ACK | ❌ 未到达 — I2C 通信阶段崩溃 |
| CHIP ID 读取 | ❌ 未执行 |

原始串口日志：(待补充附件)

### 4.4 camera_only_test (esp_video 驱动)

| 指标 | 结果 |
|------|------|
| Power hold | ✅ |
| esp_video_init | ❌ 未完成 — I2C 通信阶段崩溃 |
| V4L2 open | ❌ 未执行 |
| 帧抓取 | ❌ 未执行 |

原始串口日志：(待补充附件)

### 4.5 nfc_only_test — 待测

因摄像头 I2C 崩溃问题阻塞，未进行完整测试。

## 5. 现象与分析

### 现象 1：camera_test 和 camera_only_test 均在 I2C 通信阶段崩溃

- **现象**：两套独立的固件（一套用 bit-bang GPIO 直接操作 I2C，一套用 ESP-IDF i2c_master 驱动）均在尝试与 GC2145 通信时崩溃。camera_test 不使用任何 I2C 驱动层，仅通过 `gpio_set_level` 操作 GPIO4/5，仍然崩溃，说明问题不在 I2C 驱动层。
- **可能原因 A — I2C 总线硬件冲突**：GPIO4 (SCL) 和 GPIO5 (SDA) 同时连接了 GC2145 (0x3C) 和 MFRC522 (0x28)。如果 MFRC522 将 SDA 强拉到低电平（例如处于未复位状态或故障模式），bit-bang 操作会检测到 SDA 被外部拉低，可能导致逻辑异常甚至硬件短路。camera_test 在 `gc2145_read_chip_id` 中会在启动时检测 SDA=0 并尝试 recovery，但如果 MFRC522 持续拉低总线，recovery 无效。
- **可能原因 B — 摄像头硬件故障**：GC2145 模组本身或 FPC 排线损坏，导致 I2C 引脚对地短路。
- **可能原因 C — PCB 走线问题**：GPIO4/5 在 PCB 上的走线与其他外设（如音频 ES8311）存在隐性冲突（虽然当前测试固件未初始化音频，但芯片默认状态可能影响）。
- **验证手段**：
  1. 硬件断开 MFRC522 模块（移除/飞线断开 I2C 引脚），仅保留 GC2145，重新烧录 camera_test 观察是否仍然崩溃
  2. 用万用表测量 GPIO4、GPIO5 对地阻抗（断电状态），确认是否短路
  3. 用逻辑分析仪抓取 GPIO4/5 上电后的电平变化，确认是否有异常拉低
  4. 断电后单独测量 GC2145 模组的 I2C 引脚阻抗

### 现象 2：LCD PCB 座子接触不良

- **现象**：轻触 LCD FPC 座子时显示异常（闪烁/灭屏）。
- **可能原因**：FPC 连接器多次插拔导致金属触点疲劳或塑料卡扣变形，接触压力不足。
- **验证手段**：已确认座子物理损坏，直接更换。

## 6. 结论

- 验证项 1 (GPIO10 电源+按键)：✅ **PASS** — 单击/双击/长按关机全部正常
- 验证项 2 (双 LCD 显示)：⚠️ **部分通过** — 显示功能正常，但 PCB FPC 座子接触不良需更换
- 验证项 3 (GC2145 bit-bang I2C)：❌ **FAIL** — I2C 通信阶段崩溃，根因待定位
- 验证项 4 (GC2145 esp_video 驱动)：❌ **FAIL** — I2C 通信阶段崩溃，根因待定位
- 验证项 5 (MFRC522 NFC)：⏸️ **BLOCKED** — 被 I2C 总线崩溃阻塞

## 7. 下一步行动项 (Action Items)

| # | 行动 | 负责人 | 期望完成 | 验收标准 |
|---|---|---|---|---|
| 1 | 更换 LCD PCB FPC 座子 | (待指定) | 2026-06-03 | 轻触座子不再导致显示异常 |
| 2 | 硬件断开 MFRC522，单独测 camera_test | (待指定) | 2026-06-03 | camera_test 能读取 CHIP ID=0x2145 不崩溃 |
| 3 | 断电测量 GPIO4/5 对地阻抗 | (待指定) | 2026-06-03 | 确认无短路，阻抗在正常范围 |
| 4 | 用逻辑分析仪抓 GPIO4/5 I2C 上电波形 | (待指定) | 2026-06-03 | 确认总线电平、设备响应时序 |
| 5 | 如硬件无问题，加 esp_backtrace 或 GDB stub 抓崩溃栈 | (待指定) | 2026-06-03 | 定位崩溃精确位置（寄存器级） |

## 8. 附录

- 串口日志文件：(待补充)
- 逻辑分析仪抓图：(待补充)
- LCD 显示效果照片：(待补充)
- 硬件座子损坏照片：(待补充)
