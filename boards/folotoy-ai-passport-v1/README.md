# FoloToy AI Passport 1 代

基于上游开源参考仓 [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport)（MIT 协议）整理并核对的硬件真相速查卡，引脚权威来源为上游 `components/bsp/include/bsp_pins.h`。

## 核心规格

| 子系统 | 芯片 / 规格 | 备注 |
| --- | --- | --- |
| 主控 | `ESP32-C3`（单核 RISC-V） | **8 MB Flash，无 PSRAM**；官方基线 ESP-IDF `5.5.3` |
| 调试 / 烧录 | 原生 USB Serial / JTAG | `GPIO18` / `GPIO19`（须使用支持数据传输的 USB-C 线） |
| 无线 | Wi-Fi 2.4 GHz + BLE | Wi-Fi Station；BLE NimBLE 外设 |
| 传感器（1 代差异） | **无 6 轴 IMU** | 仅体感版 / 2 代在同 I2C 总线挂载 `QMI8658A`（`0x6A` / `0x6B`） |

## 引脚与总线真相

### 显示：`ST7789P3`（240×320 RGB565，4-line SPI）

| 信号 | 引脚 / 参数 | 说明 |
| --- | --- | --- |
| SPI Host | `SPI2_HOST` | `80 MHz`，`SPI Mode 0` |
| `MOSI` / `SCLK` | `GPIO9` / `GPIO8` | 4-line SPI |
| `CS` / `DC` | `GPIO1` / `GPIO20` | 片选 / 数据命令 |
| `RST` | `-1`（未接 MCU） | 硬接 3.3V，经 `esp_lcd_panel_reset()` 走 SWRESET 软复位 |
| `BL`（背光） | `GPIO21` | LEDC `LOW_SPEED_MODE` / `TIMER_0` / `CHANNEL_0`，5 kHz 10-bit PWM |
| 反色 | `INVERT_COLOR = 1` | 出厂须发 `0x21 INVON`；若换屏负片改为 `0` |

### 按键：3 键共用单 ADC 通道

外部 **10kΩ 上拉**至 3.3V，共用 **`GPIO0`（`ADC1_CH0`）**，同时用于 deep sleep 低电平唤醒。**严禁改用芯片内部上拉**（约 45kΩ 精度差，会导致三档压差重叠并随温漂误判）。

| 按键 | 分压电阻 | 理论电压 | 解码窗口 |
| --- | --- | --- | --- |
| 上 | `0 Ω` | ~0 mV | `0 – 150 mV` |
| 下 | `1 kΩ` | ~300 mV | `150 – 447 mV` |
| 确定 | `2.2 kΩ` | ~595 mV | `447 – 1900 mV` |
| 松开 | 开路 | ~3300 mV | `≥ 1900 mV` |

上游推荐判定时序：短按 `180 ms`、长按 `500 ms`、按下确认去抖 `40 ms`、释放/切换保持 `120 ms`。

### I2C 共享总线（`I2C_NUM_0`：`SDA=GPIO10`、`SCL=GPIO7`）

| 器件 | 7 位地址 | 用途 |
| --- | --- | --- |
| `ES8311` | `0x18`（8 位写地址 `0x30`） | 音频编解码（播放与录音控制） |
| `CW2017` | `0x63` | 电池电量计 |
| `QMI8658A`（仅体感版/2代） | `0x6A`（SA0 高/悬空）/ `0x6B`（低） | 6 轴加速度计 + 陀螺仪（1 代无此器件） |

### 音频：`ES8311`（`I2S_NUM_0` 全双工）

| 信号 | 引脚 | 说明 |
| --- | --- | --- |
| `MCLK` / `BCLK` / `WS` | `GPIO6` / `GPIO5` / `GPIO3` | TX/RX 共用时钟 |
| `DOUT` | `GPIO2` | 播放（MCU → codec） |
| `DIN` | `GPIO4` | 录音（codec → MCU） |
| `PA_CTRL` | `-1`（未接 MCU） | 功放常通 |

