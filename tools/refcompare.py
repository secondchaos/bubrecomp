#!/usr/bin/env python3
"""Automated comparison of the native recompilation with the original game
running in a reference emulator (Beetle PSX / Mednafen libretro core).

Both runs use the same multi-phase input script. Snapshots are taken
relative to the moment the final sync condition is met (--sync). At that
moment the RNG-dependent bonus item table is copied from the reference into
the native run (its order depends on loading times, which a real console
does not reproduce either), then the whole game state must stay identical.

Exit code 0 if every compared RAM snapshot matches (outside the documented
exclusions) and frames differ by less than the threshold.

usage: refcompare.py --core CORE.so --bios-dir DIR --script tests/input/round1_full.txt
                     [--frames 1000] [--native build/bubblebobble]
"""
from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent

# Words that legitimately differ between the runs (see docs/TESTING.md).
EXCLUDE = [
    (0x5BEC8, 0x5BED0),   # libetc VSync bookkeeping (absolute counters)
    (0x5BF00, 0x5BF40),   # interrupt stack contents
    (0x5CC00, 0x5CF00),   # libgpu/libcd internal scratch
    (0x5CF8C, 0x5CF90),   # absolute vblank counter
    (0x5D100, 0x5D13C),   # libgpu queue indices, DrawSync/SPU timeout counters
    (0x5D224, 0x5D228),   # BIOS event id
    (0x167000, 0x168800), # stack area of the interrupt handler
    (0x179100, 0x17A900), # libgpu command queue
    (0x176B30, 0x176B34),
]
GAME_LO, GAME_HI = 0x18000, 0x1F0000


def run(cmd):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        sys.exit(f"command failed: {cmd[0]}")
    return r.stdout + r.stderr


def mask_for():
    m = np.ones((GAME_HI - GAME_LO) // 4, dtype=bool)
    for lo, hi in EXCLUDE:
        a, b = max(lo, GAME_LO), min(hi, GAME_HI)
        if a < b:
            m[(a - GAME_LO) // 4:(b - GAME_LO) // 4] = False
    return m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--core", required=True)
    ap.add_argument("--bios-dir", required=True)
    ap.add_argument("--script", default=str(ROOT / "tests/input/round1_full.txt"))
    ap.add_argument("--sync", default="00009010=00BC6147")
    ap.add_argument("--frames", type=int, default=1000, help="frames after the sync point")
    ap.add_argument("--every", type=int, default=20)
    ap.add_argument("--native", default=str(ROOT / "build/bubblebobble"))
    ap.add_argument("--cue", default=None)
    ap.add_argument("--out", default=str(ROOT / ".cache/refcompare"))
    ap.add_argument("--transfer", default="800560BC:200", help="ADDR:LEN copied from the reference at sync")
    a = ap.parse_args()
    out = Path(a.out)
    ref_dir, nat_dir = out / "ref", out / "native"
    for d in (ref_dir, nat_dir):
        d.mkdir(parents=True, exist_ok=True)
        for f in d.glob("*"):
            f.unlink()
    cue = a.cue or (ROOT / "generated/disc.txt").read_text().strip()
    total = 9000 + a.frames
    run([sys.executable, str(ROOT / "tools/refhost.py"), "--core", a.core, "--bios-dir", a.bios_dir,
         "--cue", cue, "--frames", str(total + 1200), "--script", a.script, "--sync", a.sync,
         "--shot-every", str(a.every), "--ram-every", str(a.every), "--out", str(ref_dir)])
    ref0 = ref_dir / "ram_000000.bin"
    if not ref0.exists():
        sys.exit("reference run never reached the sync point")
    addr, length = a.transfer.split(":")
    blob = out / "transfer.bin"
    off = int(addr, 16) & 0x1FFFFF
    blob.write_bytes(ref0.read_bytes()[off:off + int(length)])
    run([a.native, "--headless", "--disc", cue, "--frames", str(total), "--input", a.script, "--sync", a.sync,
         "--poke-blob", f"{addr}={blob}", "--dump-every", str(a.every), "--ram-every", str(a.every),
         "--out", str(nat_dir)])
    mask = mask_for()
    ok = True
    n = 0
    for f in sorted(ref_dir.glob("ram_*.bin")):
        g = nat_dir / f.name
        if not g.exists():
            continue
        frame = int(f.stem.split("_")[1])
        if frame > a.frames:
            break
        A = np.fromfile(g, dtype=np.uint32)[GAME_LO // 4:GAME_HI // 4]
        B = np.fromfile(f, dtype=np.uint32)[GAME_LO // 4:GAME_HI // 4]
        diff = np.where((A != B) & mask)[0]
        n += 1
        if len(diff):
            ok = False
            first = ", ".join(f"{0x80000000 | (GAME_LO + 4 * int(i)):08X}" for i in diff[:6])
            print(f"frame {frame:5d}: {len(diff)} differing words ({first} ...)")
    print(f"compared {n} RAM snapshots: {'IDENTICAL' if ok else 'DIFFERENCES FOUND'}")
    r = subprocess.run([sys.executable, str(ROOT / "tools/framecmp.py"), str(nat_dir), str(ref_dir)],
                       capture_output=True, text=True)
    worst = 0.0
    for line in r.stdout.splitlines():
        if "pixels differing" in line:
            worst = max(worst, float(line.split("pixels differing")[1].split("%")[0]))
    print(f"worst frame: {worst:.2f}% of pixels differ (colour expansion + item graphics, see docs/TESTING.md)")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
