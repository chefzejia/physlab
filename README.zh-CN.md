<div align="center">

# physlab

开源物理与硬件实验室（Apache-2.0），按 **物理载体 × 真实生活场景** 沉淀可验证的板卡档案、独立实体互动作品与零 SDK 耦合的纯 C 组件。

[![Release](https://img.shields.io/github/v/release/chefzejia/physlab?style=flat-square&color=E67E22)](https://github.com/chefzejia/physlab/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue?style=flat-square)](LICENSE)
[![Hardware](https://img.shields.io/badge/hardware-ESP32--C3-2E7D32?style=flat-square)](boards/folotoy-ai-passport-v1/README.md)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.3-1565C0?style=flat-square)](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/)

[English](README.md) | **简体中文**

<br />

<table>
  <tr>
    <td align="center" width="245">
      <a href="docs/media/passport-hub-demo.mp4">
        <img src="docs/media/passport-hub-demo.webp" alt="physlab Hub 演示动图" width="245" />
      </a>
      <br />
      <sub>敲击摇号演示（<a href="docs/media/passport-hub-demo.mp4">1080p 有声 MP4</a>）</sub>
    </td>
    <td align="center" width="497">
      <img src="docs/media/passport-hub-showcase.png" alt="physlab Hub 像素预览" width="497" />
      <br />
      <sub>1:1 固件实渲预览（<code>ChillBitmap_16px</code> 1-bit 点阵字库）</sub>
    </td>
  </tr>
</table>

[▶ 观看 1080p 有声 MP4 演示视频](docs/media/passport-hub-demo.mp4)

</div>

## 项目定位

`physlab` 专注连接软件工具与真实物理设备，不承担生产级家庭中枢网关职责：

- **按物理载体沉淀硬件真相**：引脚、总线坑点、电源档案与刷机/恢复指南按具体板卡记录，而非按 MCU 型号顶层分类。
- **按生活场景组织独立作品**：`apps/` 下每个作品解决一个具体日常互动，按需自由选择工具链（ESP-IDF / ESPHome / PlatformIO / MicroPython / Go 等）。
- **零 SDK 纯 C 可复用原语**：合成音效、敲击声控、复古像素 UI 与按键/电源状态机沉淀于 `libs/`，无 ESP-IDF 依赖，可在主机端直跑 ASan/UBSan 测试。
- **真实信号评测纪律**：合成测试只守数学与状态机边界；调整物理传感器交互前优先采录真实原始信号，不为迎合假波形反改真机已验参数。

## 作品清单

| 作品 | 目标板卡 | 工具链 | 简介 |
| --- | --- | --- | --- |
| [`apps/passport-hub`](apps/passport-hub/README.md) | FoloToy AI Passport 1 代 | ESP-IDF `v5.5.3` | Famicom / GBA 奶油卡片风单固件工具 Hub（内置「大富翁」敲击与离线「开始摇号」语音唤醒、「抽顺位」与「硬件检测」） |

### 免环境快速烧录

不想搭建 ESP-IDF 编译环境？前往 [GitHub Releases](https://github.com/chefzejia/physlab/releases) 下载 `passport-hub-v0.2.0-esp32c3-merged.bin` 与 `SHA256SUMS.txt`，用支持数据传输的 USB-C 线连接设备后从 `0x0` 一行烧录：

```bash
# 校验文件完整性
shasum -a 256 -c SHA256SUMS.txt

# 烧录单文件合并固件（macOS：/dev/cu.usbmodem*，Linux：/dev/ttyACM*）
esptool.py --chip esp32c3 -p <PORT> -b 460800 \
  --before default_reset --after hard_reset \
  write_flash 0x0 passport-hub-v0.2.0-esp32c3-merged.bin
```

## 支持的板卡

| 板卡 | 主控与存储 | 关键外设 | 档案 |
| --- | --- | --- | --- |
| FoloToy AI Passport 1 代 | `ESP32-C3` · 8 MB Flash · 无 PSRAM | 240×320 `ST7789P3` 彩屏、`ES8311` 全双工音频、`CW2017` 电量计、3 颗 ADC 实体键 | [`boards/folotoy-ai-passport-v1/README.md`](boards/folotoy-ai-passport-v1/README.md) |

## 目录结构

```text
physlab/
├── boards/
│   └── folotoy-ai-passport-v1/   # 引脚真相、总线踩坑、烧录与恢复指南
├── apps/
│   └── passport-hub/             # 独立工具 Hub 固件、卡带实现与字库生成器
├── libs/
│   ├── fixed_synth/              # 定点多声部芯片音效合成器
│   ├── acoustic_trigger/         # 单/双拍声控检测（无 FPU 需求）
│   ├── wake_word/                # 纯 C99 零神经网络 Semi-Markov DP 唤醒词引擎
│   ├── retro_ui/                 # 分条渲染复古卡片 UI 与 1-bit 字库内核
│   └── phys_core/                # 按键消抖、省电状态机与电池放电环缓存
├── evals/
│   ├── acoustic/                 # 离线合成声学边界门禁（154 例）
│   └── wakeword/                 # 唤醒词训练、盲测 Eval 与真机 Record-Replay 工具
├── docs/
│   └── media/                    # 像素预览图、内联动态 WebP 与 1080p 演示 MP4
└── lab                           # 零云端本地工具台脚本
```

## 本地开发工具

**环境依赖**
- 主机门禁与预览：`clang`（支持 ASan/UBSan）、`python3`、[`uv`](https://docs.astral.sh/uv/)（运行 Pillow 渲染与字库脚本）。
- 固件编译与烧录：[ESP-IDF `v5.5.3`](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/)（默认读取 `$HOME/esp/esp-idf`，可通过 `IDF_PATH` 覆盖）。

```bash
./lab check         # 文档链接 + 字形覆盖 + 主机 ASan/UBSan 全测 + 声学边界 Eval
./lab preview       # 渲染 3×2 像素级离线预览拼图
./lab font          # 重新生成 1-bit 中文字库（自动缓存 ChillBitmap_16px）
./lab build         # 编译 ESP32-C3 固件并输出体积报告
./lab flash         # 真机烧录（自动探测 /dev/cu.usbmodem*）
./lab capture       # 无复位原始串口采录（115200，用于信号标定）
./lab install-hook  # 可选：安装本地 pre-push 钩子自动执行 ./lab check
```

## 安全与工程原则

- **敬畏 220V 强电**：严禁裸手或无隔离继电器直控市电；强电控制仅使用认证成品、隔离干接点或弱电通讯接口。
- **凭证与数据隔离**：严禁提交 Wi-Fi 密码、API 密钥、设备二维码秘密、未脱敏日志或原始 Flash 备份（已由 `.gitignore` 排除）。
- **Sim-to-Real 纪律**：调整物理传感器交互前优先采录真实原始信号作为夹具，禁止为了迎合合成假波形反改真机已验顺的参数。

## 参与贡献与许可

- **提交规范**：提交 PR 前请先在本地跑通 `./lab check`，保持线性原子提交；固件改动请在描述中分别列出 `Build` / `Host tests` / `Black-box Eval` / `Device tests` 状态。
- **开源许可**：本仓库采用 [Apache-2.0](LICENSE) 协议。
- **第三方致谢**：
  - 板卡引脚常量与 `ST7789P3` 初始化序列参考自 [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport)（MIT 协议）。
  - 中英文点阵字库提取自寒蝉点阵体 `ChillBitmap_16px`（[Warren2060/ChillBitmap](https://github.com/Warren2060/ChillBitmap)，SIL OFL 1.1）。
