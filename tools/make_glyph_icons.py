#!/usr/bin/env python3
"""Generates the character icons of the taskbar button and its menu, so that
the font is not needed on the user's computer.

    src/tip/ModeChinese.ico     中
    src/tip/ModeSimplified.ico  简
    src/tip/ModeEnglish.ico     英
    src/tip/MenuPunct.ico       「」

Only the alpha channel matters: the code colours the icons itself. Each
character is centred with a margin of size/16 pixels on its longer axis; the
taskbar icon relies on that margin to move it into the lower-left corner.

Needs Pillow and Noto Sans CJK TC Black (SIL Open Font License), as
NotoSansCJK-Black.ttc or NotoSansCJKtc-Black.otf. The smaller "Noto Sans TC"
has no 简. https://github.com/notofonts/noto-cjk

    python tools/make_glyph_icons.py NotoSansCJK-Black.ttc
"""

import os
import sys

from PIL import Image, ImageDraw, ImageFont

from make_icons import write_ico

SIZES = [16, 20, 24, 28, 32, 36, 40, 48, 56, 64]
ICONS = {
    "ModeChinese.ico": "中",
    "ModeSimplified.ico": "简",
    "ModeEnglish.ico": "英",
    "MenuPunct.ico": "「」",
}
FONT_NAME = ("Noto Sans CJK TC", "Black")


def load_font(path):
    for index in range(10):  # A .ttc holds one face per region.
        try:
            font = ImageFont.truetype(path, 800, index=index)
        except OSError:
            break
        family, style = font.getname()
        if (family, style) == FONT_NAME or family == " ".join(FONT_NAME):
            return font
    sys.exit("%s does not contain %s" % (path, " ".join(FONT_NAME)))


def render(ink, size):
    box = size - 2 * ((size + 8) // 16)
    scale = min(box / ink.width, box / ink.height)
    w, h = round(ink.width * scale), round(ink.height * scale)
    alpha = Image.new("L", (size, size), 0)
    alpha.paste(ink.resize((w, h), Image.LANCZOS), ((size - w) // 2, (size - h) // 2))
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    image.putalpha(alpha)
    return image


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    font = load_font(sys.argv[1])
    root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    for name, text in ICONS.items():
        ink = Image.new("L", (2400, 1600), 0)
        ImageDraw.Draw(ink).text((100, 100), text, font=font, fill=255)
        ink = ink.crop(ink.getbbox())
        path = os.path.join(root, "src", "tip", name)
        write_ico(path, [render(ink, size) for size in SIZES])
        print("wrote", path)


if __name__ == "__main__":
    main()
