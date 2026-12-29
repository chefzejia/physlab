# physlab

开源物理/硬件实验室（Apache-2.0）：用正交的目录边界沉淀**真实硬件板卡档案**与**解决具体生活场景的实体小作品**。

## 为什么不按 `mcu/` 分层

直觉上容易按技术栈建 `mcu/esp32-c3/<project>/`，但芯片型号（MCU / SoC、ESP32-C3 / S3、树莓派）只是某块载体的属性。同一件生活作品（例如桌面电子转盘、床头实体旋钮）日后迁移到新板卡时，按 `mcu/` 分类会让业务、素材和文档被迫复制散落。

`physlab` 沿三条互不干扰的正交轴演化（按需生长，不预建空目录）：

- **`boards/<板卡>/`（物理载体层）**：按真实拿到手的硬件实体建档，记录引脚、总线地址、刷机/恢复方式与最小点亮自检，不耦合具体业务应用。
- **`apps/<作品>/`（真实场景层）**：一个生活场景一个高内聚目录，自由选用最适合的工具链（ESP-IDF / ESPHome / PlatformIO / MicroPython / Go 等），并声明目标板卡。
- **`libs/`（平台原语层）**：零硬件/零 SDK 耦合的纯 C 可复用组件（`fixed_synth`、`acoustic_trigger`、`retro_ui`、`phys_core`），既可作为 ESP-IDF 组件编译，也可脱离真机在主机直跑测试与评测。
- **`evals/`（离线黑盒评测层）**：面向真实物理世界的回放语料与硬门禁记分板（当前含 [evals/acoustic/README.md](evals/acoustic/README.md)）。

## 当前板卡

| 板卡 | 主控与存储 | 关键外设 | 档案 |
| --- | --- | --- | --- |
| FoloToy AI Passport 1 代 | `ESP32-C3` · 8 MB Flash · 无 PSRAM | 240×320 ST7789P3 彩屏、ES8311 音频、CW2017 电量计、3 颗 ADC 实体键 | [boards/folotoy-ai-passport-v1/README.md](boards/folotoy-ai-passport-v1/README.md) |

## 当前作品

| 作品 | 目标板卡 | 工具链 | 简介 |
| --- | --- | --- | --- |
| [apps/passport-hub](apps/passport-hub/README.md) | FoloToy AI Passport 1 代 | ESP-IDF `v5.5.3` | Famicom/GBA 奶油卡片风单固件工具 Hub（内置「大富翁」「抽顺位」与「硬件检测」） |

![physlab Hub 像素预览](docs/media/passport-hub-showcase.png)

## 本地一键工具台

```bash
./lab check      # 文档链接 + 主机 ASan/UBSan 全测 + 离线黑盒声学 Eval（零云端）
./lab preview    # 渲染 3×2 像素级离线预览拼图
./lab build      # ESP-IDF 编译与体积核验
./lab flash      # 真机烧录（自动探测 /dev/cu.usbmodem*）
./lab capture    # 无复位原始串口采录（115200，供物理信号标定）
./lab install-hook  # 可选：安装本地 pre-push 钩子自动跑 ./lab check
```

## 安全红线

- **敬畏 220V 强电**：严禁裸接继电器直控市电；涉及强电场景仅使用认证成品、弱电干接点或设备通讯接口。
- **凭证与数据隔离**：严禁提交 Wi-Fi 密码、API 密钥、设备二维码秘密、个人数据与 Flash 备份（已由 `.gitignore` 忽略）。
- **真机烧录确认**：烧录前须明确确认目标串口与硬件型号，编译通过不等同于真机验收通过。

## 文档与许可

- [AGENTS.md](AGENTS.md)：仓库专属约束、链接核验命令与文档路由。
- [LICENSE](LICENSE)：Apache-2.0（上游板卡参考仓库若为 MIT 等协议，在对应板卡档案中独立注明）。
