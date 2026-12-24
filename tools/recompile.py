#!/usr/bin/env python3
"""Static recompiler: PS-X EXE (MIPS R3000A) -> C++20.

For every function found by analyze.py one C++ function is emitted:

    void f_80012345(psx::Cpu& c);

Translation rules (see docs/RECOMPILER.md for the full description):
  * all guest registers live in c.r[], HI/LO in c.hi/c.lo - there is no
    register caching, so the guest state is exact at every point;
  * branch/jump delay slots are executed after the branch condition / target
    is evaluated and before control is transferred, as on the R3000A;
  * jal -> direct native call, jr ra -> return;
  * recovered jump tables -> switch with gotos;
  * every other indirect transfer goes through psx::dispatch_call /
    psx::dispatch_jump (BIOS vectors, other programs, interpreter fallback);
  * each basic block adds its instruction count to c.cycles; targets of
    backward branches (loop heads) poll the event scheduler (interrupts,
    hardware timing), so busy-wait loops see time pass.

The generated code contains a translation of the original program and is
therefore never committed (see .gitignore: generated/).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mips  # noqa: E402
from mips import (K_ALU, K_LOAD, K_STORE, K_BRANCH, K_JUMP, K_JUMPR, K_SYSCALL,  # noqa: E402
                  K_BREAK, K_COP0, K_COP2, K_INVALID)
from analyze import Program, Function, load_program  # noqa: E402

RN = mips.REG_NAMES

# Extra cycles charged for a load by the simple model (interpreter and
# --simple-timing). See docs/TIMING.md.
LOAD_PENALTY = 3

# Load timing of the reference model (Mednafen's R3000A core): a main RAM
# load stalls 3 (bus) + 2 (load pipeline) cycles, plus 2 when the previous
# instruction did not commit a load; up to that latency is absorbed again by
# the instructions following the load delay slot until one of them touches
# the loaded register. MULT/DIV results stall MFHI/MFLO.
RAM_LOAD_LATENCY = 5
MULT_LATENCY = 7      # operands < 2^11 (Mednafen: 7/10/14 depending on rs)
DIV_LATENCY = 37
_DUMMY = 34           # "no load pending" slot (Mednafen's LDWhich 0x22)


def block_cycles(insns: list) -> int:
    """Cycles of a straight-line instruction sequence under the reference
    model, starting from an idle pipeline (no pending load or absorption)."""
    ra = [0] * 35          # absorbable cycles per register
    raw = 0                # register whose absorption is being consumed
    ld_which = _DUMMY
    ld_absorb = 0
    fudge = _DUMMY
    t = 0
    muldiv_done = -1
    for i in insns:
        # instruction fetch / issue
        if ra[raw]:
            ra[raw] -= 1
        else:
            t += 1
        m = i.mnem
        is_load = i.kind == K_LOAD
        # operand dependencies cancel pending absorption
        keep0 = ra[0]
        for r in mips.reads_regs(i):
            ra[r] = 0
        if not is_load:
            w = mips.writes_reg(i)
            if w is not None:
                ra[w] = 0
        ra[0] = keep0
        if is_load and m != "lwc2" and ld_which == i.rt:
            ld_which = 0
        # commit the previous instruction's load
        ra[ld_which] = ld_absorb
        fudge = ld_which
        raw |= ld_which & 0x1F
        ld_which = _DUMMY
        if is_load:
            ld_which = _DUMMY if m == "lwc2" else i.rt
            ra[raw] = 0
            raw = 0
            if (fudge >> 4) & 2:
                t += 2
            lat = RAM_LOAD_LATENCY - (1 if m == "lwc2" else 0)
            t += lat
            ld_absorb = lat
        elif m in ("mult", "multu"):
            muldiv_done = t + MULT_LATENCY
        elif m in ("div", "divu"):
            muldiv_done = t + DIV_LATENCY
        elif m in ("mfhi", "mflo") and t < muldiv_done:
            if t == muldiv_done - 1:
                muldiv_done -= 1
            else:
                while t < muldiv_done:
                    if ra[raw]:
                        ra[raw] -= 1
                    t += 1
    return t


def R(n: int) -> str:
    return "0u" if n == 0 else f"c.r[{n}]"


def S(n: int) -> str:
    return "0" if n == 0 else f"(int32_t)c.r[{n}]"


def hx(v: int) -> str:
    return f"0x{v & 0xFFFFFFFF:08X}u"


def simple_cycles(insns: list) -> int:
    return sum(1 + (LOAD_PENALTY if i.kind == K_LOAD else 0) for i in insns)


class Emitter:
    def __init__(self, prog: Program, module: str, simple_timing: bool = False):
        self.cost = simple_cycles if simple_timing else block_cycles
        self.p = prog
        self.module = module
        self.hazards: list[str] = []
        self.entries = set(prog.functions)

    # ---------------------------------------------------------------- ops
    def assign(self, rd: int, expr: str) -> str:
        if rd == 0:
            return ""
        return f"c.r[{rd}] = {expr};"

    def addr(self, i: mips.Insn) -> str:
        if i.imm == 0:
            return R(i.rs)
        return f"{R(i.rs)} + {hx(i.imm)}"

    def simple(self, i: mips.Insn) -> str:
        """Translate a non-control-flow instruction."""
        m = i.mnem
        if i.word == 0:
            return ""
        rs, rt, rd, sa = i.rs, i.rt, i.rd, i.sa
        if i.kind == K_ALU:
            if m == "sll":
                return self.assign(rd, f"{R(rt)} << {sa}")
            if m == "srl":
                return self.assign(rd, f"{R(rt)} >> {sa}")
            if m == "sra":
                return self.assign(rd, f"(uint32_t)({S(rt)} >> {sa})")
            if m == "sllv":
                return self.assign(rd, f"{R(rt)} << ({R(rs)} & 31)")
            if m == "srlv":
                return self.assign(rd, f"{R(rt)} >> ({R(rs)} & 31)")
            if m == "srav":
                return self.assign(rd, f"(uint32_t)({S(rt)} >> ({R(rs)} & 31))")
            if m == "mfhi":
                return self.assign(rd, "c.hi")
            if m == "mflo":
                return self.assign(rd, "c.lo")
            if m == "mthi":
                return f"c.hi = {R(rs)};"
            if m == "mtlo":
                return f"c.lo = {R(rs)};"
            if m == "mult":
                return f"psx::op_mult(c, {R(rs)}, {R(rt)});"
            if m == "multu":
                return f"psx::op_multu(c, {R(rs)}, {R(rt)});"
            if m == "div":
                return f"psx::op_div(c, {R(rs)}, {R(rt)});"
            if m == "divu":
                return f"psx::op_divu(c, {R(rs)}, {R(rt)});"
            if m in ("add", "addu"):
                return self.assign(rd, f"{R(rs)} + {R(rt)}")
            if m in ("sub", "subu"):
                return self.assign(rd, f"{R(rs)} - {R(rt)}")
            if m == "and":
                return self.assign(rd, f"{R(rs)} & {R(rt)}")
            if m == "or":
                return self.assign(rd, f"{R(rs)} | {R(rt)}")
            if m == "xor":
                return self.assign(rd, f"{R(rs)} ^ {R(rt)}")
            if m == "nor":
                return self.assign(rd, f"~({R(rs)} | {R(rt)})")
            if m == "slt":
                return self.assign(rd, f"({S(rs)} < {S(rt)}) ? 1u : 0u")
            if m == "sltu":
                return self.assign(rd, f"({R(rs)} < {R(rt)}) ? 1u : 0u")
            if m in ("addi", "addiu"):
                return self.assign(rt, f"{R(rs)} + {hx(i.imm)}")
            if m == "slti":
                return self.assign(rt, f"({S(rs)} < {i.imm}) ? 1u : 0u")
            if m == "sltiu":
                return self.assign(rt, f"({R(rs)} < {hx(i.imm)}) ? 1u : 0u")
            if m == "andi":
                return self.assign(rt, f"{R(rs)} & {hx(i.imm)}")
            if m == "ori":
                return self.assign(rt, f"{R(rs)} | {hx(i.imm)}")
            if m == "xori":
                return self.assign(rt, f"{R(rs)} ^ {hx(i.imm)}")
            if m == "lui":
                return self.assign(rt, hx(i.imm << 16))
        if i.kind == K_LOAD:
            a = self.addr(i)
            fn = {"lb": "psx::ld8s", "lbu": "psx::ld8", "lh": "psx::ld16s", "lhu": "psx::ld16",
                  "lw": "psx::ld32"}.get(m)
            if fn:
                if rt == 0:
                    return f"(void){fn}(c, {a});"
                return f"c.r[{rt}] = {fn}(c, {a});"
            if m == "lwl":
                return f"psx::op_lwl(c, {rt}, {a});"
            if m == "lwr":
                return f"psx::op_lwr(c, {rt}, {a});"
            if m == "lwc2":
                return f"c.gte.write_data({rt}, psx::ld32(c, {a}));"
        if i.kind == K_STORE:
            a = self.addr(i)
            fn = {"sb": "psx::st8", "sh": "psx::st16", "sw": "psx::st32"}.get(m)
            if fn:
                return f"{fn}(c, {a}, {R(rt)});"
            if m == "swl":
                return f"psx::op_swl(c, {a}, {R(rt)});"
            if m == "swr":
                return f"psx::op_swr(c, {a}, {R(rt)});"
            if m == "swc2":
                return f"psx::st32(c, {a}, c.gte.read_data({rt}));"
        if i.kind == K_COP0:
            if m == "mfc0":
                return self.assign(rt, f"c.mfc0({rd})") or f"(void)c.mfc0({rd});"
            if m == "mtc0":
                return f"c.mtc0({rd}, {R(rt)});"
            if m == "rfe":
                return "c.rfe();"
        if i.kind == K_COP2:
            if m == "mfc2":
                return self.assign(rt, f"c.gte.read_data({rd})")
            if m == "cfc2":
                return self.assign(rt, f"c.gte.read_ctrl({rd})")
            if m == "mtc2":
                return f"c.gte.write_data({rd}, {R(rt)});"
            if m == "ctc2":
                return f"c.gte.write_ctrl({rd}, {R(rt)});"
            return f"c.gte.command(0x{i.imm:07X}u);"
        if i.kind == K_SYSCALL:
            return f"psx::op_syscall(c, {hx(i.addr)});"
        if i.kind == K_BREAK:
            return f"psx::op_break(c, {hx(i.addr)}, 0x{i.imm:X}u);"
        return f"psx::op_invalid(c, {hx(i.addr)}, {hx(i.word)});"

    def cond(self, i: mips.Insn) -> str:
        m = i.mnem
        if m == "beq":
            return f"{R(i.rs)} == {R(i.rt)}"
        if m == "bne":
            return f"{R(i.rs)} != {R(i.rt)}"
        if m == "blez":
            return f"{S(i.rs)} <= 0"
        if m == "bgtz":
            return f"{S(i.rs)} > 0"
        if m in ("bltz", "bltzal"):
            return f"{S(i.rs)} < 0"
        if m in ("bgez", "bgezal"):
            return f"{S(i.rs)} >= 0"
        raise ValueError(m)

    # ------------------------------------------------------------ helpers
    def call_expr(self, target: int) -> str:
        if target in self.entries:
            return f"f_{target:08X}(c);"
        return f"psx::dispatch_call(c, {hx(target)});"

    def check_load_hazard(self, f: Function, a: int, i: mips.Insn):
        if i.kind != K_LOAD or i.mnem in ("lwl", "lwr", "lwc2") or i.rt == 0:
            return
        n = f.insns.get(a + 4)
        if n is None or (a + 4) in f.labels:
            return
        if i.rt in mips.reads_regs(n):
            self.hazards.append(f"{a:08X}: load delay hazard ({i.text()} ; {n.text()})")

    # ------------------------------------------------------------ function
    def function(self, f: Function) -> str:
        out = []
        emit = out.append
        addrs = sorted(f.insns)
        # basic block leaders: labels, entry, instructions after control flow
        leaders = set(f.labels) | {f.addr}
        backward_targets = set()
        for a in addrs:
            i = f.insns[a]
            if i.kind in (K_BRANCH, K_JUMP) and not i.link and i.target <= a and i.target in f.insns:
                backward_targets.add(i.target)
            if i.kind == K_JUMPR and a in f.jumptables:
                for t in f.jumptables[a].targets:
                    if t <= a:
                        backward_targets.add(t)
        # the entry may be a loop head too (self-recursive tail jumps etc.)
        emit(f"// {f.name} ({len(f.insns)} instructions)")
        emit(f"void f_{f.addr:08X}(psx::Cpu& c) {{")
        # compute block sizes for cycle accounting
        delay_slots = set()
        for a in addrs:
            if f.insns[a].has_delay_slot:
                delay_slots.add(a + 4)
        block_insns = {}
        cur = None
        for a in addrs:
            is_ds = a in delay_slots
            if cur is None or (not is_ds and (a in leaders or (a - 4) not in f.insns)):
                cur = a
                block_insns[cur] = []
            block_insns[cur].append(f.insns[a])
            if is_ds:
                cur = None   # the instruction after a delay slot starts a new block
        block_len = {a: self.cost(ins) for a, ins in block_insns.items()}
        prev_fallthrough = False
        k = 0
        n = len(addrs)
        emitted_label_for = set()
        while k < n:
            a = addrs[k]
            i = f.insns[a]
            # gap in the function: previous code did not fall through
            if k > 0 and addrs[k - 1] != a - 4:
                prev_fallthrough = False
            if a in leaders or a in block_len:
                if a in f.labels or a == f.addr:
                    emit(f"L_{a:08X}:;")
                    emitted_label_for.add(a)
                if a in backward_targets:
                    emit("  PSX_CHECK_EVENTS(c);")
                if a in block_len:
                    emit(f"  PSX_BLOCK(c, {hx(a)}, {block_len[a]}, {len(block_insns[a])});")
            self.check_load_hazard(f, a, i)
            txt = i.text()
            if i.has_delay_slot:
                ds = f.insns.get(a + 4)
                ds_code = self.simple(ds) if ds is not None else ""
                if ds is not None and ds.has_delay_slot:
                    self.hazards.append(f"{a:08X}: branch in delay slot")
                ds_txt = ds.text() if ds else "?"
                emit(f"  // {a:08X}: {txt}  [{ds_txt}]")
                code, falls = self.control(f, a, i, ds_code)
                for line in code:
                    emit("  " + line)
                # if the delay slot is itself a branch target, emit it standalone
                k += 2 if ds is not None else 1
                if ds is not None and (a + 4) in f.labels:
                    if falls:
                        emit(f"  goto L_{a + 8:08X};")
                        f.labels.add(a + 8)
                    emit(f"L_{a + 4:08X}:;")
                    emit(f"  PSX_BLOCK(c, {hx(a + 4)}, {self.cost([ds])}, 1);")
                    emit(f"  {ds_code}  // {ds_txt}")
                    if (a + 8) not in f.insns:
                        emit(f"  psx::dispatch_jump(c, {hx(a + 8)}); return;")
                continue
            code = self.simple(i)
            emit(f"  {code}  // {a:08X}: {txt}" if code else f"  // {a:08X}: {txt}")
            if i.kind == K_BREAK:
                emit("  return;")
            elif i.kind == K_INVALID:
                emit("  return;")
            elif (a + 4) not in f.insns and k + 1 >= n:
                # ran off the end of the discovered code
                emit(f"  psx::dispatch_jump(c, {hx(a + 4)}); return;")
            elif (a + 4) not in f.insns:
                emit(f"  psx::dispatch_jump(c, {hx(a + 4)}); return;")
            k += 1
        emit("}")
        # make sure every referenced label exists (labels referenced via goto
        # after a delay-slot-label split)
        body = "\n".join(out)
        for lab in sorted(f.labels):
            if f"L_{lab:08X}:" not in body and f"goto L_{lab:08X};" in body:
                # label targets an address we did not emit separately; fall back
                body = body.replace(f"goto L_{lab:08X};",
                                    f"{{ psx::dispatch_jump(c, {hx(lab)}); return; }}")
        return body

    def control(self, f: Function, a: int, i: mips.Insn, ds: str):
        """Return (lines, falls_through) for a control-flow instruction
        whose delay slot translation is `ds`."""
        m = i.mnem
        ret = a + 8
        if i.kind == K_BRANCH:
            if i.link:
                lines = [f"{{ const bool t = {self.cond(i)}; c.r[31] = {hx(ret)}; {ds}",
                         f"  if (t) {{ {self.call_expr(i.target)} }} }}"]
                return lines, True
            if m == "beq" and i.rs == i.rt:
                return [f"{ds}", f"goto L_{i.target:08X};"], False
            return [f"{{ const bool t = {self.cond(i)}; {ds}",
                    f"  if (t) goto L_{i.target:08X}; }}"], True
        if i.kind == K_JUMP:
            if i.link:
                return [f"c.r[31] = {hx(ret)}; {ds}", self.call_expr(i.target)], True
            if i.target in f.tailcalls or (i.target in self.entries and i.target not in f.insns):
                return [f"{ds}", f"{self.call_expr(i.target)} return;"], False
            if i.target in f.insns:
                return [f"{ds}", f"goto L_{i.target:08X};"], False
            return [f"{ds}", f"psx::dispatch_jump(c, {hx(i.target)}); return;"], False
        if i.kind == K_JUMPR:
            if i.link:
                rd = i.rd
                lines = [f"{{ const uint32_t tgt = {R(i.rs)};"]
                if rd != 0:
                    lines.append(f"  c.r[{rd}] = {hx(ret)};")
                lines += [f"  {ds}", "  psx::dispatch_call(c, tgt); }"]
                return lines, True
            if i.rs == 31:
                return [f"{{ const uint32_t tgt = c.r[31]; {ds}",
                        "  PSX_RETURN(c, tgt); }"], False
            if a in f.jumptables:
                jt = f.jumptables[a]
                lines = [f"{{ const uint32_t tgt = {R(i.rs)}; {ds}", "  switch (tgt) {"]
                for t in sorted(set(jt.targets)):
                    lines.append(f"    case {hx(t)}: goto L_{t:08X};")
                lines += ["    default: psx::dispatch_jump(c, tgt); return;", "  } }"]
                return lines, False
            return [f"{{ const uint32_t tgt = {R(i.rs)}; {ds}",
                    "  psx::dispatch_jump(c, tgt); return; }"], False
        raise ValueError(m)


def generate(prog: Program, module: str, outdir: Path, per_file: int = 250):
    outdir.mkdir(parents=True, exist_ok=True)
    em = Emitter(prog, module, simple_timing=os.environ.get("BB_SIMPLE_TIMING") == "1")
    funcs = [prog.functions[a] for a in sorted(prog.functions)]
    ns = f"gen_{module}"
    # header with prototypes
    hdr = [
        "// Generated by tools/recompile.py - do not edit.",
        f"// Source: {prog.exe.name} sha1={prog.exe.sha1}",
        "#pragma once",
        '#include "recomp/generated_api.h"',
        f"namespace {ns} {{",
    ]
    for f in funcs:
        hdr.append(f"void f_{f.addr:08X}(psx::Cpu& c);")
    hdr.append("}")
    (outdir / f"{module}.h").write_text("\n".join(hdr) + "\n")
    files = []
    for chunk in range(0, len(funcs), per_file):
        part = funcs[chunk:chunk + per_file]
        src = [
            "// Generated by tools/recompile.py - do not edit.",
            f'#include "{module}.h"',
            "#pragma GCC diagnostic ignored \"-Wunused-label\"",
            "#pragma GCC diagnostic ignored \"-Wunused-variable\"",
            f"namespace {ns} {{",
            "using psx::Cpu;",
        ]
        for f in part:
            src.append(em.function(f))
            src.append("")
        src.append("}")
        name = f"{module}_{chunk // per_file:03d}.cpp"
        (outdir / name).write_text("\n".join(src) + "\n")
        files.append(name)
    # module descriptor: dispatch table + identity
    exe = prog.exe
    desc = [
        "// Generated by tools/recompile.py - do not edit.",
        f'#include "{module}.h"',
        '#include "recomp/module.h"',
        f"namespace {ns} {{",
        "static const psx::FunctionEntry kFunctions[] = {",
    ]
    for f in funcs:
        first = exe.word(f.addr)
        # signature over the contiguous instruction words at the entry
        n = 0
        while n < 8 and (f.addr + 4 * n) in f.insns:
            n += 1
        h = 0x811C9DC5
        for k in range(n):
            w = exe.word(f.addr + 4 * k)
            for b in w.to_bytes(4, "little"):
                h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
        desc.append(f'  {{ {hx(f.addr)}, {hx(first)}, {hx(h)}, {n}u, &f_{f.addr:08X}, "{f.name}" }},')
    desc += [
        "};",
        "}",
        f"const psx::Module& module_{module}() {{",
        "  static const psx::Module m{",
        f'    "{module}", "{exe.name}", "{exe.sha1}",',
        f"    {hx(exe.t_addr)}, {hx(exe.t_size)}, {hx(exe.pc0)},",
        f"    {ns}::kFunctions, sizeof({ns}::kFunctions) / sizeof({ns}::kFunctions[0])",
        "  };",
        "  return m;",
        "}",
    ]
    (outdir / f"{module}_module.cpp").write_text("\n".join(desc) + "\n")
    files.append(f"{module}_module.cpp")
    (outdir / f"{module}.hazards.txt").write_text("\n".join(em.hazards) + "\n")
    return files, em


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("--module", required=True, help="module identifier, e.g. BUBBLE")
    ap.add_argument("--out", required=True)
    ap.add_argument("--symbols", default=str(Path(__file__).resolve().parent.parent / "symbols"))
    args = ap.parse_args()
    prog = load_program(Path(args.exe), Path(args.symbols))
    files, em = generate(prog, args.module, Path(args.out))
    print(f"{args.module}: {len(prog.functions)} functions -> {len(files)} files, "
          f"{len(em.hazards)} hazards")


if __name__ == "__main__":
    main()
