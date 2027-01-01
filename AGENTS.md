# physlab

面向真实生活场景的 **Apache-2.0 开源物理/硬件实验室**，按「物理载体 × 真实场景 × 演进复用」沉淀板卡硬件档案与独立实体互动作品，不承担生产级家庭中枢网关职责。

## 项目专属约束

1. **四项顶层边界（禁止按 MCU 做顶层分类）**：
   - `boards/<板卡>/` 按物理实体记录硬件真相、烧录/恢复方式与最小点亮自检；MCU/SoC 是板卡属性而非顶层目录。
   - `apps/<作品>/` 按真实生活场景高内聚组织，按作品自由选用工具链（ESP-IDF / ESPHome / PlatformIO / MicroPython / Go 等）。
   - `libs/` 沉淀跨硬件、零 ESP-IDF 耦合的纯 C 平台原语组件（`libs/fixed_synth`、`libs/acoustic_trigger`、`libs/wake_word`、`libs/retro_ui`、`libs/phys_core`），拒绝预建空壳。
   - `evals/` 沉淀面向真实物理信号的离线黑盒评测与硬门禁（当前含 `evals/acoustic/`、`evals/wakeword/`）。
2. **硬件与烧录安全红线**：严禁裸手或无隔离继电器直控 220V 强电（强电控制仅走认证成品、干接点或弱电通讯）。真机烧录前须取得用户显式确认；不得把编译通过描述为真机验证通过。严禁提交 Wi-Fi 凭证、私钥、设备二维码秘密、Flash 备份或未脱敏日志。
3. **硬件事实唯一来源**：引脚、总线地址、时序与功耗约束以对应板卡档案及上游官方 BSP 头文件为准；未查证的硬件细节直接核实或询问，禁止猜测引脚号。
4. **开源与提交纪律**：`main` 仅收线性原子提交，公开仓强制使用 GitHub noreply 邮箱；交付固件改动时分别报告 `Build` / `Host tests` / `Black-box Eval` / `Device tests` 状态与未验证项。
5. **物理信号与评测纪律**：
   - 合成测试与合成 Eval 只守确定性数学和状态机边界（静音、削波、溢出、时序），**严禁为了迎合合成假波形反改真机已验顺的物理参数**。
   - 调整或新增物理传感器交互（声学、IMU 等）前，先采录真实原始信号（Record-Replay）作为真题夹具再迭代算法。
   - 排错遥测按需建设：仅在片内 RAM 静默记录跨硬件边界的离散事件（零高频 Flash 磨损），不提前抽象通用遥测框架。

## 修改与验证

具体作品工具链与烧录命令见对应 `apps/<作品>/README.md`。零云端本地门禁（Markdown 相对链接 + 主机 ASan/UBSan 全测 + 离线黑盒声学 Eval）：

```bash
git status --short && ./lab check
```

## 按需路由

- [项目说明](README.md)：仓库定位、预览图、目录结构、板卡/作品清单与安全许可。
- [FoloToy AI Passport 1代板卡档案](boards/folotoy-ai-passport-v1/README.md)：ESP32-C3 引脚真相、外设总线、内存限制与刷机/恢复说明。
- [离线声学黑盒 Eval](evals/acoustic/README.md)：真实桌面标定语料与 FPR/Recall/P99 硬门禁。
- [离线唤醒词评测与真机采录](evals/wakeword/README.md)：纯 C99 零神经网络唤醒词训练、换词与 Record-Replay 采录闭环。
- [开源许可](LICENSE)：Apache-2.0。
