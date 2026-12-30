"""Generate the ByteHound multi-resolution icon.

Run from the ByteHound directory:
    python assets/make_icon.py

Outputs assets/bytehound.ico (16, 20, 24, 32, 40, 48, 64, 128, 256)
and assets/bytehound-256.png. Everything is drawn from scratch with Pillow
at 8x supersampling so the small sizes stay crisp in the tray.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parent
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def render(size: int) -> Image.Image:
    """Render one icon frame at a supersampled resolution."""
    ss = 8 if size <= 64 else 4
    n = size * ss
    tile = int(round(n * 0.94))
    margin = (n - tile) // 2
    radius = int(round(tile * 0.235))

    # Rounded-square alpha mask.
    mask = Image.new("L", (n, n), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        (margin, margin, margin + tile - 1, margin + tile - 1),
        radius=radius,
        fill=255,
    )

    # Diagonal blue -> indigo gradient with a soft top-left sheen.
    yy, xx = np.mgrid[0:n, 0:n].astype(np.float32)
    u = np.clip((xx / max(1, n - 1)) * 0.52 + (yy / max(1, n - 1)) * 0.48, 0.0, 1.0)
    u = u * u * (3.0 - 2.0 * u)
    top = np.array([62, 148, 255], dtype=np.float32)   # #3E94FF
    bot = np.array([76, 69, 225], dtype=np.float32)    # #4C45E1
    rgb = top[None, None, :] * (1.0 - u[..., None]) + bot[None, None, :] * u[..., None]
    # Gentle top-left glow.
    cx, cy = n * 0.24, n * 0.18
    glow = np.exp(-(((xx - cx) ** 2 + (yy - cy) ** 2) / (2.0 * (n * 0.42) ** 2)))
    rgb = rgb + glow[..., None] * np.array([34.0, 42.0, 38.0], dtype=np.float32)
    # Subtle bottom-right depth.
    depth = np.clip((xx + yy) / (2.0 * n) - 0.55, 0.0, 1.0)
    rgb = rgb - depth[..., None] * np.array([12.0, 10.0, 4.0], dtype=np.float32)
    rgb = np.clip(rgb, 0.0, 255.0).astype(np.uint8)
    icon = Image.fromarray(rgb, "RGB").convert("RGBA")
    icon.putalpha(mask)
    draw = ImageDraw.Draw(icon)

    # Three ascending rounded bars, echoing the chart in the dashboard.
    # Slightly heavier geometry at tiny sizes keeps the tray glyph readable.
    tiny = size <= 24
    bar_w = tile * (0.195 if tiny else 0.170)
    gap = tile * (0.074 if tiny else 0.082)
    heights = [tile * (0.305 if tiny else 0.280),
               tile * (0.490 if tiny else 0.465),
               tile * (0.690 if tiny else 0.665)]
    bottom = margin + tile * (0.795 if tiny else 0.785)
    total_w = 3 * bar_w + 2 * gap
    left = margin + (tile - total_w) / 2.0

    # Soft tinted shadow under the bars for depth.
    shadow = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shadow)
    for i, h in enumerate(heights):
        x0 = left + i * (bar_w + gap)
        sd.rounded_rectangle(
            (x0, bottom - h + n * 0.012, x0 + bar_w, bottom + n * 0.012),
            radius=bar_w / 2.0,
            fill=(16, 26, 90, 72),
        )
    icon = Image.alpha_composite(icon, shadow)
    draw = ImageDraw.Draw(icon)

    for i, h in enumerate(heights):
        x0 = left + i * (bar_w + gap)
        # Slightly airier alpha on the short bars, full white on the tallest.
        alpha = [235, 245, 255][i]
        inset = bar_w * 0.035
        draw.rounded_rectangle(
            (x0 + inset, bottom - h, x0 + bar_w - inset, bottom),
            radius=(bar_w - 2 * inset) / 2.0,
            fill=(255, 255, 255, alpha),
        )

    return icon.resize((size, size), Image.Resampling.LANCZOS)


def main() -> None:
    frames = {size: render(size) for size in SIZES}
    frames[256].save(ROOT / "bytehound-256.png")
    frames[256].save(
        ROOT / "bytehound.ico",
        format="ICO",
        sizes=[(size, size) for size in SIZES],
    )
    print("wrote", ROOT / "bytehound-256.png")
    print("wrote", ROOT / "bytehound.ico", "sizes:", SIZES)


if __name__ == "__main__":
    main()
