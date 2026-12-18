"""Makes the mod's pictures and fonts before the build (run by the GitHub workflow):
- resources/icons/*.png  (tools/make_icons.py)
- resources/fonts/SourceSans3-SemiBold.ttf and -Bold.ttf, from Google Fonts' Source Sans 3 (SIL Open Font License)
- logo.png
Run from anywhere: python tools/make_resources.py"""
import os
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
FONT_URL = "https://raw.githubusercontent.com/google/fonts/main/ofl/sourcesans3/SourceSans3%5Bwght%5D.ttf"


def icons():
    sys.path.insert(0, HERE)
    import make_icons
    make_icons.make()


def fonts():
    from fontTools.ttLib import TTFont
    from fontTools.varLib import instancer

    out = os.path.join(ROOT, "resources", "fonts")
    os.makedirs(out, exist_ok=True)
    var_path = os.path.join(out, "SourceSans3-var.ttf.tmp")
    if not os.path.exists(var_path):
        print("downloading Source Sans 3")
        with urllib.request.urlopen(FONT_URL, timeout=120) as r, open(var_path, "wb") as f:
            f.write(r.read())
    for weight, name in ((600, "SemiBold"), (700, "Bold")):
        font = TTFont(var_path)
        inst = instancer.instantiateVariableFont(font, {"wght": weight})
        dest = os.path.join(out, f"SourceSans3-{name}.ttf")
        inst.save(dest)
        print("made", dest, os.path.getsize(dest))
    os.remove(var_path)


def logo():
    from PIL import Image, ImageDraw
    S, W = 8, 336
    img = Image.new("RGBA", (W * S, W * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([0, 0, W * S - 1, W * S - 1], radius=70 * S, fill=(10, 11, 14, 255))
    d.rounded_rectangle([28 * S, 28 * S, (W - 28) * S, 82 * S], radius=14 * S, fill=(28, 30, 36, 255))
    for i, c in enumerate([(56, 132, 255), (240, 240, 242), (240, 240, 242)]):
        x = 44 + i * 40
        d.rounded_rectangle([x * S, 40 * S, (x + 30) * S, 70 * S], radius=7 * S, fill=(44, 47, 56, 255))
        d.ellipse([(x + 10) * S, 50 * S, (x + 20) * S, 60 * S], fill=c)
    for r in range(3):
        for c in range(3):
            x, y = 40 + c * 58, 110 + r * 58
            d.rounded_rectangle([x * S, y * S, (x + 48) * S, (y + 48) * S], radius=9 * S, fill=(24, 26, 31, 255))
            d.rectangle([(x + 14) * S, (y + 14) * S, (x + 34) * S, (y + 34) * S], fill=(240, 240, 242, 255))
    x, y = 40 + 58, 110 + 58
    d.rounded_rectangle([(x - 3) * S, (y - 3) * S, (x + 51) * S, (y + 51) * S], radius=11 * S,
                        outline=(56, 132, 255, 255), width=5 * S)
    d.rounded_rectangle([222 * S, 110 * S, (W - 28) * S, (W - 40) * S], radius=12 * S, fill=(28, 30, 36, 255))
    for i in range(4):
        y = 128 + i * 36
        d.rounded_rectangle([234 * S, y * S, (W - 40) * S, (y + 20) * S], radius=5 * S, fill=(44, 47, 56, 255))
    img = img.resize((W, W), Image.LANCZOS)
    img.save(os.path.join(ROOT, "logo.png"))
    print("made logo.png")


if __name__ == "__main__":
    icons()
    fonts()
    logo()
