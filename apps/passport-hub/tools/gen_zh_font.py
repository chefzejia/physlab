#!/usr/bin/env python3
"""Generate compact 16x16 1-bit MSB-first Chinese bitmap font tables from ChillBitmap_16px (SIL OFL 1.1)."""

import argparse
import hashlib
import os
import pathlib
import re
import sys
import tempfile
import urllib.request
import zipfile
from PIL import Image, ImageDraw, ImageFont

CHILL_VERSION = "v2.502"
CHILL_ZIP_URL = (
    "https://github.com/Warren2060/ChillBitmap/releases/download/"
    f"{CHILL_VERSION}/ChillBitmap_New.zip"
)
CHILL_ZIP_MEMBER = "ChillBitmap_New/ChillBitmap_16px.ttf"
CHILL_SHA256 = "9c699de0d24e482700fa0a08ce3abe58ef2ceaf6173323c77b767c72cd538512"
CACHE_PATH = pathlib.Path.home() / ".cache" / "physlab" / "ChillBitmap_16px.ttf"

# Minimal zero-jargon UI strings only.
STRINGS = [
    # Hub Home & Exit
    "首页", "大富翁", "步数滚筒", "硬件检测",
    "按键", "电池", "喇叭",
    "上下切换", "确定进入", "返回首页",
    # Monopoly cartridge
    "均匀", "单骰",
    "按确定摇步数", "摇号中", "原地不动", "前进", "最大", "步",
    "记录", "音量", "静音",
    # Hardware Diag cartridge
    "松开", "上键", "下键", "确定",
    "未检测", "按确定试音",
    "屏幕", "红", "绿", "蓝", "白",
    "长按确定返回", "上下切模式", "上下调音量",
    # Acoustic trigger & Mic diag
    "长按上切模式", "下切声控", "声控", "关", "单拍", "双拍", "语音",
    "麦克风", "待机", "触发", "闭锁",
    # Order draw cartridge
    "抽顺位", "选择人数", "上下调人数", "按确定开始抽签",
    "第", "位", "翻牌", "长按上改人数", "号",
    "确定重抽", "上下改人", "人", "抽签",
]

SIZE = 16

# ChillBitmap_16px native 'M', 'm', 'w' are 9 px wide; symmetrically fit to 7 px for 8x12 monospace cells.
SYM_WIDE_ASCII = {
    "m": [
        "........",
        "........",
        "........",
        ".##.##..",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "........",
    ],
    "M": [
        "........",
        "##...##.",
        "#.#.#.#.",
        "#.#.#.#.",
        "#..#..#.",
        "#..#..#.",
        "#.....#.",
        "#.....#.",
        "#.....#.",
        "#.....#.",
        "#.....#.",
        "........",
    ],
    "w": [
        "........",
        "........",
        "........",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        "#..#..#.",
        ".#.#.#..",
        ".#.#.#..",
        "..#.#...",
        "........",
    ],
}


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_sha256(path: pathlib.Path, expected: str, label: str) -> None:
    actual = sha256_file(path)
    if actual != expected:
        raise RuntimeError(
            f"SHA-256 mismatch for {label} ({path}): expected {expected}, got {actual}"
        )


def resolve_font_path(cli_font: str | None) -> pathlib.Path:
    override = cli_font or os.environ.get("PHYSLAB_FONT_TTF")
    if override:
        p = pathlib.Path(override).expanduser()
        if not p.is_file():
            raise FileNotFoundError(f"Custom font file not found: {p}")
        return p

    if CACHE_PATH.is_file():
        verify_sha256(CACHE_PATH, CHILL_SHA256, "cached ChillBitmap_16px.ttf")
        return CACHE_PATH

    CACHE_PATH.parent.mkdir(parents=True, exist_ok=True)
    print(f"Downloading {CHILL_ZIP_URL} ...")
    with tempfile.TemporaryDirectory(prefix="physlab_font_") as tmp_dir:
        tmp = pathlib.Path(tmp_dir)
        zip_path = tmp / "ChillBitmap_New.zip"
        urllib.request.urlretrieve(CHILL_ZIP_URL, zip_path)
        extracted = tmp / "ChillBitmap_16px.ttf"
        with zipfile.ZipFile(zip_path) as zf:
            with zf.open(CHILL_ZIP_MEMBER) as src, extracted.open("wb") as dst:
                while True:
                    buf = src.read(65536)
                    if not buf:
                        break
                    dst.write(buf)
        verify_sha256(extracted, CHILL_SHA256, "downloaded ChillBitmap_16px.ttf")
        os.replace(extracted, CACHE_PATH)
    return CACHE_PATH


def render_zh_1bit(font: ImageFont.FreeTypeFont, ch: str) -> bytes:
    img = Image.new("1", (SIZE, SIZE), 0)
    ImageDraw.Draw(img).text((0, 0), ch, fill=1, font=font)
    out = bytearray(SIZE * 2)
    for y in range(SIZE):
        row_bits = 0
        for x in range(SIZE):
            if img.getpixel((x, y)):
                row_bits |= 0x8000 >> x
        out[y * 2] = (row_bits >> 8) & 0xFF
        out[y * 2 + 1] = row_bits & 0xFF
    return bytes(out)


