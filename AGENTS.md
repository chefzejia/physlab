# physlab

面向真实生活场景的 **Apache-2.0 开源物理/硬件实验室**，按「物理载体 × 真实场景 × 演进复用」沉淀板卡硬件档案与独立实体互动作品，不承担生产级家庭中枢网关职责。

## 项目专属约束

1. **三条正交轴（禁止按 MCU 做顶层分类）**：
   - `boards/<板卡>/` 按物理实体记录硬件真相、烧录/恢复方式与最小点亮自检；MCU/SoC 是板卡属性而非顶层目录。
   - `apps/<作品>/` 按真实生活场景高内聚组织，按作品自由选用工具链（ESP-IDF / ESPHome / PlatformIO / MicroPython / Go 等）。
   - `libs/` 仅在至少 2 个真实作品共用同一能力时按需建立，不预建空目录或空壳抽象。
2. **硬件与烧录安全红线**：严禁裸手或无隔离继电器直控 220V 强电（强电控制仅走认证成品、干接点或弱电通讯）。真机烧录前须取得用户显式确认；不得把编译通过描述为真机验证通过。严禁提交 Wi-Fi 凭证、私钥、设备二维码秘密、Flash 备份或未脱敏日志。
3. **硬件事实唯一来源**：引脚、总线地址、时序与功耗约束以对应板卡档案及上游官方 BSP 头文件为准；未查证的硬件细节直接核实或询问，禁止猜测引脚号。
4. **开源与提交纪律**：`main` 仅收线性原子提交，公开仓强制使用 GitHub noreply 邮箱；交付固件改动时分别报告 `Build` / `Host tests` / `Device tests` 状态与未验证项。

## 修改与验证

具体作品工具链与烧录命令见对应 `apps/<作品>/README.md`。仓级文档与相对链接核验：

```bash
git status --short && python3 -c 'import pathlib,re,sys; bad=[(str(p),m) for p in pathlib.Path(".").rglob("*.md") for m in re.findall(r"\[[^\]]+\]\(([^)#]+)",p.read_text()) if "://" not in m and not (p.parent/m).exists()]; print("BROKEN:",bad); sys.exit(bool(bad))'
```

## 按需路由

- [项目说明](README.md)：仓库定位、正交目录设计、当前板卡清单与安全红线。
- [FoloToy AI Passport 1代板卡档案](boards/folotoy-ai-passport-v1/README.md)：ESP32-C3 引脚真相、外设总线、内存限制与刷机/恢复说明。
- [开源许可](LICENSE)：Apache-2.0。
