"""Writes a simulated camera frame: make_test_qr.py <text> <out.rgb565>"""
import sys, struct, qrcode
from PIL import Image, ImageFilter
q = qrcode.make(sys.argv[1], border=4).convert("L").resize((215, 215), Image.BILINEAR)
im = Image.new("RGB", (400, 240), (120, 90, 60)); im.paste(Image.new("RGB", (240, 330), (30, 30, 30)), (80, -45))
im.paste(q.convert("RGB"), (92, 12)); im = im.rotate(4, Image.BILINEAR, fillcolor=(120, 90, 60)).filter(ImageFilter.GaussianBlur(.7))
b = im.tobytes()
open(sys.argv[2], "wb").write(b"".join(struct.pack("<H", b[i] >> 3 << 11 | b[i+1] >> 2 << 5 | b[i+2] >> 3) for i in range(0, len(b), 3)))
