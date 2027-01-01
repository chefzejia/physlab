#!/usr/bin/env python3
"""Record 8 kHz mono 16-bit PCM packets streamed by PHYSLAB_PCM_DUMP firmware."""

import argparse
import base64
import binascii
import math
import os
import pathlib
import select
import struct
import sys
import termios
import time
import tty
import wave

SAMPLE_RATE = 8000
PKT_SAMPLES = 160
PKT_BYTES = PKT_SAMPLES * 2  # 320 bytes per 20 ms frame


def detect_port(explicit: str) -> str:
    if explicit:
        return explicit
    ports = sorted(str(p) for p in pathlib.Path("/dev").glob("cu.usbmodem*"))
    if not ports:
        raise SystemExit("Error: no /dev/cu.usbmodem* port found. Pass --port explicitly.")
    return ports[0]


def percentile(vals: list[float], pct: float) -> float:
    if not vals:
        return 0.0
    s = sorted(vals)
    idx = (len(s) - 1) * (pct / 100.0)
    lo = int(math.floor(idx))
    hi = min(len(s) - 1, lo + 1)
    frac = idx - lo
    return s[lo] * (1.0 - frac) + s[hi] * frac


def frame_rms(samples: list[int], frame_len: int = PKT_SAMPLES) -> list[float]:
    out: list[float] = []
    for i in range(0, len(samples) - frame_len + 1, frame_len):
        chunk = samples[i : i + frame_len]
        sq = sum(x * x for x in chunk)
        out.append(math.sqrt(sq / float(frame_len)))
    return out


def write_wav(path: pathlib.Path, samples: list[int]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = struct.pack(f"<{len(samples)}h", *samples) if samples else b""
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SAMPLE_RATE)
        wf.writeframes(raw)


