<div align="center">

# physlab

An open-source hardware & physical computing lab organized by **physical carrier × real-life scenario**, delivering verified board profiles, standalone interactive gadgets, and zero-SDK pure-C primitives.

[![Release](https://img.shields.io/github/v/release/chefzejia/physlab?style=flat-square&color=E67E22)](https://github.com/chefzejia/physlab/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue?style=flat-square)](LICENSE)
[![Hardware](https://img.shields.io/badge/hardware-ESP32--C3-2E7D32?style=flat-square)](boards/folotoy-ai-passport-v1/README.md)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.3-1565C0?style=flat-square)](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/)

**English** | [简体中文](README.zh-CN.md)

<br />

<table>
  <tr>
    <td align="center" width="245">
      <a href="docs/media/passport-hub-demo.mp4">
        <img src="docs/media/passport-hub-demo.webp" alt="physlab Hub Demo" width="245" />
      </a>
      <br />
      <sub>Knock-to-roll demo (<a href="docs/media/passport-hub-demo.mp4">1080p MP4 with audio</a>)</sub>
    </td>
    <td align="center" width="497">
      <img src="docs/media/passport-hub-showcase.png" alt="physlab Hub Pixel Showcase" width="497" />
      <br />
      <sub>1:1 firmware render (<code>ChillBitmap_16px</code> 1-bit pixel font)</sub>
    </td>
  </tr>
</table>

[▶ Watch 1080p MP4 with audio](docs/media/passport-hub-demo.mp4)

</div>

## Overview

`physlab` bridges software tooling and real physical devices without turning into a monolithic home-automation hub:

- **Carrier-first documentation**: Board pinouts, bus quirks, power profiles, and recovery flows are documented per physical device — not grouped by MCU family.
- **Standalone scenario apps**: Each project in `apps/` solves a concrete everyday interaction and picks its own toolchain (ESP-IDF, ESPHome, PlatformIO, MicroPython, Go, etc.).
- **Zero-SDK pure-C primitives**: Shared DSP, acoustic triggering, retro pixel UI, and input/power helpers live in `libs/` with no ESP-IDF dependency, so they compile and run natively on the host under ASan/UBSan.
- **Real-signal evaluation discipline**: Synthetic tests guard deterministic math and state-machine boundaries, while sensor tuning is calibrated against real captured signals rather than synthetic waveforms.

## Projects

| Project | Target Board | Toolchain | Summary |
| --- | --- | --- | --- |
| [`apps/passport-hub`](apps/passport-hub/README.md) *(Chinese)* | FoloToy AI Passport v1 | ESP-IDF `v5.5.3` | Famicom/GBA cream-card single-firmware Hub with **Monopoly Spinner** (knock & offline "开始摇号" voice wake-word), **Order Draw** (2–12 players), and **Hardware Diagnostics** |

### Prebuilt Quick Start (No Toolchain Required)

Download `passport-hub-v0.2.0-esp32c3-merged.bin` and `SHA256SUMS.txt` from [GitHub Releases](https://github.com/chefzejia/physlab/releases), connect your device with a data-capable USB-C cable, and flash from `0x0`:

```bash
# Verify checksum
shasum -a 256 -c SHA256SUMS.txt

# Flash single merged image (macOS: /dev/cu.usbmodem*, Linux: /dev/ttyACM*)
esptool.py --chip esp32c3 -p <PORT> -b 460800 \
  --before default_reset --after hard_reset \
  write_flash 0x0 passport-hub-v0.2.0-esp32c3-merged.bin
```

## Supported Hardware

| Board | MCU & Memory | Key Peripherals | Profile |
| --- | --- | --- | --- |
| FoloToy AI Passport v1 | `ESP32-C3` · 8 MB Flash · no PSRAM | 240×320 `ST7789P3` LCD, `ES8311` full-duplex audio, `CW2017` fuel gauge, 3-key ADC ladder | [`boards/folotoy-ai-passport-v1/README.md`](boards/folotoy-ai-passport-v1/README.md) *(Chinese)* |

## Repository Structure

```text
physlab/
├── boards/
│   └── folotoy-ai-passport-v1/   # Pinout truth, bus gotchas, flash & recovery guide
├── apps/
│   └── passport-hub/             # Standalone Hub firmware, cartridges & font generator
├── libs/
│   ├── fixed_synth/              # Fixed-point polyphonic chiptune SFX synthesizer
│   ├── acoustic_trigger/         # Single/double knock detector (no FPU required)
│   ├── wake_word/                # Pure-C99 zero-NN Semi-Markov DP wake-word engine
│   ├── retro_ui/                 # Row-streaming retro card UI + 1-bit font core
│   └── phys_core/                # Button debounce, power state machine & battery log
├── evals/
│   ├── acoustic/                 # Offline synthetic boundary Eval gate (154 cases)
│   └── wakeword/                 # Wake-word training, blind Eval & Record-Replay tools
├── docs/
│   └── media/                    # Showcase PNG, animated WebP & 1080p demo MP4
└── lab                           # Zero-cloud local workbench CLI
```

## Local Development

**Prerequisites**
- Host checks & preview: `clang` (with ASan/UBSan), `python3`, and [`uv`](https://docs.astral.sh/uv/) (for Pillow image/font tools).
- Firmware build & flash: [ESP-IDF `v5.5.3`](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/) (default path `$HOME/esp/esp-idf` or override via `IDF_PATH`).

```bash
./lab check         # Markdown links + glyph coverage + ASan/UBSan host tests + acoustic Eval
./lab preview       # Render 3×2 pixel-accurate offline UI showcase
./lab font          # Regenerate 1-bit Chinese glyph table (auto-caches ChillBitmap_16px)
./lab build         # Compile ESP32-C3 firmware and print size report
./lab flash         # Flash connected device (auto-detects /dev/cu.usbmodem*)
./lab capture       # Capture raw 115200 serial logs without resetting the chip
./lab install-hook  # Optional: run ./lab check automatically on git pre-push
```

## Safety & Engineering Principles

- **Mains Voltage Redline (220V AC)**: Never wire bare or unisolated relays directly to mains power. Use only certified off-the-shelf smart hardware, isolated dry contacts, or low-voltage communication interfaces.
- **Credential & Dump Hygiene**: Never commit Wi-Fi passwords, API keys, device QR secrets, unredacted logs, or raw Flash backups (excluded via `.gitignore`).
- **Sim-to-Real Discipline**: Record real sensor signals before tuning physical interaction algorithms; never bend real-device-verified parameters to chase synthetic waveforms.

## Contributing & License

- **Pull Requests**: Run `./lab check` locally before proposing changes, keep commits linear and atomic, and report `Build` / `Host tests` / `Black-box Eval` / `Device tests` separately for firmware modifications.
- **License**: Licensed under the [Apache-2.0](LICENSE) License.
- **Third-Party Attributions**:
  - Board pin definitions and `ST7789P3` initialization sequences reference [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport) (MIT).
  - Embedded pixel font glyphs are generated from `ChillBitmap_16px` ([Warren2060/ChillBitmap](https://github.com/Warren2060/ChillBitmap), SIL OFL 1.1).
