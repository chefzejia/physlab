# 离线唤醒词评测与真机采录（`evals/wakeword`）

面向 [`libs/wake_word/`](../../libs/wake_word/) 纯 C99 零神经网络唤醒词引擎的训练、盲测 Eval 与真机 Record-Replay 工具集。当前内置唤醒词为 **「开始摇号」**（`slug: kaishiyaohao`，模型表导出至 [`apps/passport-hub/main/kw_kaishiyaohao.c`](../../apps/passport-hub/main/kw_kaishiyaohao.c)）。

> **数据隐私与隔离**：所有 TTS 合成与真机采录 WAV 仅保存在本地 `~/.cache/physlab/wakeword_data/<slug>/`，严禁提交进仓库。

## 架构与资源预算

- **引擎（纯 C99/C11 定点整型，零 `float` / `double` / `math.h`，零 NN）**：`24 kHz → 8 kHz`（3:1 均值降采样）→ `256` 点 Hann 实数 FFT → `20` 阶 Mel（`120–3900 Hz`，帧内 `36 dB` 下限钳位）→ 总能量 VAD（`8.0` bits 门限）→ `C1..C12` MFCC → `72` 帧（`1.44 s`）因果 Window-CMVN + 静音清零 + `5` 帧拼接（`65` 维）→ 结构化判别 Semi-Markov 单调 DP（`S=14, d=[2,9]`，每 `40 ms` 评估一次）。
- **预算与实测**：`sizeof(wake_word_t) = 5,328 B`（≤ `8,192 B`）、模型表 `1,062 B` Flash（≤ `12,288 B`）；ESP32-C3 单次评估 `eval_us ≈ 8.6–8.9 ms`（CPU 占比约 `22%`），大富翁动画期间自动跳过 DP 打分。

## 离线盲测 Eval（`eval_wakeword.c`）

`eval_wakeword.c` 使用与训练完全隔离的未见说话人、近音混淆词与 `10.46 min` 连续对话流进行黑盒评测（门禁要求连续流 `FA/h <= 10.0` 且满足 SRAM/Flash 预算）：

```bash
clang -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Ilibs/wake_word \
  evals/wakeword/eval_wakeword.c \
  apps/passport-hub/main/kw_kaishiyaohao.c \
  libs/wake_word/wake_word.c \
  -lm -o /tmp/eval_wakeword
/tmp/eval_wakeword "$HOME/.cache/physlab/wakeword_data/kaishiyaohao"
rm -f /tmp/eval_wakeword
```

> **「开始摇号」V3.4 盲测基线**：标准普通话未见说话人（`Yunyang` + `HsiaoYu`）Clean `18/18`（平均尾延迟 `33 ms`）、In-Chat `17/18`；近音混淆词 `113/114`（`99.1%`）；`10.46 min` 连续流 **`FP=0`（`FA/h=0.00`，峰值 `-10.62` vs 阈值 `-2.05`）**；真机 C99 回放 Take 1 `8/9`、Take 2 `0 FP`。原始 `VERDICT: FAIL` 来自陕西口音 `Xiaoni` 离群样本（Clean `0/9` 拉低 27 条总量至 `66.7%`）。

## 换词与 1 分钟真机 Record-Replay 闭环

底层 DSP、`+36 dB` ES8311 增益与 `40 ms` 滑窗可直接复用；更换触发词时按以下流程执行：

1. **准备近音词表并生成 TTS 数据集**（需在 `gen_dataset.py` 中替换为围绕新词设计的近音混淆词）：
   ```bash
   uv run --with edge-tts python3 evals/wakeword/gen_dataset.py --phrase "打开灯光" --slug dakaidengguang
   ```
2. **编译并烧录按需原声采样固件**（默认 `./lab build` 强制传 `-DPHYSLAB_PCM_DUMP=0`，不会带入生产固件）：
   ```bash
   source "${IDF_PATH:-$HOME/esp/esp-idf}/export.sh" >/dev/null 2>&1
   (cd apps/passport-hub && idf.py -DPHYSLAB_PCM_DUMP=1 build && idf.py -p <PORT> flash)
   ```
3. **采录 1 分钟真机原声**（强烈推荐，消除板载 ES8311 `1/f²` 低频底噪与 MEMS 腔体高频滚降的域差）：
   ```bash
   DATA="$HOME/.cache/physlab/wakeword_data/<slug>/real_device"
   # 第 1 段（35 s）：正常 + 小声 + 稍远说 15–20 次新词
   python3 evals/wakeword/record_device.py --secs 35 --port <PORT> --out "$DATA/take1_pos_raw.wav"
   # 第 2 段（25 s）：3 s 安静底噪 + 12 s 闲聊 + 10 s 近音干扰词（防信道捷径）
   python3 evals/wakeword/record_device.py --secs 25 --port <PORT> --out "$DATA/take2_neg_raw.wav"
   ```
   若仅做离线实验且不存在 `real_device/` 目录，`train_wakeword.py` 会自动退回纯粉噪增强训练。
4. **4 折说话人隔离 CV 训练并导出模型**：
   ```bash
   uv run --with scikit-learn --with numpy python3 evals/wakeword/train_wakeword.py \
     --phrase "<新词>" --slug <slug> --out apps/passport-hub/main/kw_<slug>.c
   ```
5. **运行盲测 Eval、编回正式固件并烧录**（`./lab build` 强制关闭 `PHYSLAB_PCM_DUMP=0`）：
   ```bash
   ./lab check && ./lab build && ./lab flash <PORT>
   ```

## 选词经验

- **推荐 3–4 音节、开口元音清晰、日常对话少连说的短语**（如「开始摇号」「打开灯光」）。
- **避免 2 字短词**（如「摇号」「开灯」）：不仅需要将 DP 状态数 `S` 从 `14` 降至 `8–10`，而且在日常闲聊中天然容易撞音误触。
- **避免全轻声或纯气音摩擦音词**：在 ES8311 `+36 dB` 底噪下信噪比明显低于带响亮元音的短语。
