"""Static block cost model of the recompiler (tools/recompile.py)."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import mips  # noqa: E402
from recompile import block_cycles  # noqa: E402


def asm(*words):
    return [mips.decode(w, 0x80010000 + 4 * i) for i, w in enumerate(words)]


NOP = 0x00000000
LBU_V0 = 0x90820000      # lbu v0, 0(a0)
LBU_V1 = 0x90830000      # lbu v1, 0(a0)
BNE_V0 = 0x1440FFFF      # bne v0, zero, -1
ADDIU_A1 = 0x24A50001    # addiu a1, a1, 1
ADDIU_A2 = 0x24C60001    # addiu a2, a2, 1
MULT = 0x00850018        # mult a0, a1
MFLO = 0x00001012        # mflo v0

cases = [
    ("alu only", asm(ADDIU_A1, ADDIU_A2), 2),
    # 1 + 2 (fudge) + 5, delay slot 1, dependent branch absorbed
    ("lbu; nop; bne", asm(LBU_V0, NOP, BNE_V0), 9),
    # independent instructions after the delay slot are absorbed
    ("lbu; nop; addiu; addiu", asm(LBU_V0, NOP, ADDIU_A1, ADDIU_A2), 9),
    # back-to-back loads: the second has no fudge but cancels the first's absorption
    ("lbu; lbu; nop", asm(LBU_V1, LBU_V0, NOP), 15),
    ("mult; mflo", asm(MULT, MFLO), 8),
]
failed = 0
for name, insns, expect in cases:
    got = block_cycles(insns)
    ok = got == expect
    failed += not ok
    print(f"[{'OK' if ok else 'FAIL'}] {name}: {got} (expected {expect})")
sys.exit(1 if failed else 0)
