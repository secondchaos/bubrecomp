#!/usr/bin/env python3
"""Make a labelled contact sheet from a list of PNG files (dev tool)."""
import sys
from PIL import Image, ImageDraw
files = sys.argv[2:]
out = sys.argv[1]
ims = [Image.open(f).convert("RGB") for f in files]
w = max(i.width for i in ims); h = max(i.height for i in ims)
cols = min(4, len(ims)); rows = (len(ims) + cols - 1) // cols
sheet = Image.new("RGB", (cols * w, rows * (h + 12)), (40, 40, 40))
d = ImageDraw.Draw(sheet)
for k, (f, im) in enumerate(zip(files, ims)):
    x, y = (k % cols) * w, (k // cols) * (h + 12)
    sheet.paste(im, (x, y + 12))
    d.text((x + 2, y), f.split("/")[-1], fill=(255, 255, 0))
sheet.save(out)
