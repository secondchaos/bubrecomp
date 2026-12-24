#!/usr/bin/env python3
"""Make a labelled contact sheet from images (dev tool).

usage: contact.py OUT.png FILES...            explicit files
       contact.py OUT.png --dir D [--glob G] [--every N] [--cols C] [--scale S]
"""
import argparse
import glob
import os
import sys

from PIL import Image, ImageDraw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("files", nargs="*")
    ap.add_argument("--dir")
    ap.add_argument("--glob", default="f*.*")
    ap.add_argument("--every", type=int, default=1)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--max", type=int, default=24)
    ap.add_argument("--cols", type=int, default=4)
    ap.add_argument("--scale", type=float, default=1.0)
    a = ap.parse_args()
    files = list(a.files)
    if a.dir:
        files += sorted(glob.glob(os.path.join(a.dir, a.glob)))
    files = files[a.first::a.every][:a.max]
    if not files:
        sys.exit("no input files")
    ims = []
    for f in files:
        im = Image.open(f).convert("RGB")
        if a.scale != 1.0:
            im = im.resize((int(im.width * a.scale), int(im.height * a.scale)), Image.NEAREST)
        ims.append(im)
    w = max(i.width for i in ims)
    h = max(i.height for i in ims)
    cols = min(a.cols, len(ims))
    rows = (len(ims) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * w, rows * (h + 12)), (40, 40, 40))
    d = ImageDraw.Draw(sheet)
    for k, (f, im) in enumerate(zip(files, ims)):
        x, y = (k % cols) * w, (k // cols) * (h + 12)
        sheet.paste(im, (x, y + 12))
        d.text((x + 2, y), os.path.basename(f), fill=(255, 255, 0))
    sheet.save(a.out)
    print(f"{a.out}: {len(ims)} images")


if __name__ == "__main__":
    main()
