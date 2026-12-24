#!/usr/bin/env python3
"""Decompile a PS-X EXE with Ghidra (headless) for reverse engineering.

Uses the function entry points found by analyze.py (and names from
symbols/*.toml) and writes pseudo-C to extracted/decomp/<EXE>.c. Output
is derived from the original program and therefore stays in extracted/
(git-ignored).

Usage: python3 tools/decompile.py extracted/exe/BUBBLE.EXE [--ghidra DIR]
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from analyze import load_program  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("exe")
    ap.add_argument("--ghidra", default=str(next((ROOT / ".cache").glob("ghidra_*_PUBLIC"), "")))
    ap.add_argument("--out", default=str(ROOT / "extracted" / "decomp"))
    args = ap.parse_args()
    exe_path = Path(args.exe)
    prog = load_program(exe_path, ROOT / "symbols")
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    (ROOT / "extracted" / "ghidra_work").mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="ghidra_", dir=str(ROOT / "extracted" / "ghidra_work")))
    raw = work / (exe_path.name + ".bin")
    raw.write_bytes(prog.exe.text)
    entries = work / "entries.txt"
    entries.write_text("".join(f"{a:08X} {f.name}\n" for a, f in sorted(prog.functions.items())))
    headless = Path(args.ghidra) / "support" / "analyzeHeadless"
    cmd = [str(headless), str(work), "proj", "-import", str(raw),
           "-processor", "MIPS:LE:32:default", "-cspec", "default",
           "-loader", "BinaryLoader", "-loader-baseAddr", f"0x{prog.exe.t_addr:08X}",
           "-scriptPath", str(ROOT / "tools" / "ghidra"),
           "-postScript", "ExportDecomp.java", str(entries), str(out / (exe_path.name + ".c")),
           "-noanalysis", "-deleteProject"]
    env = dict(os.environ)
    env.setdefault("JAVA_HOME", "/usr/lib/jvm/java-21-openjdk-amd64")
    print(" ".join(cmd))
    r = subprocess.run(cmd, env=env)
    shutil.rmtree(work, ignore_errors=True)
    sys.exit(r.returncode)


if __name__ == "__main__":
    main()
