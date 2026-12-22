"""Cut the tab illustrations and desktop icons from SysMate's contact sheet."""

import argparse
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

sys.dont_write_bytecode = True
from iconlib import ICNS_SIZES, ICON_SIZES, bmp, icns, ico, png

ROOT = Path(__file__).resolve().parents[1]
RES = ROOT / "src/res"
TABS = ("sys-mate", "processes", "network", "windows", "lighting", "about")


def cutout(sheet, index):
    # Stay inside the dividers, above the captions. Remove the matte before resizing
    # so that fine wires and pins don't acquire a dark fringe on light themes.
    x = (66, 846, 1680)[index % 3]
    y = (208, 920)[index // 3]
    rgb = np.asarray(sheet.crop((x, y, x + 746, y + 580)), dtype=float)
    matte = np.array([26, 26, 30])
    contrast = (rgb - matte).max(axis=2)
    alpha = np.clip((contrast - 7) / 20, 0, 1)
    mask = Image.fromarray((alpha * 255).astype("uint8"))
    mask = mask.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.MinFilter(5))
    if TABS[index] == "lighting":
        # Above the console's slanted back edge, the coloured beams fade into the sheet.
        yy, xx = np.indices(alpha.shape)
        beams = (xx > 417) & (yy < 112 + (xx - 334) * 0.52)
        alpha = np.where(beams, np.clip((contrast - 5) / 155, 0, 1), np.asarray(mask) / 255)
        mask = Image.fromarray((alpha * 255).astype("uint8"))
    alpha = np.asarray(mask.filter(ImageFilter.GaussianBlur(0.65)))[:, :, None]
    rgb = np.clip(matte + (rgb - matte) / np.maximum(0.08, alpha / 255), 0, 255)
    image = Image.fromarray(np.dstack((rgb, alpha)).astype("uint8"))
    return image.crop(image.getbbox())


def draw(art, size):
    extent = size - 2 * round(size * 0.025)
    scale = extent / max(art.size)
    image = art.resize(tuple(round(n * scale) for n in art.size), Image.Resampling.LANCZOS)
    if size <= 128:
        image = image.filter(ImageFilter.UnsharpMask(radius=0.7, percent=75, threshold=3))
    square = Image.new("RGBA", (size, size))
    square.paste(image, ((size - image.width) // 2, (size - image.height) // 2))
    return square.tobytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="compare without writing")
    parser.add_argument("--output", type=Path, help="write one icon instead of all resources")
    parser.add_argument("--size", type=int, default=256)
    parser.add_argument("--sizes", type=int, nargs="+", default=ICON_SIZES)
    parser.add_argument("--variant", choices=("app", *TABS[1:]), default="app")
    args = parser.parse_args()
    if not 1 <= args.size <= 2048 or any(not 1 <= n <= 256 for n in args.sizes):
        parser.error("image sizes must be 1..2048, ICO sizes 1..256")
    if args.variant != "app" and not args.output:
        parser.error("--variant requires --output")
    with Image.open(ROOT / "tools/tab-art.jpeg") as sheet:
        art = [cutout(sheet, i) for i in range(len(TABS))]
    outputs = {RES / f"{name}.png": (i, 256) for i, name in enumerate(TABS)}
    outputs.update({RES / "sys-mate.ico": (0, 0), RES / "app-icon.icns": (0, 0), RES / "app-icon.bmp": (0, 128)})
    if args.output:
        outputs = {args.output: (0 if args.variant == "app" else TABS.index(args.variant), args.size)}
    stale = 0
    for path, (index, size) in outputs.items():
        suffix = path.suffix.lower()
        if suffix == ".ico":
            data = ico({n: draw(art[index], n) for n in args.sizes})
        elif suffix == ".icns":
            data = icns({n: draw(art[index], n) for n in ICNS_SIZES})
        elif suffix in (".png", ".bmp"):
            data = (png if suffix == ".png" else bmp)(size, draw(art[index], size))
        else:
            parser.error("output extension must be .ico, .icns, .png or .bmp")
        if not path.exists() or path.read_bytes() != data:
            if args.check:
                print(f"STALE: {path}")
                stale += 1
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
    print(f"{'Checked' if args.check else 'Generated'} {len(outputs)} resources; {stale} stale")
    return int(stale != 0)


if __name__ == "__main__":
    raise SystemExit(main())
