#!/usr/bin/env python3
"""Simulated camera pictures of a phone: blurred, noisy, small, tilted, unevenly lit, light and dark mode.
Usage: make_camera_views.py <output folder>"""
import os, random, sys
import numpy as np
import qrcode
from PIL import Image, ImageFilter

random.seed(3); np.random.seed(3)
TEXT = ["WIFI:S:FRITZ!Box 7590 AB;T:WPA;P:12345678901234567890;H:false;;", "WIFI:S:Home;T:WPA;P:secret123;H:false;;"]
S = 8  # drawing pixels per module

def view(text, module, blur, dark, tilt, noise):
    q = qrcode.QRCode(border=3, error_correction=qrcode.constants.ERROR_CORRECT_L)
    q.add_data(text); q.make()
    a = np.where(np.array(q.get_matrix()), 0, 255).astype(np.uint8)
    n, k = len(a), S / module
    code = Image.fromarray(255 - a if dark else a).resize((n * S, n * S), 0)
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
for dark in (False, True):
    for module, blur in ((5.1, 1.1), (4.5, 1.6), (3.5, 1.0)):
        for i in range(10):
            v = view(TEXT[i % 2], module, blur, dark, random.uniform(-10, 10), random.choice([3, 6, 9]))
            v.tofile(f"{sys.argv[1]}/{'dark' if dark else 'light'}-{module}-{i}.bin")
