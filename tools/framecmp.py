#!/usr/bin/env python3
"""Pair frames of two runs by frame number, align them and report differences
(dev tool for comparing the recompilation against the reference emulator).

The reference emulator outputs its full visible area while our headless
dumps contain the display area only; the reference image is searched for the
best matching offset (within a small window) before comparing.

usage: framecmp.py OURS_DIR REF_DIR [--sheet out.png] [--frames 0,20,...]
"""
import argparse
import glob
import os
import re

import numpy as np
from PIL import Image, ImageDraw


def frames_in(d):
    out = {}
    for f in glob.glob(os.path.join(d, "f*.*")):
        m = re.match(r"f(\d+)\.(bmp|png)$", os.path.basename(f))
        if m:
            out[int(m.group(1))] = f
    return out


def best_offset(a, b, search=24):
    """Find (dx, dy) so that b[dy:dy+h, dx:dx+w] matches a best."""
    h, w = a.shape[:2]
    best = (1e18, 0, 0)
    for dy in range(0, max(1, b.shape[0] - h + 1)):
        for dx in range(0, max(1, b.shape[1] - w + 1)):
            if dx > search * 4 or dy > search * 4:
                continue
            sub = b[dy:dy + h, dx:dx + w]
            if sub.shape != a.shape:
                continue
            e = float(np.abs(sub.astype(np.int32) - a.astype(np.int32)).mean())
            if e < best[0]:
                best = (e, dx, dy)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ours")
    ap.add_argument("ref")
    ap.add_argument("--sheet")
    ap.add_argument("--frames")
    ap.add_argument("--max", type=int, default=12)
    a = ap.parse_args()
    fo, fr = frames_in(a.ours), frames_in(a.ref)
    common = sorted(set(fo) & set(fr))
    if a.frames:
        want = {int(x) for x in a.frames.split(",")}
        common = [c for c in common if c in want]
    rows = []
    offset = None
    for n in common:
        A = np.asarray(Image.open(fo[n]).convert("RGB"))
        B = np.asarray(Image.open(fr[n]).convert("RGB"))
        if A.max() > 30:   # enough content to estimate the offset reliably
            e, dx, dy = best_offset(A, B)
            offset = (dx, dy)
        dx, dy = offset if offset else (0, 0)
        sub = B[dy:dy + A.shape[0], dx:dx + A.shape[1]]
        if sub.shape != A.shape:
            print(f"frame {n}: size mismatch {A.shape} vs {B.shape}")
            continue
        diff = np.abs(sub.astype(np.int32) - A.astype(np.int32)).max(axis=2)
        bad = float((diff > 24).mean() * 100)
        print(f"frame {n:6d}: mean abs diff {diff.mean():6.2f}  pixels differing {bad:6.2f}%  (ref offset {dx},{dy})")
        rows.append((n, A, sub, diff))
    if a.sheet and rows:
        rows = rows[: a.max]
        h, w = rows[0][1].shape[:2]
        sheet = Image.new("RGB", (w * 3, len(rows) * (h + 12)), (40, 40, 40))
        d = ImageDraw.Draw(sheet)
        for i, (n, A, B, D) in enumerate(rows):
            y = i * (h + 12)
            d.text((2, y), f"frame {n}: ours | reference | diff", fill=(255, 255, 0))
            sheet.paste(Image.fromarray(A), (0, y + 12))
            sheet.paste(Image.fromarray(B), (w, y + 12))
            dm = np.clip(D * 4, 0, 255).astype(np.uint8)
            sheet.paste(Image.fromarray(np.stack([dm, dm // 2, dm // 2], axis=2)), (2 * w, y + 12))
        sheet.save(a.sheet)


if __name__ == "__main__":
    main()
