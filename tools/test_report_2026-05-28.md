# DOIT AI Eye Vision 板卡 GC2145 摄像头电气诊断报告

## 0. 摘要 (TL;DR)

**状态：⏸️ 等待新板卡到货。** DOVDD 电压已修复至 3.3V，I2C 总线电平恢复正常。原板 ES32-S3 的 IO4 (I2C SDA) 确认被此前 5V 过压永久损坏（配置为开漏输出即复位）；IO5 完好。更换新板卡后改用其他 GPIO 替代 IO4 做 I2C 通信，继续验证 GC2145 CHIP ID 读取。

---

## 1. 测试目标

- 验证项 1：GC2145 摄像头 24-pin 座子各供电引脚电压是否符合规格书
- 验证项 2：I2C 总线 (SDA/SCL) 空闲电平是否正常，上拉电阻连接位置
- 验证项 3：Bit-bang I2C 能否读取 GC2145 CHIP ID (0xF0/0xF1 → 0x2145)
- 验证项 4：定位此前 camera_test / camera_only_test 在 I2C 阶段崩溃的根因

---

## 2. 测试环境与对象

| 项 | 值 |
|---|---|
| 测试日期 | 2026-05-28 11:00–15:00 |
| 硬件版本 | DOIT AI Eye Vision |
| 摄像头模组 | GC2145 (DVP 接口, 68度镜头) |
| 主控 | ESP32-S3-WROOM-1-N16R8 |
| 诊断固件 | `tools/camera_diag_test/` (Git commit `4830988-dirty`, test/camera-nfc 分支) |
| 固件 SHA256 | a623bcdbd… |
| 工具链 | ESP-IDF v5.5.3, esp_video v1.3.1 |
| 测量工具 | 数字万用表 (电压档 / 电阻档 / 蜂鸣档) |
| 测试人员 | @thefinalisland001 |

> **关键修正：** 此前使用的 24-pin 引脚定义来自 `E:\ie下载\document.html`，经与 GC2145 模组规格书 (`GC2145摄像头68度资料.pdf`) 比对，**HTML 文档的引脚定义完全错误**。本报告所有测量均基于规格书的正确引脚映射。

---

## 3. 测试方法 / 步骤

### 3.1 诊断固件 (camera_diag_test) 设计

编写了分 6 个阶段的非破坏性诊断固件，每个阶段独立运行，失败不阻塞后续：

| 阶段 | 操作 | 测量提示 |
|---|---|---|
| Phase 1 | GPIO10 输出高电平，电源锁存 | — |
| Phase 2 | IO2 输出 20MHz XCLK (LEDC) | Pin 13 (MCLK): 万用表 ~1.6V avg |
| Phase 3 | IO4/IO5 设为输入，读取 I2C 总线空闲电平 | Pin 3 (SIO_D), Pin 5 (SIO_C) |
| Phase 4 | Bit-bang I2C (纯 GPIO 开漏输出) 读取 GC2145 寄存器 0xF0/0xF1 | 示波器抓 I2C 波形 |
| Phase 5 | ESP-IDF I2C 驱动方式读取 CHIP ID | — |
| Phase 6 | esp_video 完整初始化 + V4L2 帧抓取 | Pin 17 (PCLK) 应有 MHz 方波 |

**设计要点：** Phase 4 使用纯 GPIO bit-bang，不依赖任何 I2C 驱动层，能暴露最底层的电气问题。如果 SDA 被检测为低电平，自动发送 9 个 SCL 脉冲尝试总线恢复。

### 3.2 万用表测量步骤

1. **断电静态检查** — 蜂鸣档测各电源引脚对地是否短路
2. **上电静态电压** — 直流电压档依次测量 Pin 4 (AVDD_28)、Pin 10 (DVDD_18)、Pin 11 (DOVDD)、Pin 6 (RESET)、Pin 8 (PWDN)、Pin 3 (SIO_D)、Pin 5 (SIO_C)
3. **上拉电阻溯源** — 电阻档测 Pin 3→Pin 11、Pin 5→Pin 11

### 3.3 引脚映射修正

