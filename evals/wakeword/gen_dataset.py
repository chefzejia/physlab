#!/usr/bin/env python3
"""Generate speaker-disjoint Mandarin wake-word & 10-min streaming dataset into ~/.cache/physlab/wakeword_data/."""

import argparse
import asyncio
import math
import pathlib
import random
import subprocess
import sys
import wave
import edge_tts
import numpy as np

CACHE_ROOT = pathlib.Path.home() / ".cache" / "physlab" / "wakeword_data"

TRAIN_NEURAL = [
    "zh-CN-XiaoxiaoNeural",
    "zh-CN-YunjianNeural",
    "zh-CN-YunxiNeural",
    "zh-CN-XiaoyiNeural",
    "zh-CN-YunxiaNeural",
    "zh-CN-liaoning-XiaobeiNeural",
    "zh-TW-HsiaoChenNeural",
    "zh-TW-YunJheNeural",
]

TRAIN_MACOS_SAY = [
    ("Tingting", "Tingting"),
    ("Eddy", "Eddy (中文（中国大陆）)"),
    ("Reed", "Reed (中文（中国大陆）)"),
    ("Shelley", "Shelley (中文（中国大陆）)"),
]

# STRICTLY HELD-OUT UNSEEN TEST SPEAKERS (never used in training).
TEST_NEURAL = [
    "zh-CN-YunyangNeural",
    "zh-CN-shaanxi-XiaoniNeural",
    "zh-TW-HsiaoYuNeural",
]

DEFAULT_CONFUSABLES = [
    "开始游戏", "开始摇骰", "开始抽签", "开始吧", "可以摇号", "快去摇号",
    "我要摇号", "不要摇号", "停止摇号", "继续摇号", "摇号中", "摇号结束",
    "再摇一次", "摇一下", "摇骰子", "大富翁", "轮到你了", "往前走六步",
    "原地不动", "恭喜发财", "买这块地", "开始吃饭", "开什么玩笑", "好不好",
    "你好小智", "小派摇号", "准备好了", "抽顺位", "最大十二步", "太厉害了",
    "交过路费", "跳过这一轮", "马上开始", "重新摇号", "看看记录", "调大音量",
]

CHAT_PARAGRAPHS_TRAIN = [
    "今天晚上大家想玩什么桌游？要不先玩一局大富翁吧，顺便把顺序抽一下，看看谁先走第一步。",
    "刚才那一把运气也太好了，连续掷出两个大点数，直接把商业街和公园都买下来了，别人路过都要交不少钱。",
    "桌子上还有奶茶和薯片，大家别客气，边吃边聊。手机充上电了吗，我这根线好像只能充电不能传数据。",
    "我觉得冬天开地暖确实舒服很多，就是得看每天烧了多少方气，不然月底账单出来心里没底。",
    "明天周末天气预报说要降温，记得多穿一件外套。上午去超市买点菜，下午回家把客厅收拾一下。",
    "你刚说的那个电影我上周看过了，前半段节奏挺紧凑的，结尾稍微有点拖沓，不过配乐确实很抓耳。",
    "先别急着走，我算一下我现在手里还有多少现金，交完过路费可能就剩两百块了，要不要抵押一块地呢。",
    "这个小屏幕虽然只有两寸多，但是配上像素点阵字体还挺复古的，放在桌子中间大家抬头就能看清楚。",
    "刚才是不是有人敲桌子了？没有啊，可能是楼上在搬椅子或者谁把杯子重重放下来了吧。",
    "我们下周二下午开个短会，把需求范围先对齐一下，没必要一次做得太复杂，先跑通最小闭环再说。",
    "外卖还有十分钟送到，谁下楼帮忙拿一下？顺便把门口的快递箱带上来，别忘了带钥匙。",
    "我刚泡了一壶乌龙茶，第一泡有点烫，放两分钟再喝刚好，香味很足而且不太苦。",
    "抽到一号的先挑颜色吧，我随便哪个都行，红色或者蓝色都可以，反正最后拼的还是运气。",
    "如果你觉得声音太吵，长按下面那个键可以把声控先关掉，或者在硬件检测里把音量调低一点。",
    "上次出去旅游拍的照片还没整理呢，等有空挑几张洗出来放到书架上，感觉比一直躺在相册里好。",
    "这边信号好像不太稳，网页刷了半天才出来，要不连一下客厅的无线网，密码写在路由器背面的贴纸上。",
    "今天下午跑完步腿有点酸，但是出完汗整个人轻松多了，晚饭准备简单煮碗面加两个荷包蛋。",
    "这个游戏最刺激的地方就是以为稳赢的时候突然踩到陷阱，一下回到原点，刚才谁还说这局稳了。",
    "你看现在几点了，已经九点半了吗？时间过得真快，这一局打完咱们就早点收摊休息吧。",
    "刚买的新耳机降噪效果不错，坐地铁基本听不到报站声，就是戴久了耳朵会稍微有点闷。",
    "你帮我递一下那个红色的棋子，它滚到卡片盒后面去了。对了，银行的零钱好像不太够找了。",
    "我觉得把常用功能做简单一点最实在，平时根本不会去点那些藏在三层菜单里的设置选项。",
    "冰箱里还有酸奶和水果，吃完饭要不要切点苹果？今天天气挺干的，多喝点温水。",
    "哎呀，差一格就躲过酒店了，这下要破产了！有没有人愿意收我这块铁路地皮，便宜卖给你。",
    "把窗户开一条小缝透透气吧，屋里人多了有点闷，等十分钟再关上免得地暖热气全跑掉了。",
]

