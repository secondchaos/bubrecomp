#!/usr/bin/env python3
"""Static analysis of PS-X executables: function discovery, control-flow
recovery (incl. jump tables), BIOS call stub detection and listings.

The result (a `Program`) is consumed by the recompiler (recompile.py) and
can be written as an annotated disassembly listing for reverse engineering.

Function discovery is a recursive descent from
  * the executable entry point,
  * `jal` targets,
  * code addresses referenced from data or built with lui/addiu pairs
    (callbacks, function pointer tables),
  * manually supplied seeds in symbols/<exe>.toml.
"""
from __future__ import annotations

import argparse
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mips  # noqa: E402
from mips import Insn, K_BRANCH, K_JUMP, K_JUMPR, K_INVALID  # noqa: E402
from psxexe import PsxExe, load_exe  # noqa: E402
import symbols as symmod  # noqa: E402

BIOS_TABLES = {0xA0, 0xB0, 0xC0}


@dataclass
class JumpTable:
    jr_addr: int          # address of the jr instruction
    table_addr: int
    targets: list[int]


@dataclass
class Function:
    addr: int
    name: str = ""
    insns: dict[int, Insn] = field(default_factory=dict)   # addr -> insn (incl. delay slots)
    labels: set[int] = field(default_factory=set)          # branch targets inside the function
    calls: set[int] = field(default_factory=set)           # direct jal targets
    call_sites: dict[int, int] = field(default_factory=dict)  # jal address -> target
    tailcalls: set[int] = field(default_factory=set)       # j targets that are other functions
    jumptables: dict[int, JumpTable] = field(default_factory=dict)
    indirect_jumps: set[int] = field(default_factory=set)  # jr <reg> without a recovered table
    bios_stub: tuple[int, int] | None = None               # (table, function) for BIOS call stubs
    end: int = 0

    @property
    def size(self) -> int:
        return self.end - self.addr


