#!/usr/bin/env python3
"""Makes docs/screenshots from the simulated console.
Usage: make_screenshots.py <compiled tests/host>. Needs qrcode, pillow and numpy."""
import os, subprocess, sys, tempfile
import numpy as np
import qrcode
from PIL import Image, ImageDraw, ImageFilter

def phone():  # an invented phone showing a dotted code, as the camera would see it
    q = qrcode.QRCode(border=0, error_correction=qrcode.constants.ERROR_CORRECT_Q)
    q.add_data("WIFI:S:CafeGuest;T:WPA;P:flatwhite42;;"); q.make()
    m = q.get_matrix(); n = len(m); S = 4; c = 5.2 * S
    im = Image.new("RGB", (400 * S, 240 * S), (134, 104, 78)); d = ImageDraw.Draw(im)
    ox, oy = 200 * S - n * c / 2, 118 * S - n * c / 2
    d.rounded_rectangle([105 * S, -60 * S, 295 * S, 320 * S], 20 * S, fill=(28, 28, 32))
    d.rectangle([112 * S, -50 * S, 288 * S, 310 * S], fill=(250, 250, 252))
    def disc(x, y, r, f): d.ellipse([ox + (x - r) * c, oy + (y - r) * c, ox + (x + r) * c, oy + (y + r) * c], fill=f)
    for y in range(n):
        for x in range(n):
            corner = (x < 7 and y < 7) or (x >= n - 7 and y < 7) or (x < 7 and y >= n - 7)
            if m[y][x] and not corner: disc(x + .5, y + .5, .43, (20, 20, 20))
    for x, y in ((3.5, 3.5), (n - 3.5, 3.5), (3.5, n - 3.5)):
        disc(x, y, 3.5, (50, 50, 54)); disc(x, y, 2.5, (250, 250, 252)); disc(x, y, 1.5, (50, 50, 54))
    im = im.rotate(-3, Image.BICUBIC, fillcolor=(134, 104, 78)).resize((400, 240), Image.LANCZOS).filter(ImageFilter.GaussianBlur(.6))
    a = np.array(im).astype(np.uint16)
    return (a[..., 0] >> 3 << 11 | a[..., 1] >> 2 << 5 | a[..., 2] >> 3).astype("<u2")

host, out = os.path.abspath(sys.argv[1]), os.path.abspath("docs/screenshots")
os.makedirs(out, exist_ok=True)
with tempfile.TemporaryDirectory() as t:
    phone().tofile(f"{t}/code.bin")
    subprocess.run([host, "--screens", "code.bin"], cwd=t, check=True)
    for f in sorted(os.listdir(f"{t}/shots")):
        s = Image.open(f"{t}/shots/{f}").convert("RGB")
        im = Image.new("RGBA", (432, 516), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, 431, 515], 18, fill=(24, 24, 28, 255))
        im.paste(s.crop((0, 0, 400, 240)), (16, 16)); im.paste(s.crop((40, 244, 360, 484)), (56, 264))
        im.quantize(128, method=Image.Quantize.FASTOCTREE).save(f"{out}/{f[:-4]}.png", optimize=True)