CHAT_PARAGRAPHS_TEST = [
    "这局轮到我了吧？等一下，我先把手机消息回完。刚才你走了几步来着，停在蓝色格子上了吗？",
    "今天外面风特别大，阳台上的花盆我都搬进屋里了。幸好昨天把衣服收进来，不然今天肯定吹得到处都是。",
    "你们平时用电脑喜欢外接键盘还是笔记本自带的？我最近换了个矮轴机械键盘，打字手感轻巧不少。",
    "哎，我刚刚看攻略说，开局不要乱买最便宜的那一排地皮，不如存着钱等第二圈抢中间的橙色地块。",
    "晚上吃火锅还是烧烤？火锅在家就能煮，去菜场买点牛肉卷、毛肚、金针菇和娃娃菜，半小时就搞定了。",
    "刚才电视里放的是什么歌，听起来特别耳熟，好像是十多年前很火的电视剧插曲，一时想不起名字了。",
    "咱们一会儿先重新排一下座位吧，我坐这里正好对着空调口，吹得脖子有点凉，换到那边靠墙的位置。",
    "你有没有觉得今年冬天比去年冷一点？早上起床简直不想离开被窝，闹钟响了三遍才爬起来刷牙。",
    "我刚收到快递通知，买的开发板和温度探头已经到菜鸟驿站了，明天午休顺路去取回来试试。",
    "哈哈，这把真是有意思，前面一直稳稳当当，结果临门一脚踩了个零，原地站着看大家往前跑。",
    "咖啡豆快喝完了，下回要不要试试稍微浅烘一点的？果酸味重一点，做美式或者手冲都挺清爽。",
    "你刚才喊的那句话机器没听到吗？可能电视声音太大盖过去了，或者得稍微面向桌子中间一点说话。",
    "下个月假期打算去哪儿玩？听说周边有个古镇人不算多，开车过去也就两个小时，适合周末放空一下。",
    "记得把垃圾袋扎紧放在门边，明早出门顺手扔掉。对了，猫粮碗好像快见底了，一会儿记得添一点。",
    "我觉得做东西就得先看真实数据，光靠纸面上推算很容易想当然，一拿到真桌上跑马上就能看出问题。",
    "哎哟，又踩到机会卡了！快翻开看看上面写的什么，希望是银行发红包，千万别让我倒退三格。",
    "刚才那个菜盐放得稍微重了一点，下次少放半勺生抽。不过汤炖得很鲜，冬天喝一碗浑身都暖和。",
    "电脑内存快满了，后台开了十几个标签页加上编译工具，风扇嗡嗡响个不停，先关掉几个不用的窗口。",
    "你说我们要不要把说明书改成中英文两版？这样国外朋友点开仓库也能一眼看懂怎么烧录怎么玩。",
    "刚刚谁把杯垫弄湿了，抽两张纸巾擦一下桌子吧，别把卡牌边缘给泡翘起来了，这副牌还挺新的。",
    "我这把居然连续两次抽到中间的数字，虽然不太惊险，但也稳稳避开了所有高价旅馆，运气还行。",
    "等雨停了再出门吧，反正也不赶时间。屋里挺暖和的，正好再开一轮快速局，二十分钟就能分出胜负。",
    "这个小玩意儿挂在脖子上还挺轻的，几乎没什么重量感。平时放家里当桌面骰子，出门也能带着玩。",
    "你听见厨房烧水壶响了吗？水开了我去关一下火，顺便拿两个玻璃杯出来给大家都倒点温水。",
    "快来看这张照片，光线角度刚刚好，整个界面清晰得像印刷出来的一样，一点反光和摩尔纹都没有。",
    "那我们就说定了，下周五晚老地方集合，谁迟到谁负责买饮料和零食，这次谁也别想赖账啊。",
    "其实不用每次都喊那么大声，正常聊天的音量就够了，关键是吐字稍微清楚一点，别含在嘴里说。",
    "明天早上九点半有牙医预约，我得提前二十分钟出发，不然早高峰路口堵车肯定来不及。",
    "刚才那局差点就翻盘了，要不是最后一步正好停在你的红色房子上，我手里的现金肯定比你多。",
    "今天真累了一整天，不过回家跟朋友打两局桌游放松一下，感觉心情一下子就舒畅了很多。",
    "你说的那个开源字体挺有味道的，每个像素都干干净净，跟这种复古小卡片边框简直是天生一对。",
    "别忘了把卧室窗帘拉好，早上太阳照进来太刺眼了。晚安啦，明天还要早起赶地铁呢。",
    "刚才是不是误会意思了，我说的不是开始玩扑克，我是说先把桌面上的棋子和筹码摆整齐。",
    "哎，你看他都快走完一圈了，我还卡在起点附近原地踏步，这运气真是没谁了，赶紧给我来个大步吧。",
    "你手机电还够吗？这边插排还有一个空位，需要的话拿过来充着，别玩到一半突然关机了。",
    "我觉得这个方案最省心，不需要买一大堆没用的配件，先把核心的那几个参数测明白再往下走。",
    "外面的云彩好好看，夕阳照过来一片橘红色，赶紧拿手机拍一张留个纪念吧。",
    "这周工作终于收尾了，周末可以彻底睡个懒觉，中午起来做顿丰盛的早午餐犒劳一下自己。",
    "我刚想起一件挺重要的事，家里的洗衣液快用完了，顺手加到购物车里免得下次洗衣服的时候傻眼。",
    "今天这几句闲聊录下来刚好当测试噪音，回头看看在真实聊天环境下到底会不会乱触发。",
]