class Program:
    def __init__(self, exe: PsxExe, syms: symmod.SymbolFile | None = None, extra_ranges=()):
        self.exe = exe
        self.syms = syms or symmod.SymbolFile()
        self.functions: dict[int, Function] = {}
        self.warnings: list[str] = []
        self._decoded: dict[int, Insn] = {}

    # ------------------------------------------------------------------
    def insn(self, addr: int) -> Insn | None:
        if not self.exe.contains(addr) or addr & 3:
            return None
        i = self._decoded.get(addr)
        if i is None:
            i = mips.decode(self.exe.word(addr), addr)
            self._decoded[addr] = i
        return i

    def is_code_addr(self, a: int) -> bool:
        return self.exe.contains(a) and (a & 3) == 0

    # ------------------------------------------------------------------
    def analyze(self):
        seeds = [self.exe.pc0] + list(self.syms.function_seeds())
        known = set(seeds)
        work = list(seeds)

        def drain():
            while work:
                a = work.pop()
                if a in self.functions or not self.is_code_addr(a):
                    continue
                f = self._trace(a, known)
                if f is None:
                    continue
                self.functions[a] = f
                for t in f.calls:
                    if t not in known:
                        known.add(t)
                        work.append(t)

        # Iterate to a fixpoint: jal targets, then code pointers found in data
        # and lui/addiu pairs (callbacks), then setjmp return sites (re-entered
        # by longjmp: the BIOS enters Psy-Q's interrupt dispatcher this way).
        while True:
            drain()
            before = len(self.functions)
            for p in self._pointer_candidates():
                if p not in known and self._plausible_entry(p):
                    known.add(p)
                    work.append(p)
            setjmp_stubs = {a for a, f in self.functions.items()
                            if f.bios_stub == (0xA0, 0x13) or self._is_setjmp_like(f)}
            for f in list(self.functions.values()):
                for site, tgt in f.call_sites.items():
                    if tgt in setjmp_stubs and (site + 8) not in known:
                        known.add(site + 8)
                        work.append(site + 8)
            drain()
            if len(self.functions) == before:
                break
        # re-trace everything now that the full entry set is known so that
        # j-to-function-entry is classified as a tail call consistently
        entries = set(self.functions)
        for a in list(self.functions):
            self.functions[a] = self._trace(a, entries) or self.functions[a]
        for a, f in self.functions.items():
            f.name = self.syms.name_for(a) or self._auto_name(f)

    def _auto_name(self, f: Function) -> str:
        if f.bios_stub:
            t, n = f.bios_stub
            return symmod.bios_name(t, n)
        return f"fn_{f.addr:08X}"

    # ------------------------------------------------------------------
    def _trace(self, entry: int, entries: set[int]) -> Function | None:
        f = Function(entry)
        work = [entry]
        seen = set()
        while work:
            a = work.pop()
            while True:
                if a in seen:
                    break
                i = self.insn(a)
                if i is None or i.kind == K_INVALID:
                    if a == entry:
                        return None
                    self.warnings.append(f"{entry:08X}: invalid instruction at {a:08X}")
                    break
                seen.add(a)
                f.insns[a] = i
                if i.kind == mips.K_BREAK:
                    break
                if i.has_delay_slot:
                    ds = self.insn(a + 4)
                    if ds is not None:
                        f.insns[a + 4] = ds
                        seen.add(a + 4)
                    if i.kind == K_BRANCH:
                        if i.link:   # bltzal/bgezal: call
                            f.calls.add(i.target)
                            a += 8
                            continue
                        f.labels.add(i.target)
                        work.append(i.target)
                        if i.mnem == "beq" and i.rs == i.rt:   # unconditional "b"
                            break
                        a += 8
                        f.labels.add(a)
                        continue
                    if i.kind == K_JUMP:
                        if i.link:
                            f.calls.add(i.target)
                            f.call_sites[a] = i.target
                            a += 8
                            f.labels.add(a)
                            continue
                        # plain j: tail call or intra-function jump
                        if i.target in entries and i.target != entry:
                            f.tailcalls.add(i.target)
                        else:
                            f.labels.add(i.target)
                            work.append(i.target)
                        break
                    if i.kind == K_JUMPR:
                        if i.link:     # jalr: indirect call
                            a += 8
                            f.labels.add(a)
                            continue
                        if i.rs == 31:
                            break      # return
                        jt = self._jump_table(f, a)
                        if jt:
                            f.jumptables[a] = jt
                            for t in jt.targets:
                                f.labels.add(t)
                                work.append(t)
                        else:
                            f.indirect_jumps.add(a)
                        break
                a += 4
        # BIOS call stub: addiu t2,zero,0xA0/B0/C0 ; jr t2 ; addiu t1,zero,n
        f.bios_stub = self._bios_stub(entry)
        f.end = max(f.insns) + 4 if f.insns else entry
        return f

    def _is_setjmp_like(self, f: Function) -> bool:
        """A leaf that saves ra, sp and the callee-saved registers into the
        buffer passed in a0 (Psy-Q's own setjmp used by its interrupt code)."""
        stored = set()
        for a in sorted(f.insns)[:24]:
            i = f.insns[a]
            if i.mnem == "sw" and i.rs == 4:
                stored.add(i.rt)
            if i.mnem == "jr" and i.rs == 31:
                break
            if i.kind in (K_JUMP, K_BRANCH) or (i.mnem == "addiu" and i.rt == 29):
                return False
        return {31, 29, 30, 16, 17, 18, 19, 20, 21, 22, 23}.issubset(stored)

    def _bios_stub(self, a: int):
        i0, i1, i2 = self.insn(a), self.insn(a + 4), self.insn(a + 8)
        if not (i0 and i1 and i2):
            return None
        if i0.mnem == "addiu" and i0.rs == 0 and i0.rt == 10 and i0.imm in BIOS_TABLES \
                and i1.mnem == "jr" and i1.rs == 10 \
                and i2.mnem == "addiu" and i2.rs == 0 and i2.rt == 9:
            return (i0.imm, i2.imm)
        return None

    def _jump_table(self, f: Function, jr_addr: int) -> JumpTable | None:
        """Recognise the GCC switch pattern:
              sltiu  t, idx, N ; beqz t, default ; sll idx4, idx, 2
              lui    at, %hi(table) ; addu at, at, idx4 ; lw reg, %lo(table)(at) ; jr reg
        """
        jr = self.insn(jr_addr)
        d = self._find_def(jr.rs, jr_addr)
        if d is None or d[1].mnem != "lw":
            return None
        lw_addr, lwi = d
        base = self._const_part(lwi.rs, lw_addr, 6)
        if base is None:
            return None
        table = (base + lwi.imm) & 0xFFFFFFFF
        if not self.exe.contains(table):
            return None
        # bound from a preceding sltiu
        n = None
        for back in range(1, 24):
            i = self.insn(jr_addr - 4 * back)
            if i is None:
                break
            if i.mnem == "sltiu":
                n = i.imm & 0xFFFF if i.imm >= 0 else (i.imm & 0xFFFFFFFF)
                break
        targets = []
        limit = n if n is not None and 0 < n < 4096 else 512
        for k in range(limit):
            ta = table + 4 * k
            if not self.exe.contains(ta):
                break
            t = self.exe.word(ta)
            if not self.is_code_addr(t):
                if n is None:
                    break
                self.warnings.append(f"jump table {table:08X} entry {k} -> {t:08X} not code")
                continue
            if n is None and (t < f.addr or t > f.addr + 0x10000):
                break
            targets.append(t)
        if not targets:
            return None
        return JumpTable(jr_addr, table, targets)

    def _find_def(self, reg: int, before: int, window: int = 24):
        """Last instruction (in straight-line address order) before `before`
        that writes `reg`."""
        for back in range(1, window):
            a = before - 4 * back
            i = self.insn(a)
            if i is None:
                return None
            if mips.writes_reg(i) == reg:
                return a, i
        return None

    def _const_part(self, reg: int, before: int, depth: int) -> int | None:
        """Constant contribution of `reg` at `before` when it is built from
        lui/addiu/ori and added to a variable index (addu)."""
        if depth <= 0:
            return None
        d = self._find_def(reg, before)
        if d is None:
            return None
        a, i = d
        if i.mnem == "lui":
            return (i.imm << 16) & 0xFFFFFFFF
        if i.mnem in ("addiu", "ori"):
            c = self._const_part(i.rs, a, depth - 1)
            if c is None:
                return None
            return (c + i.imm) & 0xFFFFFFFF if i.mnem == "addiu" else c | i.imm
        if i.mnem == "addu":
            for r in (i.rs, i.rt):
                c = self._const_part(r, a, depth - 1)
                if c is not None:
                    return c
        return None

    # ------------------------------------------------------------------
    def _pointer_candidates(self):
        exe = self.exe
        text = exe.text
        cands = set()
        covered = set()
        for f in self.functions.values():
            covered.update(f.insns)
            for jt in f.jumptables.values():
                covered.update(range(jt.table_addr, jt.table_addr + 4 * len(jt.targets), 4))
        # aligned data words that point into the image
        for off in range(0, len(text) - 3, 4):
            a = exe.t_addr + off
            if a in covered:
                continue
            w = struct.unpack_from("<I", text, off)[0]
            if exe.contains(w) and not (w & 3):
                cands.add(w)
        # lui/addiu (or ori) pairs inside discovered code
        for f in self.functions.values():
            items = sorted(f.insns.items())
            for idx, (a, i) in enumerate(items):
                if i.mnem != "lui":
                    continue
                for a2, j in items[idx + 1: idx + 8]:
                    if j.mnem in ("addiu", "ori") and j.rs == i.rt:
                        v = ((i.imm << 16) + (j.imm if j.mnem == "addiu" else j.imm)) & 0xFFFFFFFF
                        if exe.contains(v) and not (v & 3):
                            cands.add(v)
                        break
        return sorted(cands)

    def _plausible_entry(self, a: int) -> bool:
        """Heuristic: the address must start with a typical prologue or be a
        short leaf ending in jr ra, decoding cleanly all the way."""
        covered = any(a in f.insns for f in self.functions.values())
        if covered:
            return False
        i = self.insn(a)
        if i is None:
            return False
        # previous instruction should end something (jr ra delay slot, or j)
        prev2 = self.insn(a - 8)
        prev_ok = prev2 is not None and (prev2.mnem in ("jr", "j") or prev2.kind == K_BRANCH)
        prologue = i.mnem == "addiu" and i.rs == 29 and i.rt == 29 and i.imm < 0
        if not (prologue or prev_ok):
            return False
        # decode straight-line until jr ra; reject on invalid / implausible
        for k in range(0, 4096):
            j = self.insn(a + 4 * k)
            if j is None or j.kind == K_INVALID:
                return False
            if j.mnem == "jr" and j.rs == 31:
                return True
            if j.kind == mips.K_COP0 and not prologue:
                return False
        return False

    # ------------------------------------------------------------------
    def coverage(self) -> tuple[int, int]:
        covered = set()
        for f in self.functions.values():
            covered.update(f.insns)
        return len(covered) * 4, self.exe.t_size

    def listing(self) -> str:
        names = {a: f.name for a, f in self.functions.items()}
        out = []
        for a in sorted(self.functions):
            f = self.functions[a]
            out.append("")
            out.append(f"; ---------------- {f.name} ({f.addr:08X}, {len(f.insns)} insns)")
            if f.bios_stub:
                out.append(f"; BIOS {f.bios_stub[0]:02X}:{f.bios_stub[1]:02X}")
            lab = {t: f"L_{t:08X}" for t in f.labels}
            lab.update(names)
            for ia in sorted(f.insns):
                i = f.insns[ia]
                if ia in f.labels:
                    out.append(f"L_{ia:08X}:")
                txt = i.text(lab)
                cmt = ""
                if i.kind == K_JUMP and i.target in names:
                    cmt = "  ; " + names[i.target]
                out.append(f"  {ia:08X}: {i.word:08X}  {txt}{cmt}")
        return "\n".join(out)


