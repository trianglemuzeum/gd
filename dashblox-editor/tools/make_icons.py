"""Draws the editor's icons (white on transparent, UHD 64x64) and the rounded shapes the panels are made of.
Run from the mod folder: python tools/make_icons.py"""
import math
import os

from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "resources", "icons")
S = 64          # final size (UHD)
SS = 8          # supersampling
W = S * SS
WHITE = (255, 255, 255, 255)


def canvas():
    im = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def p(v):
    return v * SS


def line(d, pts, width=5.0):
    pts = [(p(x), p(y)) for x, y in pts]
    w = int(p(width))
    d.line(pts, fill=WHITE, width=w)
    for x, y in pts:                                   # round joins and caps
        r = w / 2
        d.ellipse([x - r, y - r, x + r, y + r], fill=WHITE)


def save(im, name):
    im = im.resize((S, S), Image.LANCZOS)
    im.save(os.path.join(OUT, name + ".png"))


def arc_pts(cx, cy, r, a0, a1, n=40):
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def poly(d, pts):
    d.polygon([(p(x), p(y)) for x, y in pts], fill=WHITE)


def make():
    os.makedirs(OUT, exist_ok=True)
    # menu (three lines)
    im, d = canvas()
    for y in (18, 32, 46):
        line(d, [(14, y), (50, y)], 5)
    save(im, "menu")
    # gear
    im, d = canvas()
    cx = cy = 32
    teeth = []
    for i in range(16):
        a = math.radians(i * 22.5 - 11.25)
        r = 25 if i % 2 == 0 else 19
        a2 = math.radians(i * 22.5 + 11.25)
        teeth += [(cx + r * math.cos(a), cy + r * math.sin(a)), (cx + r * math.cos(a2), cy + r * math.sin(a2))]
    poly(d, teeth)
    r = p(8)
    d.ellipse([p(cx) - r, p(cy) - r, p(cx) + r, p(cy) + r], fill=(0, 0, 0, 0))
    save(im, "gear")
    # pencil
    im, d = canvas()
    poly(d, [(44, 10), (54, 20), (24, 50), (14, 40)])
    poly(d, [(14, 40), (24, 50), (10, 54)])
    im2, d2 = canvas()
    save(im, "pencil")
    # plus
    im, d = canvas()
    line(d, [(32, 13), (32, 51)], 5.5)
    line(d, [(13, 32), (51, 32)], 5.5)
    save(im, "plus")
    # trash
    im, d = canvas()
    line(d, [(14, 18), (50, 18)], 5)
    line(d, [(26, 12), (38, 12)], 5)
    line(d, [(19, 24), (22, 52), (42, 52), (45, 24)], 5)
    line(d, [(28, 28), (28, 46)], 3.5)
    line(d, [(36, 28), (36, 46)], 3.5)
    save(im, "trash")
    # pan (four arrows)
    im, d = canvas()
    line(d, [(32, 10), (32, 54)], 4.5)
    line(d, [(10, 32), (54, 32)], 4.5)
    for (x, y, dx, dy) in ((32, 8, 0, 1), (32, 56, 0, -1), (8, 32, 1, 0), (56, 32, -1, 0)):
        if dx == 0:
            poly(d, [(x, y), (x - 8, y + dy * 9), (x + 8, y + dy * 9)])
        else:
            poly(d, [(x, y), (x + dx * 9, y - 8), (x + dx * 9, y + 8)])
    save(im, "pan")
    # undo / redo
    for name, flip in (("undo", False), ("redo", True)):
        im, d = canvas()
        pts = arc_pts(34, 36, 15, 200, 450)
        pts = [(x, y) for x, y in pts]
        line(d, [(16, 22), (34, 22)] if False else pts[:1] + pts, 5)
        poly(d, [(12, 24), (24, 14), (25, 30)])
        if flip:
            im = im.transpose(Image.FLIP_LEFT_RIGHT)
        save(im, name)
    # rewind (two triangles left), triangle left / right
    im, d = canvas()
    poly(d, [(10, 32), (31, 18), (31, 46)])
    poly(d, [(32, 32), (53, 18), (53, 46)])
    save(im, "rewind")
    im, d = canvas()
    poly(d, [(18, 32), (44, 16), (44, 48)])
    save(im, "tri_left")
    im, d = canvas()
    poly(d, [(46, 32), (20, 16), (20, 48)])
    save(im, "tri_right")
    # zoom in / out
    for name, plus in (("zoom_in", True), ("zoom_out", False)):
        im, d = canvas()
        pts = arc_pts(28, 28, 16, 0, 360, 60)
        line(d, pts, 4.5)
        line(d, [(40, 40), (52, 52)], 6)
        line(d, [(21, 28), (35, 28)], 4)
        if plus:
            line(d, [(28, 21), (28, 35)], 4)
        save(im, name)
    # search (magnifier)
    im, d = canvas()
    line(d, arc_pts(28, 28, 15, 0, 360, 60), 5)
    line(d, [(39, 39), (52, 52)], 6)
    save(im, "search")
    # headphones
    im, d = canvas()
    line(d, arc_pts(32, 36, 20, 180, 360, 50), 5)
    for x in (12, 52):
        d.rounded_rectangle([p(x - 6), p(34), p(x + 6), p(54)], radius=p(4), fill=WHITE)
    save(im, "music")
    # play (outlined triangle), pause, stop
    im, d = canvas()
    line(d, [(20, 14), (50, 32), (20, 50), (20, 14)], 5)
    save(im, "play")
    im, d = canvas()
    d.rounded_rectangle([p(17), p(14), p(27), p(50)], radius=p(3), fill=WHITE)
    d.rounded_rectangle([p(37), p(14), p(47), p(50)], radius=p(3), fill=WHITE)
    save(im, "pause")
    im, d = canvas()
    d.rounded_rectangle([p(16), p(16), p(48), p(48)], radius=p(5), fill=WHITE)
    save(im, "stop")
    # chevron down / right, check, minus, close
    im, d = canvas()
    line(d, [(18, 26), (32, 40), (46, 26)], 5)
    save(im, "chevron")
    im, d = canvas()
    line(d, [(26, 18), (40, 32), (26, 46)], 5)
    save(im, "chevron_right")
    im, d = canvas()
    line(d, [(16, 33), (27, 44), (48, 21)], 6)
    save(im, "check")
    im, d = canvas()
    line(d, [(16, 32), (48, 32)], 5)
    save(im, "minus")
    im, d = canvas()
    line(d, [(19, 19), (45, 45)], 5)
    line(d, [(45, 19), (19, 45)], 5)
    save(im, "close")
    # a layer stack (explorer root)
    im, d = canvas()
    poly(d, [(32, 10), (54, 22), (32, 34), (10, 22)])
    line(d, [(10, 32), (32, 44), (54, 32)], 4.5)
    line(d, [(10, 42), (32, 54), (54, 42)], 4.5)
    save(im, "layers")

    # rounded shapes for panels and buttons (white, tinted in game). 9-sliced: corners stay round.
    for name, r in (("rr4", 4), ("rr6", 6), ("rr8", 8), ("rr12", 12), ("rr16", 16)):
        im = Image.new("RGBA", (W, W), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        dd.rounded_rectangle([0, 0, W - 1, W - 1], radius=p(r), fill=WHITE)
        im.resize((S, S), Image.LANCZOS).save(os.path.join(OUT, name + ".png"))
    # rounded outline (selection ring)
    for name, r, w in (("ring8", 8, 3), ("ring12", 12, 3)):
        im = Image.new("RGBA", (W, W), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        dd.rounded_rectangle([p(1), p(1), W - p(1), W - p(1)], radius=p(r), outline=WHITE, width=int(p(w)))
        im.resize((S, S), Image.LANCZOS).save(os.path.join(OUT, name + ".png"))
    print(sorted(os.listdir(OUT)))


if __name__ == "__main__":
    make()
