#!/usr/bin/env python3
"""Train V3 pure-C99 zero-NN wake-word model:
Window-CMVN 5-frame spliced MFCC + Structured Discriminative Semi-Markov Monotonic DP.

Strictly zero access to pos_test, neg_test, chat_test, or test_stream_10min.wav!
All features are extracted via the exact C99 ww_extract binary (zero training-serving skew).
"""

import argparse
import math
import pathlib
import random
import re
import struct
import subprocess
import tempfile
import time
import warnings
import wave
import numpy as np
from sklearn.linear_model import LogisticRegression

warnings.filterwarnings("ignore")

CACHE_ROOT = pathlib.Path.home() / ".cache" / "physlab" / "wakeword_data"
REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
WW_SRC = REPO_ROOT / "libs" / "wake_word" / "wake_word.c"
WW_INC = REPO_ROOT / "libs" / "wake_word"
EXT_SRC = REPO_ROOT / "evals" / "wakeword" / "ww_extract.c"

SR = 8000
HOP = 160            # 20 ms hop @ 8 kHz
WIN_FRAMES = 72      # 1.44 s sliding window
BASE_DIM = 13        # 12 CMVN-MFCC + 1 normalized delta-energy
SPLICE = (-4, -2, 0, 2, 4)
FEAT_DIM = len(SPLICE) * BASE_DIM  # 65
EVAL_STRIDE = 2      # 40 ms scoring interval
END_SLACK = 4
DP_NEG_INF = -100000000
INV_D_Q12 = [0, 4096, 2048, 1365, 1024, 819, 683, 585, 512, 455, 410, 372, 341]

# 4 speaker-disjoint folds across the 8 neural train speakers (macOS say voices always in train folds).
SPEAKER_FOLDS = [
    {"zh-CN-XiaoxiaoNeural", "zh-CN-YunjianNeural"},
    {"zh-CN-YunxiNeural", "zh-CN-XiaoyiNeural"},
    {"zh-CN-YunxiaNeural", "zh-CN-liaoning-XiaobeiNeural"},
    {"zh-TW-HsiaoChenNeural", "zh-TW-YunJheNeural"},
]


def compile_extractor(out_bin: pathlib.Path) -> None:
    subprocess.run(
        [
            "clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
            f"-I{WW_INC}", str(EXT_SRC), str(WW_SRC), "-o", str(out_bin),
        ],
        check=True,
    )


def read_wav(path: pathlib.Path) -> np.ndarray:
    with wave.open(str(path), "rb") as wf:
        assert wf.getframerate() == SR and wf.getnchannels() == 1 and wf.getsampwidth() == 2
        return np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float32)


def write_wav(path: pathlib.Path, x: np.ndarray) -> None:
    s16 = np.clip(x, -32768, 32767).astype(np.int16)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SR)
        wf.writeframes(s16.tobytes())


def trim_silence(x: np.ndarray, thr: float = 200.0, pad: int = 160) -> np.ndarray:
    idx = np.where(np.abs(x) > thr)[0]
    if len(idx) == 0:
        return x
    return x[max(0, int(idx[0]) - pad) : min(len(x), int(idx[-1]) + pad + 1)]


def resamp(x: np.ndarray, factor: float) -> np.ndarray:
    n2 = max(160, int(round(len(x) / factor)))
    return np.interp(np.linspace(0, len(x) - 1, n2), np.arange(len(x)), x).astype(np.float32)


def apply_eq(x: np.ndarray, alpha: float) -> np.ndarray:
    if abs(alpha) < 1e-3:
        return x
    y = np.empty_like(x)
    if alpha > 0:
        y[0] = x[0]
        y[1:] = x[1:] - alpha * x[:-1]
    else:
        a = -alpha
        acc = 0.0
        for i in range(len(x)):
            acc = (1.0 - a) * float(x[i]) + a * acc
            y[i] = acc
    return y * ((float(np.std(x)) + 1e-6) / (float(np.std(y)) + 1e-6))


