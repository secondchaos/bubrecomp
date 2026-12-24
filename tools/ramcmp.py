#!/usr/bin/env python3
"""Compare RAM snapshots of two runs (dev tool).

For each common snapshot frame, prints the number of differing 32-bit words
inside a region (default: the BUBBLE.EXE data/bss area) and lists the first
differing words, so that the earliest divergence of game state can be found.

usage: ramcmp.py OURS_DIR REF_DIR [--lo 0x80018000] [--hi 0x801F0000] [--show 16]
"""
import argparse
import glob
import os
import re

import numpy as np


def snaps(d):
    out = {}
    for f in glob.glob(os.path.join(d, "ram_*.bin")):
        m = re.match(r"ram_(\d+)\.bin$", os.path.basename(f))
        if m:
            out[int(m.group(1))] = f
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ours")
    ap.add_argument("ref")
    ap.add_argument("--lo", default="0x80018000")
    ap.add_argument("--hi", default="0x80168800")
    ap.add_argument("--show", type=int, default=12)
    ap.add_argument("--frames")
    ap.add_argument("--exclude", default="", help="comma separated lo-hi ranges to ignore")
    a = ap.parse_args()
    lo, hi = int(a.lo, 0) & 0x1FFFFF, int(a.hi, 0) & 0x1FFFFF
    excl = []
    for r in a.exclude.split(","):
        if r:
            x, y = r.split("-")
            excl.append((int(x, 0) & 0x1FFFFF, int(y, 0) & 0x1FFFFF))
    so, sr = snaps(a.ours), snaps(a.ref)
    common = sorted(set(so) & set(sr))
    if a.frames:
        want = {int(x) for x in a.frames.split(",")}
        common = [c for c in common if c in want]
    for n in common:
        A = np.fromfile(so[n], dtype=np.uint32)
        B = np.fromfile(sr[n], dtype=np.uint32)
        idx = np.arange(lo // 4, hi // 4)
        d = idx[A[idx] != B[idx]]
        for x, y in excl:
            d = d[(d * 4 < x) | (d * 4 >= y)]
        print(f"frame {n:6d}: {len(d):7d} differing words in {lo | 0x80000000:08X}..{hi | 0x80000000:08X}")
        for k in d[: a.show]:
            print(f"      {0x80000000 | (k * 4):08X}: ours {A[k]:08X}  ref {B[k]:08X}")


if __name__ == "__main__":
    main()
