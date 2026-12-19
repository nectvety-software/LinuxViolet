#!/usr/bin/env python3
"""Generate the NovaLinux bootloader splash partition image for violet.

The Redmi Note 7 Pro bootloader loads /dev/mmcblk0p73 ("splash") and keeps it
on screen through kernel boot (Qualcomm continuous splash) until a DRM client
(nova-boot) replaces it.  On violet the partition layout is:

    0x0000..0x3fff   DDPH header (magic "DDPH" + version 1, rest zero)
    0x4000...        four consecutive 1080x2160 24-bit BMP frames
    0x1ab66d8..end   zero padding to 64 MiB

This script renders a pure-black splash with the centred "NovaLinux Os" logo
and the "Redmi Note 7 Pro - Violet" subtitle into all four frames, preserving
the exact frame offsets/sizes expected by the bootloader.

Requires Pillow (run with Windows Python on this host):
    python -I tools/bootui/make_splash.py [--out out/splash-novalinux.img]
"""
import argparse
import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
FONT_DEFAULT = ROOT / "tools" / "bootui" / "fonts" / "Ubuntu.ttf"

WIDTH = 1080
HEIGHT = 2160
FRAME_COUNT = 4
HEADER_OFFSET = 0x4000
PARTITION_SIZE = 64 * 1024 * 1024

TITLE = "NovaLinux Os"
SUBTITLE = "Redmi Note 7 Pro - Violet"

COL_BG = (0, 0, 0)
COL_TITLE = (245, 247, 250)
COL_SUBTITLE = (176, 184, 196)


def load_font(path: Path, size: int, variation=None):
    font = ImageFont.truetype(str(path), size)
    if variation:
        try:
            font.set_variation_by_name(variation)
        except Exception:
            pass
    return font


def fit_font(path: Path, text: str, start: int, max_width: int,
             variation=None):
    size = start
    while size > 12:
        font = load_font(path, size, variation)
        bbox = font.getbbox(text)
        if bbox[2] - bbox[0] <= max_width:
            return font, bbox
        size -= 2
    font = load_font(path, size, variation)
    return font, font.getbbox(text)


def draw_centered(draw: ImageDraw.ImageDraw, text: str, font, fill,
                  center_x: int, top: int):
    bbox = font.getbbox(text)
    tw = bbox[2] - bbox[0]
    th = bbox[3] - bbox[1]
    x = center_x - tw // 2 - bbox[0]
    y = top - bbox[1]
    draw.text((x, y), text, font=font, fill=fill)
    return tw, th


def render_frame(font_path: Path) -> Image.Image:
    img = Image.new("RGB", (WIDTH, HEIGHT), COL_BG)
    draw = ImageDraw.Draw(img)

    title_font, _ = fit_font(font_path, TITLE, 150, WIDTH - 160, b"Bold")
    sub_font = load_font(font_path, 46, b"Medium")
    sub_box = sub_font.getbbox(SUBTITLE)
    title_box = title_font.getbbox(TITLE)

    title_h = title_box[3] - title_box[1]
    sub_h = sub_box[3] - sub_box[1]
    gap = 64
    total_h = title_h + gap + sub_h
    top = (HEIGHT - total_h) // 2

    draw_centered(draw, TITLE, title_font, COL_TITLE, WIDTH // 2, top)
    draw_centered(draw, SUBTITLE, sub_font, COL_SUBTITLE, WIDTH // 2,
                  top + title_h + gap)
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "out" / "splash-novalinux.img"))
    ap.add_argument("--preview", default=str(ROOT / "out" / "bootui" / "splash-preview.png"))
    ap.add_argument("--font", default=str(FONT_DEFAULT))
    args = ap.parse_args()

    font_path = Path(args.font)
    frame_img = render_frame(font_path)

    buf = io.BytesIO()
    frame_img.save(buf, format="BMP")
    bmp = buf.getvalue()
    expected = 54 + WIDTH * HEIGHT * 3
    if len(bmp) != expected:
        raise SystemExit(f"unexpected BMP size {len(bmp)} != {expected}")
    if bmp[:2] != b"BM" or struct.unpack_from("<I", bmp, 2)[0] != expected:
        raise SystemExit("unexpected BMP header")

    img = bytearray(PARTITION_SIZE)
    img[0:8] = b"DDPH\x01\x00\x00\x00"
    off = HEADER_OFFSET
    for _ in range(FRAME_COUNT):
        img[off:off + len(bmp)] = bmp
        off += len(bmp)
    if off > PARTITION_SIZE:
        raise SystemExit("splash frames exceed partition size")

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(img)

    preview = Path(args.preview)
    preview.parent.mkdir(parents=True, exist_ok=True)
    frame_img.resize((270, 540)).save(preview)
    frame_img.save(preview.with_name(preview.stem + "-full.png"))

    print(f"OK {out} {len(img)} bytes; frame={WIDTH}x{HEIGHT} x{FRAME_COUNT} "
          f"bmp={len(bmp)} end=0x{off:x}; preview={preview}")


if __name__ == "__main__":
    main()