def segment_utterances(samples: list[int], out_dir: pathlib.Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    # First-difference high-pass attenuates ES8311's steep 1/f^2 low-frequency floor.
    hp = [samples[i] - samples[i - 1] for i in range(1, len(samples))] if len(samples) > 1 else []
    f_rms = frame_rms(hp, PKT_SAMPLES)
    if not f_rms:
        print("Segment: no complete 20 ms frames to segment.")
        return

    floor = percentile(f_rms, 15.0)
    thr = max(floor * 2.5, 140.0)
    active = [r > thr for r in f_rms]

    # Build raw active spans [start_frame, end_frame_excl)
    spans: list[list[int]] = []
    i = 0
    n = len(active)
    while i < n:
        if active[i]:
            j = i + 1
            while j < n and active[j]:
                j += 1
            spans.append([i, j])
            i = j
        else:
            i += 1

    # Merge gaps <= 18 frames (360 ms)
    merged: list[list[int]] = []
    for sp in spans:
        if merged and (sp[0] - merged[-1][1]) <= 18:
            merged[-1][1] = sp[1]
        else:
            merged.append(sp)

    # Filter duration 0.35 s .. 1.80 s and pad 160 ms (8 frames) on each side
    pad_smp = int(0.160 * SAMPLE_RATE)
    saved = 0
    print(f"\nSegments (floor_p15={floor:.1f}, thr={thr:.1f}):")
    print(f"{'idx':>3}  {'start-end':>13}  {'dur':>6}  {'peak':>6}  {'rms':>7}  {'est_snr':>8}")
    for st_f, ed_f in merged:
        dur_s = (ed_f - st_f) * PKT_SAMPLES / float(SAMPLE_RATE)
        if dur_s < 0.35 or dur_s > 1.80:
            continue
        s0 = max(0, st_f * PKT_SAMPLES - pad_smp)
        s1 = min(len(samples), ed_f * PKT_SAMPLES + pad_smp)
        clip = samples[s0:s1]
        peak = max((abs(x) for x in clip), default=0)
        act_slice = samples[st_f * PKT_SAMPLES : ed_f * PKT_SAMPLES]
        rms = math.sqrt(sum(x * x for x in act_slice) / float(len(act_slice))) if act_slice else 0.0
        snr_db = 20.0 * math.log10((rms + 1e-6) / (floor + 1.0))
        clip_path = out_dir / f"real_pos_{saved:02d}.wav"
        write_wav(clip_path, clip)
        print(
            f"{saved:3d}  {st_f * 0.02:6.2f}-{ed_f * 0.02:5.2f}s  "
            f"{dur_s:5.2f}s  {peak:6d}  {rms:7.1f}  {snr_db:6.1f}dB  -> {clip_path.name}"
        )
        saved += 1
    print(f"Saved {saved} segmented clip(s) to {out_dir}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, help="Output 8 kHz mono 16-bit WAV path")
    parser.add_argument("--secs", type=float, default=30.0, help="Capture duration in seconds")
    parser.add_argument("--port", default="", help="Serial device (auto-detects /dev/cu.usbmodem*)")
    parser.add_argument("--segment-dir", default="", help="Optional dir for segmented real_pos_XX.wav clips")
    args = parser.parse_args()

    port = detect_port(args.port)
    out_wav = pathlib.Path(args.out)

    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd)
        attrs = termios.tcgetattr(fd)
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)

        # Drain stale serial bytes for 0.20 s before timing capture.
        drain_end = time.monotonic() + 0.20
        while time.monotonic() < drain_end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if not r:
                continue
            try:
                if not os.read(fd, 4096):
                    break
            except BlockingIOError:
                break

        buf = b""
        samples: list[int] = []
        packets = 0
        drops = 0
        bad_lines = 0
        expected_seq: int | None = None

        t0 = time.monotonic()
        while True:
            rem = args.secs - (time.monotonic() - t0)
            if rem <= 0.0:
                break
            r, _, _ = select.select([fd], [], [], min(0.20, rem))
            if not r:
                continue
            try:
                chunk = os.read(fd, 8192)
            except BlockingIOError:
                continue
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", errors="replace").rstrip("\r")
                if not text:
                    continue
                if not text.startswith("PCM8:"):
                    print(f"[dev] {text}", flush=True)
                    continue
                parts = text.split(":")
                if len(parts) != 3:
                    bad_lines += 1
                    continue
                try:
                    seq = int(parts[1])
                    raw = base64.b64decode(parts[2], validate=True)
                except (ValueError, binascii.Error):
                    bad_lines += 1
                    continue
                if len(raw) != PKT_BYTES:
                    bad_lines += 1
                    continue

                if expected_seq is None:
                    expected_seq = seq
                elif seq > expected_seq:
                    gap = seq - expected_seq
                    drops += gap
                    if gap <= 500:
                        samples.extend([0] * (gap * PKT_SAMPLES))
                elif seq < expected_seq:
                    bad_lines += 1
                    continue

                expected_seq = seq + 1
                samples.extend(struct.unpack(f"<{PKT_SAMPLES}h", raw))
                packets += 1
        elapsed = time.monotonic() - t0
    finally:
        os.close(fd)

    write_wav(out_wav, samples)
    f_rms = frame_rms(samples, PKT_SAMPLES)
    overall_rms = math.sqrt(sum(x * x for x in samples) / float(len(samples))) if samples else 0.0
    peak = max((abs(x) for x in samples), default=0)
    floor_p10 = percentile(f_rms, 10.0)
    pkt_rate = packets / elapsed if elapsed > 0.0 else 0.0
    wav_dur = len(samples) / float(SAMPLE_RATE)

    print(
        f"Captured {out_wav} | wall={elapsed:.2f}s wav={wav_dur:.2f}s "
        f"packets={packets} ({pkt_rate:.1f} pkt/s) drops={drops} bad_lines={bad_lines}"
    )
    print(f"Levels: overall_rms={overall_rms:.1f} peak={peak} floor_p10={floor_p10:.1f}")

    if args.segment_dir:
        segment_utterances(samples, pathlib.Path(args.segment_dir))


if __name__ == "__main__":
    main()
