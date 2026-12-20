#!/usr/bin/env python3
"""Draws res/app.ico (active) and res/paused.ico (paused) with Pillow.

Each size is drawn separately (supersampled, then reduced) so the small tray
sizes stay crisp. Run from the repository root:  python3 tools/make_icons.py
"""
from pathlib import Path

from PIL import Image, ImageDraw

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SUPER = 8  # supersampling factor


def draw(size: int, paused: bool) -> Image.Image:
    s = size * SUPER
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    top, bottom = ((107, 114, 128), (75, 85, 99)) if paused else ((59, 130, 246), (29, 78, 216))
    # vertical gradient inside a rounded square
    grad = Image.new("RGBA", (s, s))
    gd = ImageDraw.Draw(grad)
    for y in range(s):
        t = y / max(1, s - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
        gd.line([(0, y), (s, y)], fill=c)
    mask = Image.new("L", (s, s), 0)
    margin = 0 if size <= 20 else s * 0.04
    ImageDraw.Draw(mask).rounded_rectangle(
        [margin, margin, s - 1 - margin, s - 1 - margin], radius=s * 0.22, fill=255
    )
    img.paste(grad, (0, 0), mask)

    fg = (229, 231, 235, 255) if paused else (255, 255, 255, 255)
    width = max(2 * SUPER, int(s * (0.13 if size <= 24 else 0.10)))
    cy = s * (0.61 if size >= 32 else 0.5)
    h = s * (0.18 if size >= 32 else 0.24)
    # left chevron  <
    lx = s * 0.40
    d.line([(lx, cy - h), (lx - h, cy), (lx, cy + h)], fill=fg, width=width, joint="curve")
    # right chevron >
    rx = s * 0.60
    d.line([(rx, cy - h), (rx + h, cy), (rx, cy + h)], fill=fg, width=width, joint="curve")
    for x, y in [(lx, cy - h), (lx, cy + h), (lx - h, cy), (rx, cy - h), (rx, cy + h), (rx + h, cy)]:
        r = width / 2
        d.ellipse([x - r, y - r, x + r, y + r], fill=fg)

    if size >= 32:
        # small crescent moon (sleep / hibernate) at the top
        moon = (253, 224, 71, 255) if not paused else (209, 213, 219, 255)
        mr = s * 0.105
        mx, my = s * 0.5, s * 0.215
        d.ellipse([mx - mr, my - mr, mx + mr, my + mr], fill=moon)
        # cut out with the background colour at that height
        t = (my - mr * 0.35) / s
        bg = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
        cut = mr * 0.85
        d.ellipse([mx - cut + mr * 0.45, my - cut - mr * 0.35, mx + cut + mr * 0.45, my + cut - mr * 0.35], fill=bg)

    return img.resize((size, size), Image.LANCZOS)


def save(path: Path, paused: bool) -> None:
    images = [draw(sz, paused) for sz in SIZES]
    largest = images[-1]
    largest.save(path, format="ICO", sizes=[(sz, sz) for sz in SIZES], append_images=images[:-1])
    print(f"wrote {path}")


if __name__ == "__main__":
    root = Path(__file__).resolve().parent.parent
    save(root / "res" / "app.ico", paused=False)
    save(root / "res" / "paused.ico", paused=True)