def popcount_bytes(data: bytes) -> int:
    return sum(b.bit_count() for b in data)


def update_ascii_table(font: ImageFont.FreeTypeFont, core_path: pathlib.Path) -> None:
    lines = ["static const uint8_t s_ascii_8x12[95][12] = {"]
    for code in range(0x20, 0x7F):
        ch = chr(code)
        rows = [0] * 12
        if ch in SYM_WIDE_ASCII:
            grid = SYM_WIDE_ASCII[ch]
            for y in range(12):
                bits = 0
                for x in range(8):
                    if grid[y][x] == "#":
                        bits |= 0x80 >> x
                rows[y] = bits
        elif ch != " ":
            raw = Image.new("1", (16, 20), 0)
            ImageDraw.Draw(raw).text((0, 0), ch, fill=1, font=font)
            pts_x = [x for y in range(20) for x in range(16) if raw.getpixel((x, y))]
            if pts_x:
                min_x, max_x = min(pts_x), max(pts_x)
                gw = max_x - min_x + 1
                if gw > 8:
                    raise RuntimeError(f"ASCII {ch!r} width {gw} > 8 px")
                dst_x0 = (8 - gw) // 2
                # Map native y=3..14 -> rows 0..11 (digits span y=3..13 -> rows 0..10).
                for dy in range(12):
                    sy = 3 + dy
                    bits = 0
                    for x in range(min_x, max_x + 1):
                        if raw.getpixel((x, sy)):
                            bits |= 0x80 >> (dst_x0 + (x - min_x))
                    rows[dy] = bits
        hex_row = ", ".join(f"0x{b:02X}" for b in rows)
        if ch == "*":
            comment = "star"
        elif ch == "'":
            comment = "'"
        elif ch == "\\":
            comment = "\\\\"
        else:
            comment = ch
        lines.append(f"    {{ {hex_row} }}, /* 0x{code:02X} '{comment}' */")
    lines.append("};")
    new_block = "\n".join(lines)

    src = core_path.read_text(encoding="utf-8")
    pattern = r"static const uint8_t s_ascii_8x12\[95\]\[12\] = \{.*?\n\};"
    updated, count = re.subn(pattern, lambda _: new_block, src, count=1, flags=re.S)
    if count != 1:
        raise RuntimeError(f"Could not locate s_ascii_8x12 table in {core_path}")
    core_path.write_text(updated, encoding="utf-8")
    print(f"Updated s_ascii_8x12[95][12] in {core_path}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font", help="Path to custom 16px pixel TTF (overrides cache/env)")
    parser.add_argument(
        "--update-ascii",
        action="store_true",
        help="Also regenerate s_ascii_8x12[95][12] in libs/retro_ui/zh_font_core.c",
    )
    args = parser.parse_args()

    font_path = resolve_font_path(args.font)
    font = ImageFont.truetype(str(font_path), size=SIZE)
    print(f"Using font: {font_path}")

    out_dir = pathlib.Path(__file__).resolve().parent.parent / "main"
    chars = sorted({ch for s in STRINGS for ch in s if ord(ch) > 127})
    print(f"Generating {len(chars)} glyphs: {''.join(chars)}")

    lines = [
        f"// Auto-generated by tools/gen_zh_font.py from ChillBitmap_16px.ttf (SIL OFL 1.1, Warren2060/ChillBitmap {CHILL_VERSION}).",
        "// 16x16 1-bit MSB-first glyph data (32 bytes/glyph); lookup helpers and 8x12 ASCII live in libs/retro_ui/zh_font_core.c.",
        '#include "zh_font.h"',
        "",
        "const zh_glyph_t g_zh_glyphs[] = {",
    ]

    seen: dict[bytes, str] = {}
    for ch in chars:
        packed = render_zh_1bit(font, ch)
        ink = popcount_bytes(packed)
        if ink < 12:
            raise RuntimeError(f"Glyph U+{ord(ch):04X} ({ch}) looks blank (ink={ink})")
        if packed in seen:
            raise RuntimeError(
                f"Duplicate bitmap for U+{ord(ch):04X} ({ch}) and ({seen[packed]}) — missing glyph tofu?"
            )
        seen[packed] = ch
        lines.append(f"    {{ 0x{ord(ch):04X}u, /* {ch} */ {{")
        for row in range(0, len(packed), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in packed[row : row + 16])
            lines.append(f"        {chunk},")
        lines.append("    }},")

    lines.append("};")
    lines.append(f"const uint32_t g_zh_glyph_count = {len(chars)}u;")
    lines.append("")

    (out_dir / "zh_font.c").write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {out_dir / 'zh_font.c'} (header/core owned by libs/retro_ui/)")

    if args.update_ascii:
        core_path = out_dir.parent.parent.parent / "libs" / "retro_ui" / "zh_font_core.c"
        update_ascii_table(font, core_path)


if __name__ == "__main__":
    main()
