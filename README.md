# physlab

开源物理/硬件实验室（Apache-2.0），按硬件载体与生活场景沉淀可验证的板卡档案、独立实体互动作品与可复用纯 C 组件。

![physlab Hub 像素预览](docs/media/passport-hub-showcase.png)

## 作品与快速上手

| 作品 | 目标板卡 | 工具链 | 简介 |
| --- | --- | --- | --- |
| [apps/passport-hub](apps/passport-hub/README.md) | FoloToy AI Passport 1 代 | ESP-IDF `v5.5.3` | Famicom / GBA 奶油卡片风单固件工具 Hub（内置「大富翁」「抽顺位」与「硬件检测」） |

不想搭建 ESP-IDF 编译环境？可直接前往 [GitHub Releases](https://github.com/chefzejia/physlab/releases) 下载单文件合并固件（`*-merged.bin`）与 `SHA256SUMS.txt`，通过 `esptool.py` 从 `0x0` 一行命令烧录。

## 支持的板卡

| 板卡 | 主控与存储 | 关键外设 | 档案 |
| --- | --- | --- | --- |
| FoloToy AI Passport 1 代 | `ESP32-C3` · 8 MB Flash · 无 PSRAM | 240×320 ST7789P3 彩屏、ES8311 音频、CW2017 电量计、3 颗 ADC 实体键 | [boards/folotoy-ai-passport-v1/README.md](boards/folotoy-ai-passport-v1/README.md) |

## 目录结构

- **`boards/<板卡>/`**：硬件真相速查卡，记录引脚、总线地址、实机坑点与刷机/恢复方式。
- **`apps/<作品>/`**：按生活场景高内聚组织的独立作品，各自选用合适的工具链（ESP-IDF / ESPHome / PlatformIO / MicroPython / Go 等）。
- **`libs/`**：零硬件/零 SDK 耦合的纯 C 可复用组件（`fixed_synth`、`acoustic_trigger`、`retro_ui`、`phys_core`），既可作为 ESP-IDF 组件编译，也可脱离真机在主机直跑测试与评测。
- **`evals/`**：面向真实物理信号的离线黑盒评测与门禁记分板（当前含 [evals/acoustic/README.md](evals/acoustic/README.md)）。

## 本地开发工具

```bash
./lab check         # 文档链接 + 主机 ASan/UBSan 全测 + 离线黑盒声学 Eval
./lab preview       # 渲染 3×2 像素级离线预览拼图
./lab build         # ESP-IDF 编译与体积核验
./lab flash         # 真机烧录（自动探测 /dev/cu.usbmodem*）
./lab capture       # 无复位原始串口采录（115200，用于信号标定）
./lab install-hook  # 可选：安装本地 pre-push 钩子自动跑 ./lab check
```

## 安全与许可

- **敬畏 220V 强电**：严禁裸接继电器直控市电；强电控制仅使用认证成品、弱电干接点或设备通讯接口。
- **凭证与数据隔离**：切勿提交 Wi-Fi 密码、API 密钥、设备二维码秘密、个人数据或 Flash 备份（已由 `.gitignore` 忽略）。
- **开源许可**：本仓库采用 [Apache-2.0](LICENSE) 协议；上游板卡参考仓库若为 MIT 等协议，已在对应板卡档案中独立注明。
