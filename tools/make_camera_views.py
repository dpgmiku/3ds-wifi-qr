#!/usr/bin/env python3
"""Simulated camera pictures of a phone: blurred, noisy, small, tilted, unevenly lit, light and dark
mode, plain squares and the dotted style with round corners and a logo that Samsung phones show.
Usage: make_camera_views.py <output folder>"""
import os, random, sys
import numpy as np
import qrcode
from PIL import Image, ImageDraw, ImageFilter, ImageOps

random.seed(3); np.random.seed(3)
TEXT = ["WIFI:S:FRITZ!Box 7590 AB;T:WPA;P:12345678901234567890;H:false;;", "WIFI:S:Home;T:WPA;P:secret123;H:false;;"]
S = 8  # drawing pixels per module

def draw(text, dots):
    ecc = qrcode.constants.ERROR_CORRECT_Q if dots else qrcode.constants.ERROR_CORRECT_L
    q = qrcode.QRCode(border=3, error_correction=ecc)
    q.add_data(text); q.make()
    m = np.array(q.get_matrix()); n = len(m)
    if not dots:
        return Image.fromarray(np.where(m, 0, 255).astype(np.uint8)).resize((n * S, n * S), 0)
    im = Image.new("L", (n * S, n * S), 255); d = ImageDraw.Draw(im)
    def disc(x, y, r, c): d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=c)
    for y in range(n):
        for x in range(n):
            if m[y][x]: disc(x + .5, y + .5, .42, 0)
    for x, y in ((6.5, 6.5), (n - 6.5, 6.5), (6.5, n - 6.5)):
        d.rectangle([(x - 3.5) * S, (y - 3.5) * S, (x + 3.5) * S, (y + 3.5) * S], fill=255)
        disc(x, y, 3.5, 60); disc(x, y, 2.5, 255); disc(x, y, 1.5, 60)
    disc(n / 2, n / 2, 4, 255); disc(n / 2, n / 2, 3.4, 150)
    return im

def view(text, module, blur, dark, dots, tilt, noise):
    code = draw(text, dots)
    if dark: code = ImageOps.invert(code)
    n, k = code.width // S, S / module
    W, H = int(400 * k), int(240 * k)
    scene = Image.new("L", (W, H), 70)
    phone = Image.new("L", (int(n * S * 1.15), int(n * S * 2.2)), 20 if dark else 245)
    phone.paste(code, ((phone.width - code.width) // 2, phone.height // 3))
    scene.paste(phone, (W // 2 - phone.width // 2, H // 2 - phone.height // 3 - code.height // 2))
    im = scene.rotate(tilt, Image.BILINEAR, fillcolor=70).resize((400, 240), Image.BOX)
    sharp = np.array(im.filter(ImageFilter.GaussianBlur(blur)), float)
    glow = np.array(im.filter(ImageFilter.GaussianBlur(14)), float)
    light = .62 + .5 * np.arange(400) / 400
    g = np.clip((sharp * .8 + glow * .25) * light + 12 + np.random.normal(0, noise, (240, 400)), 0, 255).astype(np.uint16)
    return (g >> 3 << 11 | g >> 2 << 5 | g >> 3).astype("<u2")

os.makedirs(sys.argv[1], exist_ok=True)
for dots in (False, True):
    for dark in (False, True):
        for module, blur in ((5.1, 1.1), (4.5, 1.6), (3.5, 1.0)):
            for i in range(10):
                v = view(TEXT[i % 2], module, blur, dark, dots, random.uniform(-10, 10), random.choice([3, 6, 9]))
                v.tofile(f"{sys.argv[1]}/{'dots' if dots else 'squares'}-{'dark' if dark else 'light'}-{module}-{i}.bin")
