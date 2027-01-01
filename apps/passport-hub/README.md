# physlab Hub（passport-hub）

适配 [FoloToy AI Passport 1 代](../../boards/folotoy-ai-passport-v1/README.md) 的单固件 **Famicom / GBA 奶油像素卡片**启动器（薄底座 + 静态纯 C 卡带表）：一次烧录即可零重启秒切多个桌面小工具，画面采用温润奶油纸白底、`2 px` 炭墨粗描边与硬阴影。

![physlab Hub 像素预览](../../docs/media/passport-hub-showcase.png)

## 架构概览

```text
apps/passport-hub/main/
├── app_main.c                 # 启动硬件熵采集、NVS 持久化、动画渲染与 20 Hz 检测主循环
├── board_pins.h               # 板卡引脚与时序单一真相源
├── hw_display.{h,c}           # ST7789P3 2×240×32 DMA ping-pong 分条刷屏
├── hw_audio.{h,c}             # ES8311 全双工 24 kHz 播音 + GPIO4 麦克风拾音
├── hw_button.{h,c}            # ADC1_CH0 单一所有者轮询任务（发布 live mV）
├── hw_i2c_batt.{h,c}          # I2C_NUM_0 单总线共享 + CW2017 SOC/mV 读数
├── zh_font.c                  # 89 字 16×16 1-bit 点阵中文字库数据（寒蝉点阵体 ChillBitmap_16px，SIL OFL 1.1；查表与同源 8×12 ASCII 在 libs/retro_ui/）
├── kw_kaishiyaohao.c          # 「开始摇号」定点 Semi-Markov DP 唤醒模型表（1,062 B Flash）
├── hub_types.h                # 5 回调纯 C 卡带契约（physlab_applet_t）
├── hub_core.{h,c}             # Hub 状态机、union 静态槽、退出隔离
├── hub_ui.{h,c}               # 首页奶油卡片轮播（大富翁 / 抽顺位 / 硬件检测）
└── applets/
    ├── monopoly_core.{h,c}    # 28 份权重、无偏采样、0.5s 滚筒与 5 手记录
    ├── monopoly_app.{h,c}     # 1 号卡带：大富翁
    ├── order_app.{h,c}        # 2 号卡带：抽顺位（2–12 人实时亮牌槽，单步防连按）
    └── board_diag_app.{h,c}   # 3 号卡带：硬件检测（按键 / 电池 / 喇叭 / 麦克风 / 屏幕）
```

共享纯 C 底座组件位于仓根 `libs/`：`fixed_synth`、`acoustic_trigger`、`wake_word`、`retro_ui`、`phys_core`。

## 按键操作

| 位置 | 上（UP） | 下（DOWN） | 确定（OK） |
| --- | --- | --- | --- |
| **首页** | 上一张卡带 | 下一张卡带 | 进入当前卡带 |
| **大富翁** | 长按切骰子模式（短按留空防误触） | 长按切声控 `关/单拍/双拍/语音`（短按留空；语音离线唤醒词「开始摇号」） | 短按零延迟摇号 / 拍停；长按 `1.2s` 返回首页 |
| **抽顺位** | 选人/结果页 `人数+1` 或回设；抽签中长按回设 | 选人/结果页 `人数−1` 或回设 | 短按单步翻牌（含 `350/600ms` 防连按）；长按 `1.2s` 返回首页 |
| **硬件检测** | 短按音量 `+` | 短按音量 `−` | 短按试音音阶 / 长按 `1.2s` 返回首页 |

音量 7 档：`{0, 20, 40, 60, 75, 90, 100}%`（默认 `75%`），当前卡带、大富翁模式、声控档位、抽顺位人数与音量自动保存至 NVS。

## 内置卡带

1. **大富翁（`monopoly`）**
   - **`大富翁 0-12`（默认）**：28 份三阶梯缓降（`0`×1、`1–6`×3、`7–9`×2、`10–12`×1），理论均值 **`5.14` 步**，`0` 与 `12` 对称各 **`3.6%`**。
   - **`均匀 1-12`**：均匀 12 格；**`单骰 1-6`**：均匀 6 格。
   - `0` 朱红晃动 `原地不动` + 下滑低音；`1–6` 炭墨 `前进 X 步` + 单音钟声；`7–11` 钴蓝 `前进 X 步` + 五度双音；`12`/单骰`6` 金币黄像素星星（`850 ms` 尾韵对齐三和弦琶音）`最大 X 步`；未摇前显示操作提示，摇出后底部显示最近 5 次 `记录`；长按 `确定` 退出会自动取消误摇号，不污染历史与计数。
2. **抽顺位（`order`）**
   - 纯确定性**实时亮牌槽**（强制关闭声控麦克风，避免递机震动误触），支持 **`2–12` 人**（默认 `5` 人，NVS 记忆）。
   - 底层采用**在线 Fisher-Yates 洗牌**（每次按键混入微秒级硬件时间戳熵），绝不重号且全排列无偏。
   - **单步直抽 + 实时展示**：每人按一次 `确定` 直接翻号，底部实时填入顺位格（`2–6` 人单行、`7–12` 人双行 × 6 格，`1` 号高亮金币黄），最后一人翻完自动收尾无需多按；翻牌动画期（`280 ms`）吞掉所有按键，开始后 `350 ms` / 每次揭晓与结束 `600 ms` 防连按，抽签中 `UP/DOWN` 短按留空（长按 `UP` 回人数设置）。