def load_program(path: Path, syms_dir: Path | None = None) -> Program:
    exe = load_exe(path.read_bytes(), path.name)
    syms = None
    if syms_dir:
        sp = syms_dir / (path.name.replace(".", "_") + ".toml")
        if sp.exists():
            syms = symmod.load(sp)
    p = Program(exe, syms)
    p.analyze()
    return p


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("exe", nargs="+")
    ap.add_argument("--symbols", default=str(Path(__file__).resolve().parent.parent / "symbols"))
    ap.add_argument("--listing", help="directory to write listings to")
    args = ap.parse_args()
    for e in args.exe:
        p = load_program(Path(e), Path(args.symbols))
        cov, total = p.coverage()
        stubs = sum(1 for f in p.functions.values() if f.bios_stub)
        jts = sum(len(f.jumptables) for f in p.functions.values())
        ind = sum(len(f.indirect_jumps) for f in p.functions.values())
        print(f"{p.exe.name}: {len(p.functions)} functions, {stubs} BIOS stubs, {jts} jump tables, "
              f"{ind} unresolved jr, code {cov}/{total} bytes ({100*cov/total:.1f}%), "
              f"{len(p.warnings)} warnings")
        if args.listing:
            d = Path(args.listing)
            d.mkdir(parents=True, exist_ok=True)
            (d / (p.exe.name + ".lst")).write_text(p.listing())
            (d / (p.exe.name + ".warn")).write_text("\n".join(p.warnings))


if __name__ == "__main__":
    main()
