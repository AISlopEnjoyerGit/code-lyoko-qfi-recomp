"""Icon of the port, drawn here: a tower of light over a grid. Nothing from the game or the series."""
import math
import sys

from PIL import Image, ImageDraw, ImageFilter

S = 1024


def draw():
    base = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((24, 24, S - 24, S - 24), 210, fill=255)
    sky = Image.new('RGBA', (S, S))
    d = ImageDraw.Draw(sky)
    for y in range(S):
        t = y / S
        d.line((0, y, S, y), fill=(int(6 + 10 * t), int(16 + 52 * t), int(38 + 84 * t), 255))
    horizon = 640
    for i in range(1, 9):  # floor
        y = horizon + (S - horizon) * (i / 8) ** 1.8
        d.line((0, y, S, y), fill=(60, 190, 235, 150), width=5)
    for i in range(-9, 10):
        d.line((S / 2 + i * 46, horizon, S / 2 + i * 230, S), fill=(60, 190, 235, 150), width=5)
    glow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    g = ImageDraw.Draw(glow)
    g.polygon([(400, 0), (624, 0), (580, 720), (444, 720)], fill=(90, 220, 255, 150))
    sky.alpha_composite(glow.filter(ImageFilter.GaussianBlur(46)))
    d = ImageDraw.Draw(sky)
    d.polygon([(452, 150), (572, 150), (600, 700), (424, 700)], fill=(216, 246, 255, 255))
    for k, y in enumerate((250, 350, 450, 550)):
        w = 62 + 7 * k
        d.line((S / 2 - w, y, S / 2 + w, y), fill=(24, 96, 140, 255), width=12)
    for r, w in ((250, 26), (330, 14)):  # rings on the floor
        d.ellipse((S / 2 - r, 716 - r * 0.24, S / 2 + r, 716 + r * 0.24), outline=(150, 236, 255, 255), width=w)
    base.paste(sky, (0, 0), mask)
    ImageDraw.Draw(base).rounded_rectangle((24, 24, S - 24, S - 24), 210, outline=(110, 220, 255, 255), width=14)
    return base


out = sys.argv[1]
image = draw()
image.save(out, sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
image.resize((512, 512), Image.LANCZOS).save(out.replace('.ico', '.png'))