def wav_duration_sec(path: pathlib.Path) -> float:
    with wave.open(str(path), "rb") as wf:
        return wf.getnframes() / float(wf.getframerate())


def write_wav_8k(path: pathlib.Path, samples: np.ndarray) -> None:
    s16 = np.clip(samples, -32768, 32767).astype(np.int16)
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(8000)
        wf.writeframes(s16.tobytes())


def read_wav_8k(path: pathlib.Path) -> np.ndarray:
    with wave.open(str(path), "rb") as wf:
        assert wf.getframerate() == 8000 and wf.getnchannels() == 1 and wf.getsampwidth() == 2
        return np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float32)


def decode_to_8k_wav(src: pathlib.Path, dst: pathlib.Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(".tmp.wav")
    subprocess.run(
        [
            "ffmpeg", "-y", "-v", "error", "-i", str(src),
            "-ac", "1", "-ar", "8000", "-sample_fmt", "s16",
            str(tmp),
        ],
        check=True,
    )
    tmp.replace(dst)


async def synth_edge_one(sem: asyncio.Semaphore, text: str, voice: str, rate: str, pitch: str, out_wav: pathlib.Path) -> None:
    if out_wav.is_file() and out_wav.stat().st_size > 1000:
        return
    out_wav.parent.mkdir(parents=True, exist_ok=True)
    async with sem:
        mp3_path = out_wav.with_suffix(".tmp.mp3")
        for attempt in range(4):
            try:
                comm = edge_tts.Communicate(text=text, voice=voice, rate=rate, pitch=pitch)
                await comm.save(str(mp3_path))
                if mp3_path.stat().st_size < 200:
                    raise RuntimeError("Empty audio")
                decode_to_8k_wav(mp3_path, out_wav)
                mp3_path.unlink(missing_ok=True)
                return
            except Exception as exc:
                mp3_path.unlink(missing_ok=True)
                if attempt == 3:
                    raise RuntimeError(f"Failed edge-tts ({voice}, {text}): {exc}") from exc
                await asyncio.sleep(1.5 * (attempt + 1))


def synth_say_one(text: str, short_name: str, voice_arg: str, rate_wpm: int, out_wav: pathlib.Path) -> None:
    if out_wav.is_file() and out_wav.stat().st_size > 1000:
        return
    out_wav.parent.mkdir(parents=True, exist_ok=True)
    aiff = out_wav.with_suffix(".tmp.aiff")
    subprocess.run(["say", "-v", voice_arg, "-r", str(rate_wpm), "-o", str(aiff), text], check=True)
    decode_to_8k_wav(aiff, out_wav)
    aiff.unlink(missing_ok=True)


def make_pink_noise(n: int, rng: np.random.Generator) -> np.ndarray:
    white = rng.standard_normal(n).astype(np.float32)
    b0 = b1 = b2 = 0.0
    out = np.empty(n, dtype=np.float32)
    for i in range(n):
        w = float(white[i])
        b0 = 0.997 * b0 + 0.029 * w
        b1 = 0.985 * b1 + 0.032 * w
        b2 = 0.950 * b2 + 0.048 * w
        out[i] = b0 + b1 + b2 + 0.02 * w
    std = float(np.std(out)) + 1e-6
    return out / std


def make_knock(rng: np.random.Generator) -> np.ndarray:
    n = int(0.12 * 8000)
    t = np.arange(n, dtype=np.float32) / 8000.0
    f0 = rng.uniform(220.0, 480.0)
    env = np.exp(-t / rng.uniform(0.008, 0.02))
    sig = np.sin(2.0 * math.pi * f0 * t) * env
    sig += 0.4 * rng.standard_normal(n).astype(np.float32) * np.exp(-t / 0.003)
    return sig * rng.uniform(6000.0, 14000.0)


def make_tone(rng: np.random.Generator) -> np.ndarray:
    n = int(rng.uniform(0.15, 0.45) * 8000)
    t = np.arange(n, dtype=np.float32) / 8000.0
    freq = rng.choice([523.25, 659.25, 783.99, 1046.5, 1318.5])
    env = np.exp(-t / 0.12)
    return np.sin(2.0 * math.pi * freq * t) * env * rng.uniform(3000.0, 9000.0)


def build_stream(wavs: list[pathlib.Path], out_path: pathlib.Path, target_sec: float, seed: int) -> float:
    rng = random.Random(seed)
    np_rng = np.random.default_rng(seed)
    chunks: list[np.ndarray] = []
    total = 0
    target_samples = int(target_sec * 8000)
    order = list(wavs)
    rng.shuffle(order)
    idx = 0
    while total < target_samples:
        p = order[idx % len(order)]
        idx += 1
        if idx % len(order) == 0:
            rng.shuffle(order)
        seg = read_wav_8k(p) * rng.uniform(0.45, 0.95)
        chunks.append(seg)
        total += len(seg)
        # Realistic pause with occasional knock / chiptune tone.
        pause_len = int(rng.uniform(0.3, 1.4) * 8000)
        pause = np.zeros(pause_len, dtype=np.float32)
        if rng.random() < 0.25 and pause_len > 1200:
            kn = make_knock(np_rng)
            st = rng.randint(0, max(0, pause_len - len(kn) - 1))
            pause[st : st + len(kn)] += kn
        elif rng.random() < 0.20 and pause_len > 4000:
            tn = make_tone(np_rng)
            st = rng.randint(0, max(0, pause_len - len(tn) - 1))
            pause[st : st + len(tn)] += tn
        chunks.append(pause)
        total += pause_len

    stream = np.concatenate(chunks)
    # Soft ambient room pink noise floor (~-42 dBFS to -34 dBFS).
    pink = make_pink_noise(len(stream), np_rng) * rng.uniform(220.0, 420.0)
    stream = stream + pink
    write_wav_8k(out_path, stream)
    return len(stream) / 8000.0


def build_confusables(base_phrase: str) -> list[str]:
    extras = []
    if len(base_phrase) >= 4:
        extras += [base_phrase[:2] + "一下", "不要" + base_phrase[2:], base_phrase[2:] + "了吧"]
    seen = set()
    out = []
    for p in DEFAULT_CONFUSABLES + extras:
        if p != base_phrase and p not in seen:
            seen.add(p)
            out.append(p)
    return out


async def main_async(args: argparse.Namespace) -> None:
    root = CACHE_ROOT / args.slug
    phrase = args.phrase
    confusables = build_confusables(phrase)

    sem = asyncio.Semaphore(4)
    tasks = []

    # 1. Train positives (8 Neural x 5 rates x 3 pitches = 120)
    pos_train_dir = root / "pos_train"
    rates_tr = ["-15%", "-5%", "+0%", "+10%", "+20%"]
    pitches_tr = ["-4Hz", "+0Hz", "+4Hz"]
    for v in TRAIN_NEURAL:
        for r in rates_tr:
            for p in pitches_tr:
                tag = f"{v}_r{r.replace('%','p')}_p{p}"
                tasks.append(synth_edge_one(sem, phrase, v, r, p, pos_train_dir / f"{tag}.wav"))

    # 2. Held-out unseen test positives (3 Neural x 3 rates x 3 pitches = 27)
    pos_test_dir = root / "pos_test"
    rates_te = ["-15%", "+0%", "+15%"]
    pitches_te = ["-3Hz", "+0Hz", "+3Hz"]
    for v in TEST_NEURAL:
        for r in rates_te:
            for p in pitches_te:
                tag = f"{v}_r{r.replace('%','p')}_p{p}"
                tasks.append(synth_edge_one(sem, phrase, v, r, p, pos_test_dir / f"{tag}.wav"))

    # 3. Hard confusable negatives (train + test unseen speakers)
    neg_train_dir = root / "neg_train"
    neg_test_dir = root / "neg_test"
    for i, cphrase in enumerate(confusables):
        for v in TRAIN_NEURAL:
            tasks.append(synth_edge_one(sem, cphrase, v, "+0%", "+0Hz", neg_train_dir / f"c{i:02d}_{v}.wav"))
        for v in TEST_NEURAL:
            tasks.append(synth_edge_one(sem, cphrase, v, "+0%", "+0Hz", neg_test_dir / f"c{i:02d}_{v}.wav"))

    # 4. Continuous conversation paragraphs (train + test unseen speakers)
    chat_tr_dir = root / "chat_train"
    chat_te_dir = root / "chat_test"
    chat_tr_wavs = []
    for i, para in enumerate(CHAT_PARAGRAPHS_TRAIN):
        v = TRAIN_NEURAL[i % len(TRAIN_NEURAL)]
        wav_p = chat_tr_dir / f"p{i:02d}_{v}.wav"
        chat_tr_wavs.append(wav_p)
        tasks.append(synth_edge_one(sem, para, v, "+0%", "+0Hz", wav_p))
    chat_te_wavs = []
    for i, para in enumerate(CHAT_PARAGRAPHS_TEST):
        v = TEST_NEURAL[i % len(TEST_NEURAL)]
        wav_p = chat_te_dir / f"p{i:02d}_{v}.wav"
        chat_te_wavs.append(wav_p)
        tasks.append(synth_edge_one(sem, para, v, "+0%", "+0Hz", wav_p))

    print(f"Synthesizing/checking {len(tasks)} edge-tts clips into {root} (concurrency=4)...")
    done = 0
    batch = 40
    for start in range(0, len(tasks), batch):
        await asyncio.gather(*tasks[start : start + batch])
        done += min(batch, len(tasks) - start)
        print(f"  progress: {done}/{len(tasks)}", flush=True)

    # 5. Extra train diversity via local macOS `say` (train split only)
    for short, varg in TRAIN_MACOS_SAY:
        for wpm in (150, 185, 225):
            synth_say_one(phrase, short, varg, wpm, pos_train_dir / f"say_{short}_r{wpm}.wav")

    # Save phrase metadata for confusable labels.
    meta = root / "confusables.txt"
    meta.write_text("\n".join(confusables) + "\n", encoding="utf-8")

    # Build long continuous streams
    tr_stream = root / "train_stream.wav"
    te_stream = root / "test_stream_10min.wav"
    tr_dur = build_stream(chat_tr_wavs, tr_stream, target_sec=360.0, seed=101)
    te_dur = build_stream(chat_te_wavs, te_stream, target_sec=620.0, seed=202)
    print(f"Streams ready: train_stream={tr_dur:.1f}s ({tr_dur/60:.2f}m), test_stream_10min={te_dur:.1f}s ({te_dur/60:.2f}m)")
    print(f"Dataset summary: pos_train={len(list(pos_train_dir.glob('*.wav')))}, pos_test={len(list(pos_test_dir.glob('*.wav')))}, "
          f"neg_train={len(list(neg_train_dir.glob('*.wav')))}, neg_test={len(list(neg_test_dir.glob('*.wav')))}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phrase", default="开始摇号")
    parser.add_argument("--slug", default="kaishiyaohao")
    args = parser.parse_args()
    asyncio.run(main_async(args))


if __name__ == "__main__":
    main()