## 开发与内存约束

- **无 PSRAM，片内 RAM 紧张（约 400 KB）**：整帧 `240×320×2 ≈ 150 KB` 无法常驻全屏双缓冲，图形框架（如 LVGL）须采用分条局部刷新。
- **并发与按键响应**：在 LVGL 任务之外操作 UI 对象须持有 `bsp_lvgl_lock()`；按键回调严禁阻塞，音频播放、存储与网络等慢操作一律放入工作任务。
- **中文字形**：LVGL 默认 Montserrat 字体不含中文；UTF-8 与编译通过不代表能正常显示中文，须核对实际字形覆盖并经真机目检。

## 实机踩坑与已验证经验

以下均为本仓在 FoloToy AI Passport 1 代真机上实测确认的硬件真相：

- **USB-Serial/JTAG 与串口**：必须使用支持数据传输的 USB-C 线（仅充电线/部分 C-to-C 线无法枚举）。`GPIO21` 为背光 PWM（与 UART0 TX 冲突），`sdkconfig` 须强制走 USB-Serial/JTAG；脚本只读采录串口时须禁用 DTR/RTS 脉冲（`O_NOCTTY` raw 模式），避免误触发芯片硬复位。
- **ES8311 全双工音频与敲击增益**：单声道麦克风拾音必须设置 `.no_dac_ref = true`（否则回读 DAC 环回）；`esp_codec_dev 1.6.2` 全双工封装须保证先开 TX 后开 RX、先关 RX 后关 TX。功放常通开机须静音刷 `~53 ms` 全零 PCM 后再拉高 DAC 增益，且空闲期持续送零防爆音。模拟 PGA 硬件为 `6 dB` 离散步进（`0–42 dB`）；`+30 dB` 贴桌敲击会满量程削波（`32767`），桌面敲击检测实测 **`+18 dB`** 最佳，且应使用帧相位无关的 `快衰减 && 低过零率` 判据配合回声闭锁期间继续递减冷却计时器。
- **CW2017 电量计与充电行为**：冷掉电后须先切睡眠态（`0x30 → 0xF0`）逐字节写入万锂新能源 500 mAh 官方 80 字节 Profile 并置 `0x0B` `UPDATE_FLAG` 再激活，否则电芯参数不匹配。重启瞬态可能读出非法高压（实测 `5056 mV / 0%`），驱动须做 `[2500, 4500] mV` 上下界 Fail-Closed 及 `soc==0 && mv>=3400` 就绪等待；`0x05` 为 `1/256%` 小数位可四舍五入。插电脑 USB 边用边充时因恒压末端电流与整机功耗打平，停在 `~4.09 V (92–94%)` 属正常物理特性。
- **ESP32-C3 无硬件 FPU 约束**：高优先级音频任务与 60 FPS 扫描线渲染严禁在实时路径运行软浮点 `sinf` / `expf`（实机曾引发 `12` 滚动动画抢占卡顿），须改用定点整数查表 DSP、span 渲染与 `32` 行 ping-pong DMA。
- **无 IMU 的声学结构边界**：塑料外壳固体传导与桌敲波形高度同构，手持递机或换握极易触发单麦误判；涉及拿起防误触、摇一摇等姿态交互时，须选用同总线挂载 `QMI8658A` 的 Motion 版（P-20）。

## 烧录与官方恢复

1. 设备开机后，用**支持数据传输的 USB-C 线**连接电脑。
2. 烧录新固件无需先全片擦除；如需留存本地旧固件，可用 `esptool` 备份至被 `.gitignore` 忽略的 `backups/` 目录（严禁提交 Flash 备份文件）。
3. 可随时按官方入门指南刷回出厂固件：[https://ai-passport.folotoy.com/guides/getting-started/](https://ai-passport.folotoy.com/guides/getting-started/)。
