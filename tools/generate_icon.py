"""Cut the tab illustrations and desktop icons from SysMate's contact sheet, and draw the tabs it has none for."""

import argparse
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.dont_write_bytecode = True
from iconlib import ICNS_SIZES, ICON_SIZES, bmp, icns, ico, png

ROOT = Path(__file__).resolve().parents[1]
RES = ROOT / "src/res"
TABS = ("sys-mate", "processes", "network", "windows", "lighting", "about", "startup", "cleanup")
CUT = 6  # the first of them are on the sheet; the rest are drawn here
CANVAS = 1200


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


def painted(mask, top, bottom, rim=16):
    """The mask filled from top to bottom, with a dark rim and a light upper edge, as the sheet's objects have."""
    ramp = np.linspace(0, 1, CANVAS)[:, None, None]
    fill = np.array(top) * (1 - ramp) + np.array(bottom) * ramp
    fill = np.broadcast_to(fill, (CANVAS, CANVAS, 3)).astype("uint8")
    outer = mask.filter(ImageFilter.MaxFilter(2 * (rim // 2) + 1))
    image = Image.new("RGBA", mask.size)
    image.paste((28, 32, 42, 255), mask=outer)
    image.paste(Image.fromarray(fill), mask=mask)
    lowered = Image.new("L", mask.size)
    lowered.paste(mask, (0, 12))
    edge = np.clip(np.asarray(mask, dtype=int) - np.asarray(lowered, dtype=int), 0, 255) * 0.55
    light = Image.new("RGBA", mask.size, (255, 255, 255, 0))
    light.putalpha(Image.fromarray(edge.astype("uint8")).filter(ImageFilter.GaussianBlur(3)))
    return Image.alpha_composite(image, light)


def shape(paint):
    mask = Image.new("L", (CANVAS, CANVAS))
    paint(ImageDraw.Draw(mask))
    return mask


def startup():
    disc = painted(shape(lambda d: d.ellipse((90, 90, 1110, 1110), fill=255)), (96, 106, 126), (38, 43, 56), 24)
    well = painted(shape(lambda d: d.ellipse((190, 190, 1010, 1010), fill=255)), (30, 34, 45), (52, 59, 76))

    def power(d):
        d.arc((350, 370, 850, 870), -52, 232, fill=255, width=88)
        d.rounded_rectangle((556, 280, 644, 620), 44, fill=255)

    sign = shape(power)
    glow = Image.new("RGBA", sign.size, (40, 190, 255, 0))
    glow.putalpha(sign.filter(ImageFilter.GaussianBlur(38)).point(lambda n: min(255, int(n * 0.9))))
    image = Image.alpha_composite(Image.alpha_composite(disc, well), glow)
    return Image.alpha_composite(image, painted(sign, (150, 232, 255), (0, 140, 230), 8))


def cleanup():
    handle = painted(shape(lambda d: d.rounded_rectangle((562, 40, 638, 640), 36, fill=255)), (232, 176, 104), (150, 92, 40))
    band = painted(shape(lambda d: d.rounded_rectangle((450, 590, 750, 712), 30, fill=255)), (90, 200, 255), (0, 110, 190))
    bristles = [(470, 700), (730, 700), (900, 1120), (300, 1120)]
    head = painted(shape(lambda d: d.polygon(bristles, fill=255)), (255, 226, 130), (226, 150, 40))
    straws = Image.new("RGBA", (CANVAS, CANVAS))
    pen = ImageDraw.Draw(straws)
    for i in range(1, 8):
        t = i / 8
        pen.line((470 + 260 * t, 730, 300 + 600 * t, 1112), fill=(150, 92, 20, 190), width=11)
    broom = Image.new("RGBA", (CANVAS, CANVAS))
    for part in (handle, head, straws, band):
        broom = Image.alpha_composite(broom, part)
    broom = broom.rotate(-32, Image.Resampling.BICUBIC, center=(600, 640))

    def sparkle(d):
        for x, y, n in ((930, 330, 120), (1080, 560, 70), (760, 170, 60)):
            d.polygon([(x, y - n), (x + n // 5, y - n // 5), (x + n, y), (x + n // 5, y + n // 5),
                       (x, y + n), (x - n // 5, y + n // 5), (x - n, y), (x - n // 5, y - n // 5)], fill=255)

    return Image.alpha_composite(broom, painted(shape(sparkle), (190, 240, 255), (60, 180, 255), 8))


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
        art = [cutout(sheet, i) for i in range(CUT)]
    art += [image.crop(image.getbbox()) for image in (startup(), cleanup())]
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