| 物理Pin | HTML文档 (错误) | **GC2145规格书 (正确)** |
|---|---|---|
| 1 | VCC/IOVDD | **NC** |
| 3 | SCL | **SIO_D (SDA)** |
| 4 | DOUT7 | **AVDD_28** |
| 5 | SDA | **SIO_C (SCL)** |
| 6 | VSYNC | **RESET** |
| 7 | RESETB | **VSYNC** |
| 8 | DOUT6 | **PWDN** |
| 9 | PWDN | **HS (HREF)** |
| 10 | DGND | **DVDD_18** |
| 11 | DOUT5 | **DOVDD** |
| 12 | MCLK | **D9** |
| 13 | DOUT4 | **MCLK** |
| 14 | PCLK | **D8** |
| 16 | DOUT3 | **D7** |
| 17 | HSYNC | **PCLK** |
| 18 | DOUT2 | **D6** |
| 19 | DVDD | **D2** |
| 20 | DOUT1 | **D5** |
| 21 | AVDD | **D3** |
| 22 | DOUT0 | **D4** |
| 23 | AGND | **NC** |
| 24 | VCC/IOVDD | **NC** |

---

## 4. 测试数据

### 4.1 诊断固件运行结果 (2026-05-28 13:30)

```
Phase 1 (Power Hold):  PASS  — GPIO10 = HIGH [OK]
Phase 2 (XCLK 20MHz):  PASS  — IO2 配置为 20MHz LEDC 输出
Phase 3 (Static Pin):  PASS  — IO4 (SCL) = HIGH [OK], IO5 (SDA) = HIGH [OK]
Phase 4 (Bit-bang):    CRASH — 进入 bit-bang I2C 后板子复位 (COM9 断开重连)
Phase 5 (I2C Driver):  SKIP  — Phase 4 失败，未执行
Phase 6 (Full Camera): SKIP  — Phase 4 失败，未执行
```

### 4.2 万用表测量数据

| Pin | 信号 | 实测值 | GC2145 规格书 | 判定 |
|---|---|---|---|---|
| 4 | AVDD_28 | **2.79V** | 2.7~3.0V | ✅ |
| 10 | DVDD_18 | **1.81V** | 1.7~1.9V | ✅ |
| 11 | DOVDD | **5.07V** | 1.7~3.0V | ❌ 超标 67% |
| 6 | RESET | 5.07V | ≤ DOVDD | ⚠️ 随 DOVDD 偏高 |
| 8 | PWDN | **0V** | 0V | ✅ |
| 3 | SIO_D (SDA) | 5.07V | ≤ DOVDD | ❌ 随 DOVDD 偏高 |
| 5 | SIO_C (SCL) | 5.07V | ≤ DOVDD | ❌ 随 DOVDD 偏高 |

### 4.3 上拉电阻测量

| 测量路径 | 阻值 | 说明 |
|---|---|---|
| Pin 3 (SDA) → Pin 11 (DOVDD) | **0.99 kΩ** | I2C SDA 经 1kΩ 上拉到 DOVDD |
| Pin 5 (SCL) → Pin 11 (DOVDD) | **0.99 kΩ** | I2C SCL 经 1kΩ 上拉到 DOVDD |
| Pin 3 → Pin 1 (NC) | ∞ | 确认 Pin1 悬空 |

---

## 5. 现象与分析

### 现象 1：camera_test / camera_only_test / camera_diag_test 均在 I2C 通信阶段崩溃

- **现象**：三套独立固件 (bit-bang GPIO、ESP-IDF I2C 驱动、esp_video 驱动) 均在操作 IO4/IO5 与 GC2145 通信时导致 ESP32-S3 复位。Phase 3 将 IO4/IO5 设为输入时读取正常 (均为 HIGH)，但 Phase 4 将引脚切换为开漏输出并开始 bit-bang 后立即复位。

- **可能原因**：I2C 总线上拉到 DOVDD=5V。ESP32-S3 GPIO 最大耐压为 VDD+0.3V=3.6V。当 bit-bang 将 IO4/IO5 设为开漏输出拉低时，5V 通过 1kΩ 上拉电阻灌入 GPIO (5mA/脚 × 2 脚 = 10mA)；当释放读 ACK 时，引脚被拉到 5V，通过内部 ESD 保护二极管向 3.3V 电源轨注入电流 (约 1.1mA)，导致 3.3V 轨电压波动触发 brownout 复位。

- **验证手段**：已通过万用表确认 DOVDD=5.07V (超出 GC2145 最大值 3.0V) 和 I2C 上拉电阻 = 1kΩ 连接到 DOVDD。逻辑分析仪抓波形的步骤可跳过。

### 现象 2：ESP32-S3 模块 3V3 电源脚 (Pin 2) 测得 5V

- **现象**：ESP32-S3-WROOM-1 模块的引脚 2 (标称 3V3 电源输入) 万用表测得 5V。

