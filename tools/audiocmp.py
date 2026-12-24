#!/usr/bin/env python3
"""Compare two WAV recordings (dev tool): finds the best time alignment of
their loudness envelopes and reports envelope correlation and level ratio.

usage: audiocmp.py ours.wav reference.wav [--window-ms 20] [--plot out.png]
"""
import argparse
import wave

import numpy as np


def load(path):
    with wave.open(path) as w:
        n = w.getnframes()
        data = np.frombuffer(w.readframes(n), dtype=np.int16).astype(np.float32)
        ch = w.getnchannels()
        rate = w.getframerate()
    return data.reshape(-1, ch), rate


def envelope(x, rate, ms):
    hop = int(rate * ms / 1000)
    m = x.mean(axis=1)
    n = len(m) // hop
    return np.sqrt((m[: n * hop].reshape(n, hop) ** 2).mean(axis=1) + 1e-9)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ours")
    ap.add_argument("ref")
    ap.add_argument("--window-ms", type=float, default=20)
    ap.add_argument("--plot")
    a = ap.parse_args()
    x, r1 = load(a.ours)
    y, r2 = load(a.ref)
    ex, ey = envelope(x, r1, a.window_ms), envelope(y, r2, a.window_ms)
    lx, ly = np.log10(ex), np.log10(ey)
    best = (-2, 0)
    for lag in range(-len(lx) + 50, len(ly) - 50):
        if lag >= 0:
            p, q = lx, ly[lag:]
        else:
            p, q = lx[-lag:], ly
        n = min(len(p), len(q))
        if n < 200:
            continue
        p, q = p[:n], q[:n]
        if p.std() < 1e-6 or q.std() < 1e-6:
            continue
        c = float(np.corrcoef(p, q)[0, 1])
        if c > best[0]:
            best = (c, lag)
    c, lag = best
    print(f"best lag: {lag * a.window_ms / 1000:.2f} s (ref is later by this), envelope correlation {c:.3f}")
    if lag >= 0:
        p, q = ex, ey[lag:]
    else:
        p, q = ex[-lag:], ey
    n = min(len(p), len(q))
    loud = q[:n] > 300
    if loud.any():
        ratio = float(np.median(p[:n][loud] / q[:n][loud]))
        print(f"level ratio ours/ref (median over loud windows): {ratio:.3f}")
    if a.plot:
        from PIL import Image, ImageDraw
        W, H = 1600, 300
        img = Image.new("RGB", (W, H), (20, 20, 20))
        d = ImageDraw.Draw(img)
        for arr, col, off in ((np.log10(p[:n]), (255, 200, 0), 0), (np.log10(q[:n]), (0, 200, 255), 0)):
            pts = [(i * W / n, H - (v - 1) / 4 * H) for i, v in enumerate(arr)]
            d.line(pts, fill=col, width=1)
        img.save(a.plot)


if __name__ == "__main__":
    main()