3. **硬件检测（`board_diag`）**
   - **按键**：实时 `GPIO0` 电压（mV）、`松开 / 上键 / 下键 / 确定` 状态及 `150 / 447 / 1900 mV` 分界刻度条。
   - **电池**：CW2017 SOC% 与电压（如 `86% 4.03V`，未检测到时显示 `未检测`）。
   - **喇叭 / 麦克风**：`按确定试音` 播放 `C5-E5-G5-C6` 音阶并驱动 8 段律动条；实时显示 `GPIO4` 麦克风电平条、自适应底噪刻度与 `待机 / 触发 / 闭锁 / 未检测` 状态（串口同步输出 `Mic diag:` 峰值与峭度供实桌校准）。
   - **屏幕**：`红 绿 蓝 白` 四色校验块，核对 ST7789P3 RGB 顺序与 `INVERT_COLOR=1`。

## 新增卡带

1. 在 `main/applets/<name>_app.{h,c}` 实现 `physlab_applet_t`（`on_enter`、`on_button`、`on_tick`、`render_strip`、`on_exit`）。
2. 将 `<name>_app_ctx_t` 加入 `hub_core.h` 的 `hub_applet_storage_t`（`union`），在 `hub_core.c` 注册并递增 `HUB_APPLET_COUNT`。
3. 如有新汉字，加入 `tools/gen_zh_font.py` 的 `STRINGS` 后运行 `./lab font` 重新生成 `main/zh_font.c`。

## 省电与运行观测

- **分区背光与防误触唤醒**：
  - **大富翁（常亮防息屏）**：常态 **`65%`** → 无操作 **`30 秒`** 轻微降暗至 **`25%`**，**永不自动息屏**（语音/敲桌/按键触发瞬间恢复 `65%` 开转）。
  - **首页 / 抽顺位 / 硬件检测**：常态 **`65%`** → 无操作 **`15 秒`** 降暗至 **`25%`**（再按任意键直接提亮并立即响应）→ 无操作 **`2 分钟`** 关背光并发送 `ST7789 Sleep In`（按任意键只负责唤醒并先刷新干净画面再亮屏，**吞掉该次按键整周期防误触**）。
- **串口实时性能日志**：每次动画结束输出一行 `Perf: <N> frames in <T>ms (<FPS> FPS) | render avg=<X>ms max=<Y>ms | heap=<F> min=<M>`（实测大富翁整屏滚动约 `32 FPS`）；启动时打印初始堆内存水位。
- **拔线 5 分钟 NVS 放电记录**：运行期每 `5 分钟`向 NVS 环缓存（`72` 条 / `6 小时`）记录 `(uptime_min, SOC%, mV, pwr_state, rolls)`；重新接回电脑串口开机时自动打印上一轮放电摘要、掉电率 `%/h` 与估算满电续航小时数。
- **纯离线运行**：当前固件未启用 Wi-Fi / BLE 无线协议栈，最大化保留片内 RAM。

## 硬件与安全约束

- `GPIO21` 为背光 PWM（与 UART0 TX 冲突），`sdkconfig.defaults` 强制使用 `USB-Serial-JTAG`（`GPIO18/19`）。
- `GPIO0`（`ADC1_CH0`）禁止启用内部上拉；负电压/校准失败严格 Fail-Closed。
- `bootloader_random_enable()` 仅在启动早期 ADC1/I2S 初始化前采集 256-bit 硬件熵后立即关闭。
- `I2C_NUM_0`（`SDA=10, SCL=7`）仅建一次，供 `ES8311`（`0x18`）与 `CW2017`（`0x63`）共用。
- `ES8311` 常通功放开机静音刷 ~53 ms 全零 PCM 后再拉高 DAC 增益，空闲期持续输出全零静音；麦克风 PGA 按模式动态切换（敲击检测 `+18 dB`，离线语音唤醒 `+36 dB`）。

## 测试、构建与烧录

```bash
# 在仓库根目录一键运行：
./lab check      # 文档链接 + 主机 ASan/UBSan 全测 + 离线黑盒声学 Eval
./lab font       # 仅改中文文案时重跑（使用开源 ChillBitmap_16px SIL OFL 1.1，自动缓存至 ~/.cache/physlab/；预生成字库已入仓，构建固件无需执行）
./lab preview    # 渲染 3×2 离线预览拼图
./lab build      # ESP-IDF v5.5.3 编译与体积检查
./lab flash      # 真机烧录（烧录前确认目标串口，如 /dev/cu.usbmodem*）
```

## 许可说明

本作品代码采用仓库根目录 Apache-2.0 协议；ST7789P3 厂商初始化序列与硬件引脚常量参考自 [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport)（MIT 协议）；中英文点阵字库提取自寒蝉点阵体 `ChillBitmap_16px`（[Warren2060/ChillBitmap](https://github.com/Warren2060/ChillBitmap)，SIL OFL 1.1）。