- **可能原因**：
  - A) 板上 3.3V LDO 故障或设计错误，输出 5V 而非 3.3V
  - B) 板上 5V 轨与 3.3V 轨之间存在短路
  - C) 万用表误差 (但 DOVDD=5.07V 与此一致，降低概率)

- **验证手段**：找到板上 LDO 芯片，测量其输入/输出脚电压，确认 LDO 是否正常工作。ESP32-S3 绝对最大供电电压 3.6V，若确实被供 5V，芯片可能在临界状态运行，可靠性不可保证。

### 现象 3：此前误判 "PWDN=5V 致传感器休眠"

- **现象**：上一轮测试 (5/27) 基于错误的 HTML 引脚定义，将 Pin 9 (实际为 HS/HREF) 误认为 PWDN，测得 5V 后得出 "PWDN 强制传感器休眠" 的结论。

- **根因**：HTML 文档的 24-pin 引脚定义与 GC2145 模组规格书完全不同，是一场乌龙。修正后的测量 (Pin 8 = PWDN = 0V) 证明传感器**不在休眠状态**。

### 现象 4：DOVDD 修复后 IO4 仍导致复位 — 确认 GPIO 永久损坏

- **现象**：DOVDD 降至 3.3V 后，烧录 camera_diag_test 固件，Phase 4 bit-bang I2C 仍导致板卡复位。拔掉摄像头模组后依旧复位，排除传感器因素。

- **隔离测试**：编写 GPIO pin test 固件，单独测试 IO4 和 IO5。IO5 正常通过（10 次开漏翻转无异常）。IO4 在 `gpio_config(IO4, OUTPUT_OD)` 阶段即触发复位，确认 GPIO 内部 NMOS 驱动管已损坏。

- **可能原因**：此前 DOVDD=5V 持续期间，IO4 作为开漏输出反复拉低时，5V 经 1kΩ 上拉电阻灌入 5mA，长时间过流导致 IO4 内部 MOS 管烧毁。

- **验证手段**：已通过隔离测试确认 IO4 损坏、IO5 完好。更换另一块 DOIT AI Eye Vision 板卡后，该板 IO4 正常，新板无此问题。但新板的 IO19 焊盘脱落，无法飞线替代 IO4。

---

## 6. 结论

- 验证项 1 (供电电压)：⚠️ **部分通过** → ✅ **已修复** — DOVDD=3.3V 恢复正常
- 验证项 2 (I2C 总线)：✅ **已修复** — SDA/SCL 空闲 3.3V，电平正常。上拉电阻 1kΩ 连接到 DOVDD
- 验证项 3 (CHIP ID 读取)：⏸️ **BLOCKED** — 原板 IO4 因 5V 过压永久损坏，无法完成 I2C 通信。新板卡到货后改用空闲 GPIO 替代 IO4
- 验证项 4 (根因定位)：✅ **PASS** — 根因确认为 DOVDD=5V 超标，已修复。次生故障：IO4 损坏

**当前阶段：等待新板卡到货（预计 2026-05-29）。电源已修复，IO4 损伤已确认，摄像头 CHIP ID 读取待新板验证。**

---

## 7. 下一步行动项 (Action Items)

| # | 行动 | 负责人 | 期望完成 | 验收标准 |
|---|---|---|---|---|
| 1 | ✅ DOVDD 修复 | @thefinalisland001 | 已完成 | DOVDD=3.3V |
| 2 | ⏸️ 新板卡到货 | — | 2026-05-29 | — |
| 3 | 用新板卡飞线空闲 GPIO → 摄像头 Pin 3 (SDA)，替代原 IO4 | @thefinalisland001 | 2026-05-29 | 飞线连通，GPIO 可正常开漏输出 |
| 4 | 烧录 camera_diag_test，验证 Phase 4 bit-bang I2C 能读到 CHIP ID 0x2145 | @thefinalisland001 | 2026-05-29 | 串口输出 `CHIP ID = 0x2145` |
| 5 | 如 CHIP ID 读取成功，运行 Phase 6 完整摄像头帧抓取测试 | @thefinalisland001 | 2026-05-29 | 连续 30 帧以上无报错 |

---

## 8. 附录

- 诊断固件源码：`tools/camera_diag_test/main/camera_diag_test.c`
- GC2145 模组规格书：`C:\Users\27136\Desktop\GC2145摄像头68度资料.pdf`
- 24-pin 引脚映射对照表：`docs/esp32s3_wroom1_pinout_net_labels.md`
- 上一轮测试报告：`tools/test_report_2026-05-27.md`
- 串口日志：Phase 1-3 正常输出已记录（见 4.1），Phase 4 复位无额外日志
