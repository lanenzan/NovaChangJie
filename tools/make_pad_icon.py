#!/usr/bin/env python3
"""Generates src/tip/InputPad.ico, the 輸入法整合器 menu icon.

The source is src/tip/InputPad.svg. Render it first to a large PNG with a
transparent background (1024x1024, e.g. with a headless browser), then:

    python tools/make_pad_icon.py InputPad.png

Only the alpha channel matters: the menu colours the icon itself. Needs Pillow.
"""

import os
import sys

from PIL import Image, ImageFilter

from make_icons import write_ico

SIZES = [16, 20, 24, 28, 32, 40, 48, 64]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    alpha = Image.open(sys.argv[1]).convert("RGBA").getchannel("A")
    left, top, right, bottom = alpha.getbbox()
    side = max(right - left, bottom - top)  # Crop to a centred square around the ink.
    x, y = (left + right - side) // 2, (top + bottom - side) // 2
    alpha = alpha.crop((x, y, x + side, y + side))
    images = []
    for size in SIZES:
        small = alpha.resize((size, size), Image.LANCZOS)
        if size <= 24:
            small = small.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=0))
        image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        image.putalpha(small)
        images.append(image)
    root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    path = os.path.join(root, "src", "tip", "InputPad.ico")
    write_ico(path, images)
    print("wrote", path)


if __name__ == "__main__":
    main()
