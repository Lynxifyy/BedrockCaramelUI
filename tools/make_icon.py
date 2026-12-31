#!/usr/bin/env python3
"""Draw icon.png — the icon the launchers show for this mod.

Mod launchers want a square PNG; this writes one with no image library and no
hand-edited binary: a dark rounded card holding the same RGB band the mod paints
on the main menu, so the icon and the mod look like the same thing.

    python3 tools/make_icon.py [--out icon.png] [--size 512]
"""

from __future__ import annotations

import argparse
import struct
import zlib

# The band, left to right: the six hues the skin uses plus the wrap back to red.
BAND_COLORS = [
    (255, 60, 90),
    (255, 150, 40),
    (250, 230, 60),
    (70, 220, 120),
    (60, 180, 255),
    (140, 90, 255),
    (255, 60, 90),
]

BACKGROUND = (16, 16, 24)
BORDER = (240, 240, 250)


def inside_rounded_rect(px: float, py: float, x0: float, y0: float, x1: float, y1: float,
                        radius: float) -> bool:
    """True when (px, py) is inside the rounded rectangle x0..x1 × y0..y1."""
    near_x = min(max(px, x0 + radius), x1 - radius)
    near_y = min(max(py, y0 + radius), y1 - radius)
    dx = px - near_x
    dy = py - near_y
    return dx * dx + dy * dy <= radius * radius


def band_color(t: float) -> tuple[int, int, int]:
    """The band's colour at fraction `t` along its length, interpolated between stops."""
    t = min(max(t, 0.0), 1.0) * (len(BAND_COLORS) - 1)
    index = min(int(t), len(BAND_COLORS) - 2)
    blend = t - index
    left, right = BAND_COLORS[index], BAND_COLORS[index + 1]
    return tuple(round(a + (b - a) * blend) for a, b in zip(left, right))


def render(size: int) -> bytes:
    """The RGBA pixel rows, top to bottom, with 2×2 supersampled edges."""
    card_radius = size * 0.22
    stroke = max(1.5, size * 0.008)
    band_inset = size * 0.15
    band_radius = size * 0.05
    band_top = size * 0.36
    band_bottom = size * 0.64

    rows = bytearray()
    samples = ((-0.25, -0.25), (0.25, -0.25), (-0.25, 0.25), (0.25, 0.25))
    for y in range(size):
        rows.append(0)  # PNG filter: none
        for x in range(size):
            red = green = blue = alpha = 0
            for dx, dy in samples:
                px, py = x + 0.5 + dx, y + 0.5 + dy
                if not inside_rounded_rect(px, py, 0, 0, size, size, card_radius):
                    continue
                on_stroke = not inside_rounded_rect(
                    px, py, stroke, stroke, size - stroke, size - stroke,
                    card_radius - stroke)
                if on_stroke:
                    color = BORDER
                elif (band_top <= py <= band_bottom
                      and inside_rounded_rect(px, py, band_inset, band_top,
                                              size - band_inset, band_bottom, band_radius)):
                    color = band_color((px - band_inset) / (size - 2 * band_inset))
                else:
                    # A gentle vertical shade so the card is not one flat colour.
                    shade = 1.0 - 0.45 * (py / size)
                    color = tuple(round(channel * shade) for channel in BACKGROUND)
                red += color[0]
                green += color[1]
                blue += color[2]
                alpha += 255
            rows += bytes((red // 4, green // 4, blue // 4, alpha // 4))
    return bytes(rows)


def write_png(path: str, size: int) -> None:
    def chunk(kind: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + kind
            + payload
            + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)
        )

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(render(size), 9))
        + chunk(b"IEND", b"")
    )
    with open(path, "wb") as handle:
        handle.write(png)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default="icon.png")
    parser.add_argument("--size", type=int, default=512)
    args = parser.parse_args()
    write_png(args.out, args.size)
    print(f"wrote {args.out} ({args.size}×{args.size})")


if __name__ == "__main__":
    main()