def apply_desk_reverb(x: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    """Light tabletop early reflections (2.5 / 7.0 / 14.0 ms, 60 ms RIR, RMS-normalized)."""
    rir_len = int(0.060 * SR)
    rir = np.zeros(rir_len, dtype=np.float32)
    rir[0] = 1.0
    for delay_ms, amp in ((2.5, 0.22), (7.0, 0.14), (14.0, 0.09)):
        d = int(round(delay_ms * SR / 1000.0)) + int(rng.integers(-3, 4))
        d = max(1, min(rir_len - 1, d))
        sign = -1.0 if int(rng.integers(0, 2)) == 0 else 1.0
        rir[d] += sign * amp
    rir /= (float(np.sqrt(np.sum(rir * rir))) + 1e-8)
    y = np.convolve(x, rir, mode="full")[: len(x)].astype(np.float32)
    return y * ((float(np.std(x)) + 1e-6) / (float(np.std(y)) + 1e-6))


def apply_folotoy_lpf(x: np.ndarray, rng: np.random.Generator) -> np.ndarray:
    """Gentle 1-pole LPF matching FoloToy MEMS cavity roll-off."""
    return apply_eq(x, -float(rng.uniform(0.35, 0.60)))


def speech_band_rms(x: np.ndarray) -> np.ndarray:
    """20 ms frame RMS in the 300-3800 Hz speech band (rejects ES8311 1/f^2 floor)."""
    if len(x) < 256:
        return np.zeros((0,), dtype=np.float32)
    freqs = np.fft.rfftfreq(256, 1.0 / SR)
    sp_mask = (freqs >= 300.0) & (freqs <= 3800.0)
    win = np.hanning(256).astype(np.float32)
    n_f = (len(x) - 256) // HOP
    out = np.zeros(n_f, dtype=np.float32)
    for i in range(n_f):
        sp = np.abs(np.fft.rfft(x[i * HOP : i * HOP + 256] * win))
        out[i] = float(np.sqrt(np.sum(sp[sp_mask] ** 2) / (256.0 * 128.0)))
    return out


def segment_real_positives(t1: np.ndarray) -> list[tuple[float, float]]:
    """Auto-segment positive utterances from real ES8311 +36 dB capture."""
    sb = speech_band_rms(t1)
    if len(sb) == 0:
        return []
    fl = float(np.percentile(sb, 15.0))
    thr = fl * 2.5
    act = sb > thr
    spans: list[list[int]] = []
    i = 0
    while i < len(act):
        if act[i]:
            j = i + 1
            while j < len(act) and act[j]:
                j += 1
            spans.append([i, j])
            i = j
        else:
            i += 1
    merged: list[list[int]] = []
    for sp in spans:
        if merged and (sp[0] - merged[-1][1]) <= 18:
            merged[-1][1] = sp[1]
        else:
            merged.append(sp)
    utts: list[tuple[float, float]] = []
    for st, ed in merged:
        dur = (ed - st) * (HOP / float(SR))
        if 0.35 <= dur <= 1.80:
            utts.append((round(st * (HOP / float(SR)), 2), round(ed * (HOP / float(SR)), 2)))
    return utts


def extract_real_noise_bank(t1: np.ndarray, t2: np.ndarray) -> np.ndarray:
    """Collect contiguous quiet spans (>= 1.0 s) across real captures for smooth noise mixing."""
    chunks: list[np.ndarray] = []
    for sig in (t1, t2):
        sb = speech_band_rms(sig)
        if len(sb) == 0:
            continue
        fl = float(np.percentile(sb, 15.0))
        quiet_thr = fl * 1.6
        n_f = len(sb)
        peaks = np.array(
            [float(np.max(np.abs(sig[i * HOP : i * HOP + HOP]))) for i in range(n_f)],
            dtype=np.float32,
        )
        is_q = (sb <= quiet_thr) & (peaks < 2500.0)
        i = 0
        while i < n_f:
            if is_q[i]:
                j = i + 1
                while j < n_f and is_q[j]:
                    j += 1
                if (j - i) >= 50:  # >= 1.0 s contiguous quiet span
                    chunks.append(sig[i * HOP : j * HOP].copy())
                i = j
            else:
                i += 1
    return np.concatenate(chunks) if chunks else np.zeros((0,), dtype=np.float32)


def slice_real_noise(bank: np.ndarray, n: int, rng: np.random.Generator) -> np.ndarray:
    if n <= len(bank):
        st = int(rng.integers(0, len(bank) - n + 1))
        return bank[st : st + n].copy()
    reps = (n // len(bank)) + 2
    st = int(rng.integers(0, len(bank)))
    return np.tile(bank, reps)[st : st + n].copy()


def make_pink_noise(n: int, rng: np.random.Generator) -> np.ndarray:
    w = rng.standard_normal(n).astype(np.float32)
    W = np.fft.rfft(w)
    freqs = np.maximum(np.fft.rfftfreq(n, 1.0 / SR), 20.0)
    y = np.fft.irfft(W / np.sqrt(freqs), n=n).astype(np.float32)
    return y / (float(np.std(y)) + 1e-6)


def make_knock(rng: np.random.Generator) -> np.ndarray:
    n = int(0.12 * SR)
    t = np.arange(n, dtype=np.float32) / SR
    sig = np.sin(2.0 * math.pi * rng.uniform(220.0, 480.0) * t) * np.exp(-t / rng.uniform(0.008, 0.02))
    sig += 0.4 * rng.standard_normal(n).astype(np.float32) * np.exp(-t / 0.003)
    return sig * rng.uniform(6000.0, 14000.0)


def make_tone(rng: np.random.Generator) -> np.ndarray:
    n = int(rng.uniform(0.15, 0.40) * SR)
    t = np.arange(n, dtype=np.float32) / SR
    freq = float(rng.choice([523.25, 659.25, 783.99, 1046.5, 1318.5]))
    return np.sin(2.0 * math.pi * freq * t) * np.exp(-t / 0.12) * rng.uniform(3000.0, 8000.0)


def extract_wwf2(
    ext_bin: pathlib.Path, wav_path: pathlib.Path, tmp_wwf: pathlib.Path, hop_stride: int = EVAL_STRIDE
) -> tuple[np.ndarray, np.ndarray]:
    subprocess.run([str(ext_bin), str(wav_path), str(tmp_wwf), str(hop_stride)], check=True)
    raw = tmp_wwf.read_bytes()
    if len(raw) < 12:
        return np.zeros((0,), dtype=np.uint32), np.zeros((0, WIN_FRAMES, BASE_DIM), dtype=np.int16)
    magic, win_f, base_d = struct.unpack_from("<III", raw, 0)
    assert magic == 0x32465757 and win_f == WIN_FRAMES and base_d == BASE_DIM
    elems = win_f * base_d
    rec_bytes = 4 + elems * 2
    n = (len(raw) - 12) // rec_bytes
    if n == 0:
        return np.zeros((0,), dtype=np.uint32), np.zeros((0, WIN_FRAMES, BASE_DIM), dtype=np.int16)
    arr = np.frombuffer(raw, dtype=np.uint8, offset=12, count=n * rec_bytes).reshape(n, rec_bytes)
    hops = np.ascontiguousarray(arr[:, :4]).view(np.uint32).ravel()
    base_q6 = np.ascontiguousarray(arr[:, 4:]).view(np.int16).reshape(n, WIN_FRAMES, BASE_DIM)
    return hops, base_q6


def splice_base_q6_to_float(base_q6: np.ndarray) -> np.ndarray:
    """Convert [N, 72, 13] int16 Q6 base features -> [N, 72, 65] float32 spliced features."""
    if len(base_q6) == 0:
        return np.zeros((0, WIN_FRAMES, FEAT_DIM), dtype=np.float32)
    b = base_q6.astype(np.float32) / 64.0
    pb = np.pad(b, ((0, 0), (4, 4), (0, 0)), mode="edge")
    return np.concatenate([pb[:, 4 + off : 4 + off + WIN_FRAMES, :] for off in SPLICE], axis=2).astype(np.float32)


def splice_base_q6_int(base_q6: np.ndarray) -> np.ndarray:
    """Convert [N, 72, 13] int16 Q6 base features -> [N, 72, 65] int16 spliced features."""
    if len(base_q6) == 0:
        return np.zeros((0, WIN_FRAMES, FEAT_DIM), dtype=np.int16)
    pb = np.pad(base_q6, ((0, 0), (4, 4), (0, 0)), mode="edge")
    return np.concatenate([pb[:, 4 + off : 4 + off + WIN_FRAMES, :] for off in SPLICE], axis=2)


def c_div_trunc(a: np.ndarray, d: int) -> np.ndarray:
    """Exact C-style signed integer division truncating toward zero."""
    neg = a < 0
    pos_q = np.abs(a) // d
    return np.where(neg, -pos_q, pos_q)


def dp_batch_float(
    E: np.ndarray, d_min: int = 2, d_max: int = 10, cap_pos: float = 2.0, cap_neg: float = -4.0, need_back: bool = False
) -> tuple[np.ndarray, np.ndarray | None, np.ndarray]:
    N, L, S = E.shape
    ps = np.zeros((N, L + 1, S), dtype=np.float32)
    ps[:, 1:, :] = np.cumsum(E, axis=1)
    dp = np.full((N, L + 1, S), -1e9, dtype=np.float32)
    back = np.zeros((N, L + 1, S), dtype=np.int8) if need_back else None
    inv_d = {d: 1.0 / d for d in range(d_min, d_max + 1)}

    for t in range(d_min, L + 1):
        d_hi = min(d_max, t)
        bv = np.full(N, -1e9, dtype=np.float32)
        bd = np.full(N, d_min, dtype=np.int8) if need_back else None
        for d in range(d_min, d_hi + 1):
            m = np.clip((ps[:, t, 0] - ps[:, t - d, 0]) * inv_d[d], cap_neg, cap_pos)
            mk = m > bv
            bv = np.where(mk, m, bv)
            if need_back:
                bd = np.where(mk, d, bd)
        dp[:, t, 0] = bv
        if need_back:
            back[:, t, 0] = bd

    for s in range(1, S):
        for t in range((s + 1) * d_min, L + 1):
            d_hi = min(d_max, t - s * d_min)
            bv = np.full(N, -1e9, dtype=np.float32)
            bd = np.full(N, d_min, dtype=np.int8) if need_back else None
            for d in range(d_min, d_hi + 1):
                m = np.clip((ps[:, t, s] - ps[:, t - d, s]) * inv_d[d], cap_neg, cap_pos)
                cand = dp[:, t - d, s - 1] + m
                mk = cand > bv
                bv = np.where(mk, cand, bv)
                if need_back:
                    bd = np.where(mk, d, bd)
            dp[:, t, s] = bv
            if need_back:
                back[:, t, s] = bd

    st_end = max(S * d_min, L - END_SLACK)
    tail = dp[:, st_end : L + 1, S - 1]
    rel_best = np.argmax(tail, axis=1)
    return tail[np.arange(N), rel_best], back, st_end + rel_best


def dp_batch_int_exact(
    base_q6: np.ndarray,
    W_q: np.ndarray,
    gains_q16: list[int],
    biases_q8: list[int],
    d_min: int = 2,
    d_max: int = 10,
    cap_pos_q8: int = 512,
    cap_neg_q8: int = -1024,
) -> np.ndarray:
    """Bit-exact integer mirror of wake_word.c score_current_window() returning Q8 scores."""
    N = len(base_q6)
    if N == 0:
        return np.zeros((0,), dtype=np.int32)
    S = W_q.shape[0]
    X_int = splice_base_q6_int(base_q6).astype(np.int64)  # [N, 72, 65]
    W_i64 = W_q.astype(np.int64)                          # [S, 65]
    L = WIN_FRAMES
    dp_prev = np.full((N, L + 1), DP_NEG_INF, dtype=np.int64)
    e_psum = np.zeros((N, L + 1), dtype=np.int64)
    half_inf = DP_NEG_INF // 2

    for s in range(S):
        dot = np.einsum("nld,d->nl", X_int, W_i64[s])
        e_q8 = c_div_trunc(dot * int(gains_q16[s]), 65536) + int(biases_q8[s])
        e_q8 = np.clip(e_q8, -16384, 16384)
        e_psum[:, 1:] = np.cumsum(e_q8, axis=1)

        dp_curr = np.full((N, L + 1), DP_NEG_INF, dtype=np.int64)
        t_start = (s + 1) * d_min
        for t in range(t_start, L + 1):
            d_hi = min(d_max, t if s == 0 else (t - s * d_min))
            best_t = np.full(N, DP_NEG_INF, dtype=np.int64)
            for d in range(d_min, d_hi + 1):
                if s == 0:
                    prev = 0
                    valid = True
                else:
                    prev = dp_prev[:, t - d]
                    valid = prev > half_inf
                seg_sum = e_psum[:, t] - e_psum[:, t - d]
                seg_mean = c_div_trunc(seg_sum * INV_D_Q12[d], 4096)
                seg_mean = np.clip(seg_mean, cap_neg_q8, cap_pos_q8)
                cand = prev + seg_mean
                if s == 0:
                    best_t = np.maximum(best_t, cand)
                else:
                    best_t = np.where(valid & (cand > best_t), cand, best_t)
            dp_curr[:, t] = best_t
        dp_prev = dp_curr

    st_end = max(S * d_min, L - END_SLACK)
    return np.max(dp_prev[:, st_end : L + 1], axis=1).astype(np.int32)


def quantize_states(W: np.ndarray, B: np.ndarray) -> tuple[np.ndarray, list[int], list[int]]:
    S = W.shape[0]
    W_q = np.zeros_like(W, dtype=np.int8)
    gains_q16: list[int] = []
    biases_q8: list[int] = []
    for s in range(S):
        mx = float(np.max(np.abs(W[s]))) + 1e-12
        q_scale = 127.0 / mx
        W_q[s] = np.clip(np.round(W[s] * q_scale), -127, 127).astype(np.int8)
        g_q16 = int(round(262144.0 / q_scale))
        if g_q16 < 1:
            g_q16 = 1
        gains_q16.append(g_q16)
        biases_q8.append(int(round(float(B[s]) * 256.0)))
    return W_q, gains_q16, biases_q8


def train_structured_dp(
    P_arr: np.ndarray,
    P_bounds: list[tuple[int, int]],
    N_arr: np.ndarray,
    S: int = 12,
    d_min: int = 2,
    d_max: int = 10,
    cap_pos: float = 2.0,
    cap_neg: float = -4.0,
    l2: float = 0.08,
    n_iters: int = 38,
    margin: float = 4.0,
    seed: int = 7,
) -> tuple[np.ndarray, np.ndarray]:
    # Step 1: fast per-state LogisticRegression initialization on uniform segments
    rs = np.random.default_rng(seed)
    n_sub = min(400, len(N_arr))
    sub_n = N_arr[rs.choice(len(N_arr), size=n_sub, replace=False)][:, ::3, :].reshape(-1, FEAT_DIM)
    W = np.zeros((S, FEAT_DIM), dtype=np.float32)
    B = np.zeros((S,), dtype=np.float32)

    for s in range(S):
        pf = []
        for i, (a, b) in enumerate(P_bounds):
            edges = np.linspace(a, b, S + 1).astype(int)
            ea = max(0, min(WIN_FRAMES - 1, int(edges[s])))
            eb = max(ea + 1, min(WIN_FRAMES, int(edges[s + 1])))
            pf.append(P_arr[i, ea:eb])
        Xp = np.concatenate(pf, axis=0)
        X = np.concatenate([Xp, sub_n], axis=0)
        y = np.concatenate([np.ones(len(Xp)), np.zeros(len(sub_n))])
        sw = np.concatenate([np.full(len(Xp), len(sub_n) / float(len(Xp))), np.ones(len(sub_n))])
        clf = LogisticRegression(C=0.1, max_iter=300)
        clf.fit(X, y, sample_weight=sw)
        W[s] = clf.coef_[0]
        B[s] = clf.intercept_[0]

    # Step 2: Structured Discriminative Adam directly on Semi-Markov DP path score
    mW = np.zeros_like(W)
    vW = np.zeros_like(W)
    mB = np.zeros_like(B)
    vB = np.zeros_like(B)
    lr = 0.08
    hard_k = max(450, min(750, int(round(len(N_arr) * 0.16))))
    hard_N = N_arr[: min(hard_k, len(N_arr))]

    for it in range(1, n_iters + 1):
        if it == 1 or it % 6 == 0:
            En_all = np.einsum("nld,sd->nls", N_arr, W) + B[None, None, :]
            sc_all, _, _ = dp_batch_float(En_all, d_min, d_max, cap_pos, cap_neg, need_back=False)
            hard_N = N_arr[np.argsort(-sc_all)[:hard_k]]

        gW = np.zeros_like(W)
        gB = np.zeros_like(B)

        Ep = np.einsum("nld,sd->nls", P_arr, W) + B[None, None, :]
        scp, backp, btp = dp_batch_float(Ep, d_min, d_max, cap_pos, cap_neg, need_back=True)
        d_scp = -1.0 / (1.0 + np.exp(np.clip(scp - margin, -30.0, 30.0))) / len(P_arr)
        for i in range(len(P_arr)):
            if abs(d_scp[i]) < 1e-6:
                continue
            cur = int(btp[i])
            for s in range(S - 1, -1, -1):
                d = int(backp[i, cur, s])
                a, b = cur - d, cur
                cur = a
                if d <= 0:
                    break
                if float(np.mean(Ep[i, a:b, s])) < cap_pos:
                    gW[s] += d_scp[i] * np.mean(P_arr[i, a:b], axis=0)
                    gB[s] += d_scp[i]

        En = np.einsum("nld,sd->nls", hard_N, W) + B[None, None, :]
        scn, backn, btn = dp_batch_float(En, d_min, d_max, cap_pos, cap_neg, need_back=True)
        d_scn = (2.5 / len(hard_N)) / (1.0 + np.exp(np.clip(-(scn + margin), -30.0, 30.0)))
        for i in range(len(hard_N)):
            if abs(d_scn[i]) < 1e-6:
                continue
            cur = int(btn[i])
            for s in range(S - 1, -1, -1):
                d = int(backn[i, cur, s])
                a, b = cur - d, cur
                cur = a
                if d <= 0:
                    break
                if float(np.mean(En[i, a:b, s])) > cap_neg:
                    gW[s] += d_scn[i] * np.mean(hard_N[i, a:b], axis=0)
                    gB[s] += d_scn[i]

        gW += l2 * W
        mW = 0.9 * mW + 0.1 * gW
        vW = 0.999 * vW + 0.001 * (gW * gW)
        mB = 0.9 * mB + 0.1 * gB
        vB = 0.999 * vB + 0.001 * (gB * gB)
        W -= lr * (mW / (1.0 - 0.9 ** it)) / (np.sqrt(vW / (1.0 - 0.999 ** it)) + 1e-8)
        B -= lr * (mB / (1.0 - 0.9 ** it)) / (np.sqrt(vB / (1.0 - 0.999 ** it)) + 1e-8)

    return W, B


def max_consec_score(hops: np.ndarray, scores: np.ndarray, min_consec: int) -> int:
    if len(scores) < min_consec:
        return DP_NEG_INF
    best = DP_NEG_INF
    for i in range(len(scores) - min_consec + 1):
        ok = True
        for j in range(1, min_consec):
            if int(hops[i + j]) - int(hops[i + j - 1]) > EVAL_STRIDE + 1:
                ok = False
                break
        if ok:
            m = int(np.min(scores[i : i + min_consec]))
            if m > best:
                best = m
    return best


def count_stream_triggers(
    hops: np.ndarray, scores: np.ndarray, thr_q8: int, min_consec: int, cooldown_hops: int = 60
) -> int:
    consec = 0
    cool_until = -1
    trigs = 0
    prev_h = -999
    for h, s in zip(hops, scores):
        h = int(h)
        if h < cool_until:
            consec = 0
            continue
        if h - prev_h > EVAL_STRIDE + 1:
            consec = 0
        prev_h = h
        if int(s) >= thr_q8:
            consec += 1
            if consec >= min_consec:
                trigs += 1
                consec = 0
                cool_until = h + cooldown_hops
        else:
            consec = 0
    return trigs


def pick_canon_window(
    hops: np.ndarray, base_q6: np.ndarray, word_st_sample: int, word_ed_sample: int
) -> tuple[np.ndarray, tuple[int, int]] | None:
    if len(hops) == 0:
        return None
    word_st_hop = word_st_sample // HOP
    word_ed_hop = (word_ed_sample + HOP - 1) // HOP
    target_hop = max(WIN_FRAMES, word_ed_hop + 2)
    idx = int(np.argmin(np.abs(hops.astype(np.int64) - target_hop)))
    chosen_hop = int(hops[idx])
    win_start_hop = chosen_hop - WIN_FRAMES
    rel_st = max(0, min(WIN_FRAMES - 2, word_st_hop - win_start_hop))
    rel_ed = max(rel_st + 2, min(WIN_FRAMES, word_ed_hop - win_start_hop + 1))
    return base_q6[idx], (rel_st, rel_ed)


def speaker_from_pos_name(name: str) -> str:
    return "MACOS_SAY" if name.startswith("say_") else name.split("_r", 1)[0]


def speaker_from_neg_name(name: str) -> str:
    m = re.match(r"^c\d+_(.+)\.wav$", name)
    return m.group(1) if m else "UNKNOWN"


def speaker_from_chat_name(name: str) -> str:
    m = re.match(r"^p\d+_(.+)\.wav$", name)
    return m.group(1) if m else "UNKNOWN"


def export_model_c(
    out_path: pathlib.Path,
    sym_prefix: str,
    phrase: str,
    W_q: np.ndarray,
    gains_q16: list[int],
    biases_q8: list[int],
    thr_q8: int,
    min_consec: int,
    d_min: int,
    d_max: int,
    cap_pos_q8: int,
    cap_neg_q8: int,
) -> int:
    S, D = W_q.shape
    lines = [
        f'// Auto-generated V3 zero-NN Semi-Markov DP wake-word model for "{phrase}" (Q8 logit).',
        f"// States: {S}, d=[{d_min},{d_max}], feat_dim: {D}, weights: {S * D} bytes, min_consec_hits: {min_consec}.",
        '#include "wake_word.h"',
        "",
        f"static const int8_t s_{sym_prefix}_weights[{S * D}] = {{",
    ]
    flat = W_q.ravel()
    for i in range(0, len(flat), 13):
        chunk = ", ".join(f"{int(v):4d}" for v in flat[i : i + 13])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")
    lines.append(f"static const int32_t s_{sym_prefix}_biases_q8[{S}] = {{ " + ", ".join(f"{b}L" for b in biases_q8) + " };")
    lines.append(f"static const int32_t s_{sym_prefix}_gains_q16[{S}] = {{ " + ", ".join(f"{g}L" for g in gains_q16) + " };")
    lines.append("")
    lines.append(f"const wake_word_model_t g_{sym_prefix}_model = {{")
    lines.append(f"    .num_states = {S}u,")
    lines.append(f"    .d_min = {d_min}u,")
    lines.append(f"    .d_max = {d_max}u,")
    lines.append(f"    .min_consec_hits = {min_consec}u,")
    lines.append(f"    .feat_dim = {D}u,")
    lines.append(f"    .cap_pos_q8 = {cap_pos_q8},")
    lines.append(f"    .cap_neg_q8 = {cap_neg_q8},")
    lines.append(f"    .threshold_q8 = {thr_q8}L,")
    lines.append(f"    .weights = s_{sym_prefix}_weights,")
    lines.append(f"    .biases_q8 = s_{sym_prefix}_biases_q8,")
    lines.append(f"    .gains_q16 = s_{sym_prefix}_gains_q16,")
    lines.append("};")
    lines.append("")
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return S * D + S * 8 + 32


def main() -> None:
    t0 = time.time()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--phrase", default="开始摇号")
    parser.add_argument("--slug", default="kaishiyaohao")
    parser.add_argument("--out", default="")
    args = parser.parse_args()

    data_root = CACHE_ROOT / args.slug
    out_c = pathlib.Path(args.out) if args.out else (REPO_ROOT / "apps" / "passport-hub" / "main" / f"kw_{args.slug}.c")
    rng = np.random.default_rng(2026)

    pos_wavs = sorted((data_root / "pos_train").glob("*.wav"))
    neg_wavs = sorted((data_root / "neg_train").glob("*.wav"))
    chat_wavs = sorted((data_root / "chat_train").glob("*.wav"))
    assert pos_wavs and neg_wavs and chat_wavs, f"Training dataset missing under {data_root}"

    print(f"V3.4 Training on {len(pos_wavs)} pos_train, {len(neg_wavs)} neg_train, {len(chat_wavs)} chat_train")
    print("(Strictly zero access to pos_test / neg_test / chat_test / test_stream_10min!)")

    real_dir = data_root / "real_device"
    t1_path = real_dir / "take1_pos_raw.wav"
    t2_path = real_dir / "take2_neg_raw.wav"
    real_utts: list[tuple[float, float]] = []
    real_noise_bank = np.zeros((0,), dtype=np.float32)
    real_t1 = np.zeros((0,), dtype=np.float32)
    real_neg_chunks: list[np.ndarray] = []
    use_real_device = False

    if t1_path.exists() and t2_path.exists():
        real_t1 = read_wav(t1_path)
        real_t2 = read_wav(t2_path)
        real_utts = segment_real_positives(real_t1)
        print(f"Real Take 1 auto-segmented {len(real_utts)} utterances: {real_utts}")
        assert len(real_utts) >= 5, f"Expected >= 5 real utterances in {t1_path}, got {len(real_utts)}"
        bank_cand = extract_real_noise_bank(real_t1, real_t2)
        bank_sec = len(bank_cand) / float(SR)
        if bank_sec >= 3.0:
            real_noise_bank = bank_cand
            use_real_device = True
            start_i = int(1.5 * SR) if (len(real_t2) > int(1.5 * SR) and float(np.max(np.abs(real_t2[: int(1.5 * SR)]))) > 10000.0) else 0
            rem = real_t2[start_i:]
            cuts = np.linspace(0, len(rem), 5).astype(int)
            real_neg_chunks = [rem[cuts[k] : cuts[k + 1]] for k in range(4)]
            print(
                f"Real ES8311 noise bank: {bank_sec:.2f}s | Take 2 neg start={start_i / float(SR):.2f}s "
                f"chunks={[round(len(c) / float(SR), 2) for c in real_neg_chunks]}"
            )
        else:
            print(f"Warning: real noise bank too short ({bank_sec:.2f}s < 3.0s); falling back to pink-noise training.")

    chat_by_spk: dict[str, list[np.ndarray]] = {}
    for p in chat_wavs:
        chat_by_spk.setdefault(speaker_from_chat_name(p.name), []).append(read_wav(p))
    all_chat_list = [seg for segs in chat_by_spk.values() for seg in segs]

    S, d_min, d_max = 14, 2, 9
    cap_pos_f, cap_neg_f = 2.0, -4.0
    cap_pos_q8, cap_neg_q8 = 512, -1024
    real_rep = 2

    fold_streams: list[tuple[float, np.ndarray, np.ndarray]] = []
    pos_items = []
    neg_items = []
    real_pos_items = []
    real_neg_streams: list[tuple[np.ndarray, np.ndarray]] = []

    with tempfile.TemporaryDirectory(prefix="physlab_ww3_") as td:
        tmp_dir = pathlib.Path(td)
        ext_bin = tmp_dir / "ww_extract"
        compile_extractor(ext_bin)
        tmp_wav = tmp_dir / "aug.wav"
        tmp_wwf = tmp_dir / "out.wwf"

        # 1. Build 4 strictly speaker-disjoint continuous OOF streams from chat_train ONLY
        for fi, val_spks in enumerate(SPEAKER_FOLDS):
            segs: list[np.ndarray] = []
            for spk in sorted(val_spks):
                segs.extend(chat_by_spk.get(spk, []))
            r = random.Random(300 + fi)
            nr = np.random.default_rng(300 + fi)
            chunks: list[np.ndarray] = []
            for _ in range(2):
                order = list(segs)
                r.shuffle(order)
                for s in order:
                    if use_real_device:
                        seg_s = apply_folotoy_lpf(s, nr) if (r.random() < 0.5) else s
                        chunks.append(seg_s * r.uniform(0.35, 0.90))
                    else:
                        chunks.append(s * r.uniform(0.45, 0.95))
                    plen = int(r.uniform(0.3, 1.2) * SR)
                    pause = np.zeros(plen, dtype=np.float32)
                    if r.random() < 0.25 and plen > 1200:
                        kn = make_knock(nr)
                        pause[: len(kn)] += kn
                    elif r.random() < 0.15 and plen > 3600:
                        tn = make_tone(nr)
                        pause[: len(tn)] += tn
                    chunks.append(pause)
            stream = np.concatenate(chunks)
            if use_real_device:
                stream = (
                    stream
                    + slice_real_noise(real_noise_bank, len(stream), nr) * 0.8
                    + make_pink_noise(len(stream), nr) * 180.0
                )
            else:
                stream = stream + make_pink_noise(len(stream), nr) * 300.0
            write_wav(tmp_wav, stream)
            st_hops, st_base = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)
            fold_streams.append((len(stream) / float(SR), st_hops, st_base))

        # 2. Extract pos_train (Clean + Noisy/EQ + Embedded in chat) using exact C99 ww_extract
        lead = int(0.6 * SR)
        trail = int(0.6 * SR)
        for idx_p, p in enumerate(pos_wavs):
            spk = speaker_from_pos_name(p.name)
            raw = trim_silence(read_wav(p))
            pad_c = np.concatenate([np.zeros(lead, np.float32), raw * 0.8, np.zeros(trail, np.float32)])
            write_wav(tmp_wav, pad_c)
            h_c1, b_c1 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
            can_c = pick_canon_window(h_c1, b_c1, lead, lead + len(raw))
            h_c4, b_c4 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)

            rev = apply_desk_reverb(raw, rng)
            if use_real_device:
                shaped = apply_folotoy_lpf(rev, rng) if (idx_p & 1) else apply_eq(rev, 0.35)
                pad_rev = np.concatenate([np.zeros(lead, np.float32), shaped * 0.8, np.zeros(trail, np.float32)])
                srms = float(np.sqrt(np.mean((shaped * 0.8) ** 2)) + 1.0)
                snr_db = float(rng.uniform(6.0, 14.0))
                rn = slice_real_noise(real_noise_bank, len(pad_rev), rng)
                rn = rn * ((srms / (10.0 ** (snr_db / 20.0))) / (float(np.std(rn)) + 1e-6))
                pad_n = (pad_rev + rn) * float(rng.uniform(0.30, 0.65))
            else:
                pad_rev = np.concatenate([np.zeros(lead, np.float32), rev * 0.8, np.zeros(trail, np.float32)])
                tilt = 0.45 if (idx_p & 1) else -0.45
                srms = float(np.sqrt(np.mean((rev * 0.8) ** 2)) + 1.0)
                snr_db = float(rng.uniform(8.5, 14.0))
                pad_n = (apply_eq(pad_rev, tilt) + make_pink_noise(len(pad_rev), rng) * (srms / (10.0 ** (snr_db / 20.0)))) * 0.45
            write_wav(tmp_wav, pad_n)
            h_n1, b_n1 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
            can_n = pick_canon_window(h_n1, b_n1, lead, lead + len(raw))
            h_n4, b_n4 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)

            spk_chats = chat_by_spk.get(spk, all_chat_list)
            chat_seg = spk_chats[idx_p % len(spk_chats)]
            pre = chat_seg[: min(len(chat_seg), SR)] * 0.7
            suf = chat_seg[-min(len(chat_seg), int(0.6 * SR)) :] * 0.7
            gap = np.zeros(int(0.1 * SR), dtype=np.float32)
            emb = np.concatenate([pre, gap, raw * 0.85, gap, suf])
            write_wav(tmp_wav, emb)
            emb_st = len(pre) + len(gap)
            emb_ed = emb_st + len(raw)
            h_e1, b_e1 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
            can_e = pick_canon_window(h_e1, b_e1, emb_st, emb_ed)
            h_e4, b_e4 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)

            r09 = resamp(raw, 0.90)
            pad_v09 = np.concatenate([np.zeros(lead, np.float32), r09 * 0.8, np.zeros(trail, np.float32)])
            write_wav(tmp_wav, pad_v09)
            h_v09, b_v09 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
            can_v09 = pick_canon_window(h_v09, b_v09, lead, lead + len(r09))

            r11 = resamp(raw, 1.10)
            pad_v11 = np.concatenate([np.zeros(lead, np.float32), r11 * 0.8, np.zeros(trail, np.float32)])
            write_wav(tmp_wav, pad_v11)
            h_v11, b_v11 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
            can_v11 = pick_canon_window(h_v11, b_v11, lead, lead + len(r11))

            pos_items.append((spk, can_c, can_n, can_e, can_v09, can_v11, (h_c4, b_c4), (h_n4, b_n4), (h_e4, b_e4)))

        # 3. Extract neg_train confusables (domain-matched LPF + real noise on odd items when real data present)
        for idx_n, p in enumerate(neg_wavs):
            spk = speaker_from_neg_name(p.name)
            raw = trim_silence(read_wav(p))
            pad_c = np.concatenate([np.zeros(lead, np.float32), raw * 0.8, np.zeros(trail, np.float32)])
            if use_real_device and (idx_n & 1):
                rn = slice_real_noise(real_noise_bank, len(pad_c), rng)
                pad_c = apply_folotoy_lpf(pad_c, rng) * 0.55 + rn * 0.7
            write_wav(tmp_wav, pad_c)
            h_n, b_n = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)
            neg_items.append((spk, h_n, b_n))

        # 4. Extract real device positives & negatives (if present)
        if use_real_device:
            for ui, (a_s, b_s) in enumerate(real_utts):
                s0 = max(0, int((a_s - 0.7) * SR))
                s1 = min(len(real_t1), int((b_s + 0.6) * SR))
                seg = real_t1[s0:s1]
                w_st = int(a_s * SR) - s0
                w_ed = int(b_s * SR) - s0
                write_wav(tmp_wav, seg)
                h1, b1 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
                can0 = pick_canon_window(h1, b1, w_st, w_ed)
                h2, b2 = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)

                views = [can0]
                for fac in (0.93, 1.07):
                    rs_seg = resamp(seg, fac)
                    write_wav(tmp_wav, rs_seg)
                    hr, br = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
                    views.append(pick_canon_window(hr, br, int(w_st / fac), int(w_ed / fac)))
                q_seg = seg * 0.7 + slice_real_noise(real_noise_bank, len(seg), rng) * 0.45
                write_wav(tmp_wav, q_seg)
                hq, bq = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=1)
                views.append(pick_canon_window(hq, bq, w_st, w_ed))
                real_pos_items.append((ui % 4, views, (h2, b2)))

            for ch in real_neg_chunks:
                write_wav(tmp_wav, ch)
                hn, bn = extract_wwf2(ext_bin, tmp_wav, tmp_wwf, hop_stride=EVAL_STRIDE)
                real_neg_streams.append((hn, bn))

    st_sec = sum(d for d, _, _ in fold_streams)
    print(
        f"Extracted C99 WWF2 features in {time.time() - t0:.1f}s: "
        f"pos={len(pos_items)}, neg={len(neg_items)}, real_pos={len(real_pos_items)}, "
        f"OOF_streams={[round(d, 1) for d, _, _ in fold_streams]} ({st_sec:.1f}s)",
        flush=True,
    )

    # Pre-compute float spliced arrays once for fast CV training
    pos_canon_f = []
    for spk, cc, cn, ce, cv09, cv11, _, _, _ in pos_items:
        views = []
        for item in (cc, cn, ce, cv09, cv11):
            views.append((splice_base_q6_to_float(item[0][None])[0], item[1]) if item else None)
        pos_canon_f.append((spk, views))

    real_pos_f = []
    for fi_r, views, _ in real_pos_items:
        real_pos_f.append(
            (fi_r, [(splice_base_q6_to_float(it[0][None])[0], it[1]) if it else None for it in views])
        )

    neg_sub_f = [(spk, splice_base_q6_to_float(bn[::4])) for spk, _, bn in neg_items if len(bn)]
    st_sub_f = [splice_base_q6_to_float(bs[::4]) for _, _, bs in fold_streams]
    rneg_sub_f = [splice_base_q6_to_float(bs) for _, bs in real_neg_streams]  # Keep all real neg windows

    print(f"\n--- 4-Fold Speaker-Disjoint CV (S={S}, d=[{d_min},{d_max}], exact int8/Q8 DP scoring) ---")
    best_cfg = None
    best_rank = (-1, -1, -1, -1)

    for l2 in (0.04, 0.08):
        t1 = time.time()
        oof_clean = []   # (hops, int32_scores)
        oof_noisy = []
        oof_inchat = []
        oof_conf = []
        oof_streams = []
        oof_real_pos = []
        oof_real_neg = []

        for fi, val_spks in enumerate(SPEAKER_FOLDS):
            P_list, P_b = [], []
            for spk, views in pos_canon_f:
                if spk not in val_spks:
                    for item in views:
                        if item is not None:
                            P_list.append(item[0])
                            P_b.append(item[1])
            if use_real_device:
                for fi_r, views in real_pos_f:
                    if fi_r != fi:
                        for _ in range(real_rep):
                            for item in views:
                                if item is not None:
                                    P_list.append(item[0])
                                    P_b.append(item[1])
            P_arr = np.stack(P_list, axis=0)
            N_parts = [arr for spk, arr in neg_sub_f if spk not in val_spks and len(arr)]
            for j in range(4):
                if j != fi:
                    N_parts.append(st_sub_f[j])
                    if use_real_device:
                        N_parts.append(rneg_sub_f[j])
            N_arr = np.concatenate(N_parts, axis=0)

            W, B = train_structured_dp(
                P_arr, P_b, N_arr,
                S=S, d_min=d_min, d_max=d_max,
                cap_pos=cap_pos_f, cap_neg=cap_neg_f,
                l2=l2, n_iters=38, margin=4.0, seed=7 + fi,
            )
            W_q, g_q16, b_q8 = quantize_states(W, B)

            for spk, _, _, _, _, _, (hc, bc), (hn, bn), (he, be) in pos_items:
                if spk in val_spks:
                    oof_clean.append((hc, dp_batch_int_exact(bc, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8)))
                    oof_noisy.append((hn, dp_batch_int_exact(bn, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8)))
                    oof_inchat.append((he, dp_batch_int_exact(be, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8)))
            for spk, hn, bn in neg_items:
                if spk in val_spks:
                    oof_conf.append((hn, dp_batch_int_exact(bn, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8)))
            _, sh, sb = fold_streams[fi]
            oof_streams.append((sh, dp_batch_int_exact(sb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8)))
            if use_real_device:
                for ui, (fi_r, _, (hr, br)) in enumerate(real_pos_items):
                    if fi_r == fi:
                        oof_real_pos.append(
                            (ui, hr, dp_batch_int_exact(br, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8))
                        )
                rnh, rnb = real_neg_streams[fi]
                oof_real_neg.append(
                    (fi, rnh, dp_batch_int_exact(rnb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8))
                )

        if use_real_device:
            oof_real_pos.sort(key=lambda x: x[0])

        for mc in (2, 3):
            oof_st_max_mc = max(max_consec_score(h, sc, mc) for h, sc in oof_streams)
            oof_rneg_max_mc = (
                max(max_consec_score(h, sc, mc) for _, h, sc in oof_real_neg) if use_real_device else DP_NEG_INF
            )
            margin_q8 = 512 if mc == 2 else 448  # +2.00 (mc=2) or +1.75 (mc=3) above worst unseen stream peak
            base_max = max(oof_st_max_mc, oof_rneg_max_mc) if use_real_device else oof_st_max_mc
            thr_q8 = base_max + margin_q8

            p_c = np.array([max_consec_score(h, sc, mc) for h, sc in oof_clean], dtype=np.int64)
            p_n = np.array([max_consec_score(h, sc, mc) for h, sc in oof_noisy], dtype=np.int64)
            p_e = np.array([max_consec_score(h, sc, mc) for h, sc in oof_inchat], dtype=np.int64)
            p_cf = np.array([max_consec_score(h, sc, mc) for h, sc in oof_conf], dtype=np.int64)

            st_fp = sum(count_stream_triggers(h, sc, thr_q8, mc) for h, sc in oof_streams)
            rn_fp = sum(count_stream_triggers(h, sc, thr_q8, mc) for _, h, sc in oof_real_neg) if use_real_device else 0
            r_c = 100.0 * float(np.mean(p_c >= thr_q8))
            r_n = 100.0 * float(np.mean(p_n >= thr_q8))
            r_e = 100.0 * float(np.mean(p_e >= thr_q8))
            r_cf = 100.0 * float(np.mean(p_cf < thr_q8))
            cf_fp = int(np.sum(p_cf >= thr_q8))
            sep_q8 = int(np.percentile(p_c, 5)) - base_max

            if use_real_device:
                rp_scores = [max_consec_score(h, sc, mc) for _, h, sc in oof_real_pos]
                rp_hits = sum(1 for v in rp_scores if v >= thr_q8)
                r_real = 100.0 * rp_hits / float(len(rp_scores))
                print(
                    f"l2={l2:<4} mc={mc} thr={thr_q8:6d} ({thr_q8/256:+.2f}) st_max={oof_st_max_mc/256:+.2f} "
                    f"rneg_max={oof_rneg_max_mc/256:+.2f} | Clean={r_c:5.1f}% Noisy={r_n:5.1f}% InChat={r_e:5.1f}% "
                    f"ConfRej={r_cf:5.1f}% ({cf_fp:2d} FP) st_FP={st_fp} rNegFP={rn_fp} "
                    f"| REAL OOF={rp_hits}/{len(rp_scores)} real_sc={[round(v/256, 1) for v in rp_scores]} "
                    f"sep={sep_q8/256:+.2f} ({time.time() - t1:.1f}s)",
                    flush=True,
                )
                rank = (int(st_fp == 0 and rn_fp == 0), int(round((r_c + r_n + r_e + r_cf + 2.0 * r_real) * 10.0)), sep_q8, mc)
            else:
                r_real = 0.0
                print(
                    f"l2={l2:<4} mc={mc} thr={thr_q8:6d} ({thr_q8/256:+.2f}) st_max={oof_st_max_mc/256:+.2f} "
                    f"| Clean={r_c:5.1f}% Noisy={r_n:5.1f}% InChat={r_e:5.1f}% ConfRej={r_cf:5.1f}% ({cf_fp:2d} FP) "
                    f"st_FP={st_fp} sep={sep_q8/256:+.2f} ({time.time() - t1:.1f}s)",
                    flush=True,
                )
                rank = (int(st_fp == 0), int(round((r_c + r_n + r_e + r_cf) * 10.0)), sep_q8, mc)
            if rank > best_rank:
                best_rank = rank
                best_cfg = (l2, mc, thr_q8, r_c, r_n, r_e, r_cf, r_real, sep_q8)

    assert best_cfg is not None
    l2, mc, cv_thr_q8, r_c, r_n, r_e, r_cf, r_real, sep_q8 = best_cfg
    print(
        f"\nWinner: l2={l2}, min_consec={mc}, cv_thr_q8={cv_thr_q8} ({cv_thr_q8/256:+.2f}) | "
        f"OOF Clean={r_c:.1f}% Noisy={r_n:.1f}% InChat={r_e:.1f}% ConfRej={r_cf:.1f}% "
        + (f"Real={r_real:.1f}% " if use_real_device else "")
        + f"sep={sep_q8/256:+.2f}",
        flush=True,
    )

    # Retrain winning config on ALL 8 train speakers + macOS say + real positives (2x) + ALL neg_train + ALL streams
    P_all, Pb_all = [], []
    for _, views in pos_canon_f:
        for item in views:
            if item is not None:
                P_all.append(item[0])
                Pb_all.append(item[1])
    if use_real_device:
        for _, views in real_pos_f:
            for _ in range(real_rep):
                for item in views:
                    if item is not None:
                        P_all.append(item[0])
                        Pb_all.append(item[1])
    P_all_arr = np.stack(P_all, axis=0)
    N_all_parts = [arr for _, arr in neg_sub_f if len(arr)] + st_sub_f + (rneg_sub_f if use_real_device else [])
    N_all_arr = np.concatenate(N_all_parts, axis=0)

    W_fin, B_fin = train_structured_dp(
        P_all_arr, Pb_all, N_all_arr,
        S=S, d_min=d_min, d_max=d_max,
        cap_pos=cap_pos_f, cap_neg=cap_neg_f,
        l2=l2, n_iters=38, margin=4.0, seed=99,
    )
    W_q, g_q16, b_q8 = quantize_states(W_fin, B_fin)

    # Guard final threshold against the retrained model's own stream peaks too
    tr_st_max = max(
        max_consec_score(sh, dp_batch_int_exact(sb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8), mc)
        for _, sh, sb in fold_streams
    )
    tr_rneg_max = (
        max(
            max_consec_score(rnh, dp_batch_int_exact(rnb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8), mc)
            for rnh, rnb in real_neg_streams
        )
        if use_real_device
        else DP_NEG_INF
    )
    final_thr_q8 = max(cv_thr_q8, tr_st_max + 256, (tr_rneg_max + 256) if use_real_device else DP_NEG_INF)
    tr_st_fp = sum(
        count_stream_triggers(
            sh,
            dp_batch_int_exact(sb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8),
            final_thr_q8,
            mc,
        )
        for _, sh, sb in fold_streams
    )
    tr_rneg_fp = (
        sum(
            count_stream_triggers(
                rnh,
                dp_batch_int_exact(rnb, W_q, g_q16, b_q8, d_min, d_max, cap_pos_q8, cap_neg_q8),
                final_thr_q8,
                mc,
            )
            for rnh, rnb in real_neg_streams
        )
        if use_real_device
        else 0
    )

    total_bytes = export_model_c(
        out_c, f"kw_{args.slug}", args.phrase, W_q, g_q16, b_q8,
        final_thr_q8, mc, d_min, d_max, cap_pos_q8, cap_neg_q8,
    )
    print(
        f"Exported S={S} d=[{d_min},{d_max}] mc={mc} thr_q8={final_thr_q8} ({final_thr_q8/256:+.2f}) "
        f"tr_st_max={tr_st_max/256:+.2f} tr_st_FP={tr_st_fp} "
        + (f"tr_rneg_max={tr_rneg_max/256:+.2f} tr_rneg_FP={tr_rneg_fp} " if use_real_device else "")
        + f"total_Flash~{total_bytes}B -> {out_c}"
    )


if __name__ == "__main__":
    main()
