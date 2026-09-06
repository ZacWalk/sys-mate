"""Vector source for SysMate's processor and activity trace."""

import sys
from pathlib import Path

sys.dont_write_bytecode = True
from iconlib import Canvas, generate

ROOT = Path(__file__).resolve().parents[1]


def draw(canvas: Canvas) -> None:
    """Preserve the processor silhouette, with a legible blue core and green activity."""
    dark, blue, pale = (24, 41, 63), (71, 166, 236), (231, 242, 252)
    canvas.circle(50, 50, 48, dark)
    for n in (30, 40, 50, 60, 70):
        canvas.line(((n, 14), (n, 24)), 4, pale)
        canvas.line(((n, 76), (n, 86)), 4, pale)
        canvas.line(((14, n), (24, n)), 4, pale)
        canvas.line(((76, n), (86, n)), 4, pale)
    canvas.rect(22, 22, 56, 56, blue)
    canvas.rect(29, 29, 42, 42, dark)
    canvas.line(((34, 53), (41, 53), (46, 41), (53, 62), (59, 49), (66, 49)),
                3.5, (110, 229, 164))


if __name__ == "__main__":
    raise SystemExit(generate(draw, ROOT / "src/res/sys-mate.ico", {
        ROOT / "src/res/sys-mate.png": 256,
        ROOT / "src/res/app-icon.bmp": 128,
        ROOT / "src/res/app-icon.icns": 512,
    }))
