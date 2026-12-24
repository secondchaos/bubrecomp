"""MIPS R3000A (MIPS I + PlayStation COP0/GTE) instruction decoder.

Shared by the disassembler, the analysis tools and the static recompiler.
Decoding is table-free and explicit so that every instruction form the
recompiler has to translate is visible in one place.
"""
from __future__ import annotations

from dataclasses import dataclass

REG_NAMES = [
    "zero", "at", "v0", "v1", "a0", "a1", "a2", "a3",
    "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
    "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
    "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra",
]

GTE_OPS = {
    0x01: "RTPS", 0x06: "NCLIP", 0x0C: "OP", 0x10: "DPCS", 0x11: "INTPL",
    0x12: "MVMVA", 0x13: "NCDS", 0x14: "CDP", 0x16: "NCDT", 0x1B: "NCCS",
    0x1C: "CC", 0x1E: "NCS", 0x20: "NCT", 0x28: "SQR", 0x29: "DCPL",
    0x2A: "DPCT", 0x2D: "AVSZ3", 0x2E: "AVSZ4", 0x30: "RTPT", 0x3D: "GPF",
    0x3E: "GPL", 0x3F: "NCCT",
}

# kinds
K_ALU = "alu"          # register/immediate arithmetic, no control flow
K_LOAD = "load"
K_STORE = "store"
K_BRANCH = "branch"    # conditional, PC-relative, has delay slot
K_JUMP = "jump"        # j / jal (absolute), has delay slot
K_JUMPR = "jumpr"      # jr / jalr, has delay slot
K_SYSCALL = "syscall"
K_BREAK = "break"
K_COP0 = "cop0"
K_COP2 = "cop2"
K_INVALID = "invalid"


@dataclass(slots=True)
class Insn:
    addr: int
    word: int
    mnem: str
    kind: str
    rs: int = 0
    rt: int = 0
    rd: int = 0
    sa: int = 0
    imm: int = 0          # sign- or zero-extended as appropriate for the op
    target: int = 0       # branch / jump target address
    link: bool = False    # writes a return address (jal, jalr, bltzal, bgezal)
    funct: int = 0

    @property
    def has_delay_slot(self) -> bool:
        return self.kind in (K_BRANCH, K_JUMP, K_JUMPR)

    def text(self, labels: dict | None = None) -> str:
        return disasm(self, labels)


def _sx16(v: int) -> int:
    return v - 0x10000 if v & 0x8000 else v


def decode(word: int, addr: int) -> Insn:
    op = word >> 26
    rs = (word >> 21) & 31
    rt = (word >> 16) & 31
    rd = (word >> 11) & 31
    sa = (word >> 6) & 31
    funct = word & 63
    imm16 = word & 0xFFFF
    simm = _sx16(imm16)
    I = lambda m, k, **kw: Insn(addr, word, m, k, rs=rs, rt=rt, rd=rd, sa=sa, funct=funct, **kw)

    if op == 0x00:
        tbl = {
            0x00: "sll", 0x02: "srl", 0x03: "sra", 0x04: "sllv", 0x06: "srlv", 0x07: "srav",
            0x08: "jr", 0x09: "jalr", 0x0C: "syscall", 0x0D: "break",
            0x10: "mfhi", 0x11: "mthi", 0x12: "mflo", 0x13: "mtlo",
            0x18: "mult", 0x19: "multu", 0x1A: "div", 0x1B: "divu",
            0x20: "add", 0x21: "addu", 0x22: "sub", 0x23: "subu",
            0x24: "and", 0x25: "or", 0x26: "xor", 0x27: "nor",
            0x2A: "slt", 0x2B: "sltu",
        }
        m = tbl.get(funct)
        if m is None:
            return I("invalid", K_INVALID)
        if m == "jr":
            return I(m, K_JUMPR)
        if m == "jalr":
            return I(m, K_JUMPR, link=True)
        if m == "syscall":
            return I(m, K_SYSCALL, imm=(word >> 6) & 0xFFFFF)
        if m == "break":
            return I(m, K_BREAK, imm=(word >> 6) & 0xFFFFF)
        return I(m, K_ALU)
    if op == 0x01:
        # REGIMM. The R3000A decodes only bits 16 (ge/lt) and 20 (link);
        # other rt values alias to bltz/bgez.
        ge = rt & 1
        link = (rt & 0x1E) == 0x10
        m = ("bgez" if ge else "bltz") + ("al" if link else "")
        return I(m, K_BRANCH, imm=simm, target=(addr + 4 + (simm << 2)) & 0xFFFFFFFF, link=link)
    if op in (0x02, 0x03):
        tgt = ((addr + 4) & 0xF0000000) | ((word & 0x3FFFFFF) << 2)
        return I("j" if op == 2 else "jal", K_JUMP, target=tgt, link=(op == 3))
    if 0x04 <= op <= 0x07:
        m = {4: "beq", 5: "bne", 6: "blez", 7: "bgtz"}[op]
        return I(m, K_BRANCH, imm=simm, target=(addr + 4 + (simm << 2)) & 0xFFFFFFFF)
    if 0x08 <= op <= 0x0F:
        m = {8: "addi", 9: "addiu", 10: "slti", 11: "sltiu", 12: "andi", 13: "ori", 14: "xori", 15: "lui"}[op]
        v = imm16 if op in (12, 13, 14, 15) else simm
        return I(m, K_ALU, imm=v)
    if op == 0x10:
        if rs == 0x00:
            return I("mfc0", K_COP0)
        if rs == 0x04:
            return I("mtc0", K_COP0)
        if rs == 0x10 and funct == 0x10:
            return I("rfe", K_COP0)
        return I("cop0?", K_INVALID)
    if op == 0x12:
        if rs & 0x10:
            m = GTE_OPS.get(funct, "GTE?%02x" % funct)
            return I(m, K_COP2, imm=word & 0x1FFFFFF)
        m = {0: "mfc2", 2: "cfc2", 4: "mtc2", 6: "ctc2"}.get(rs)
        if m is None:
            return I("cop2?", K_INVALID)
        return I(m, K_COP2)
    if op in (0x11, 0x13):
        return I("cop%d" % (op - 0x10), K_INVALID)
    loads = {0x20: "lb", 0x21: "lh", 0x22: "lwl", 0x23: "lw", 0x24: "lbu", 0x25: "lhu", 0x26: "lwr"}
    stores = {0x28: "sb", 0x29: "sh", 0x2A: "swl", 0x2B: "sw", 0x2E: "swr"}
    if op in loads:
        return I(loads[op], K_LOAD, imm=simm)
    if op in stores:
        return I(stores[op], K_STORE, imm=simm)
    if op == 0x32:
        return I("lwc2", K_LOAD, imm=simm)
    if op == 0x3A:
        return I("swc2", K_STORE, imm=simm)
    return I("invalid", K_INVALID)


def decode_bytes(data: bytes, base: int, offset: int = 0) -> Insn:
    w = int.from_bytes(data[offset:offset + 4], "little")
    return decode(w, base + offset)


def disasm(i: Insn, labels: dict | None = None) -> str:
    r = REG_NAMES
    m = i.mnem

    def lab(a):
        if labels and a in labels:
            return labels[a]
        return "0x%08X" % a

    if i.kind == K_INVALID:
        return ".word 0x%08X" % i.word
    if i.word == 0:
        return "nop"
    if m in ("sll", "srl", "sra"):
        return f"{m} {r[i.rd]}, {r[i.rt]}, {i.sa}"
    if m in ("sllv", "srlv", "srav"):
        return f"{m} {r[i.rd]}, {r[i.rt]}, {r[i.rs]}"
    if m == "jr":
        return f"jr {r[i.rs]}"
    if m == "jalr":
        return f"jalr {r[i.rd]}, {r[i.rs]}" if i.rd != 31 else f"jalr {r[i.rs]}"
    if m in ("syscall", "break"):
        return f"{m} 0x{i.imm:X}"
    if m in ("mfhi", "mflo"):
        return f"{m} {r[i.rd]}"
    if m in ("mthi", "mtlo"):
        return f"{m} {r[i.rs]}"
    if m in ("mult", "multu", "div", "divu"):
        return f"{m} {r[i.rs]}, {r[i.rt]}"
    if i.kind == K_ALU and i.word >> 26 == 0:
        return f"{m} {r[i.rd]}, {r[i.rs]}, {r[i.rt]}"
    if m in ("bltz", "bgez", "bltzal", "bgezal", "blez", "bgtz"):
        return f"{m} {r[i.rs]}, {lab(i.target)}"
    if m in ("beq", "bne"):
        return f"{m} {r[i.rs]}, {r[i.rt]}, {lab(i.target)}"
    if m in ("j", "jal"):
        return f"{m} {lab(i.target)}"
    if m == "lui":
        return f"lui {r[i.rt]}, 0x{i.imm:04X}"
    if m in ("andi", "ori", "xori"):
        return f"{m} {r[i.rt]}, {r[i.rs]}, 0x{i.imm:04X}"
    if i.kind == K_ALU:
        return f"{m} {r[i.rt]}, {r[i.rs]}, {i.imm}"
    if m in ("lwc2", "swc2"):
        return f"{m} gte{i.rt}, {i.imm}({r[i.rs]})"
    if i.kind in (K_LOAD, K_STORE):
        return f"{m} {r[i.rt]}, {i.imm}({r[i.rs]})"
    if m in ("mfc0", "mtc0"):
        return f"{m} {r[i.rt]}, cop0r{i.rd}"
    if m == "rfe":
        return "rfe"
    if m in ("mfc2", "mtc2"):
        return f"{m} {r[i.rt]}, gte_d{i.rd}"
    if m in ("cfc2", "ctc2"):
        return f"{m} {r[i.rt]}, gte_c{i.rd}"
    if i.kind == K_COP2:
        return f"cop2 {m} (0x{i.imm:07X})"
    return m


def reads_regs(i: Insn) -> set[int]:
    """GPRs read by the instruction (used by data-flow analyses)."""
    m = i.mnem
    if i.kind == K_INVALID or i.word == 0:
        return set()
    if m in ("sll", "srl", "sra"):
        return {i.rt}
    if m in ("mfhi", "mflo", "j", "jal", "lui", "syscall", "break", "rfe", "mfc0", "mfc2", "cfc2"):
        return set()
    if m in ("jr", "jalr", "mthi", "mtlo", "bltz", "bgez", "bltzal", "bgezal", "blez", "bgtz"):
        return {i.rs}
    if i.kind == K_ALU and i.word >> 26 != 0:
        return {i.rs}
    if m in ("mtc0", "mtc2", "ctc2"):
        return {i.rt}
    if i.kind == K_COP2:
        return set()
    if i.kind == K_LOAD:
        return {i.rs, i.rt} if m in ("lwl", "lwr") else {i.rs}
    if i.kind == K_STORE:
        return {i.rs} if m == "swc2" else {i.rs, i.rt}
    return {i.rs, i.rt}


def writes_reg(i: Insn) -> int | None:
    """GPR written by the instruction, or None."""
    m = i.mnem
    if i.kind in (K_INVALID, K_STORE, K_BRANCH, K_SYSCALL, K_BREAK) and not i.link:
        return None
    if i.word == 0:
        return None
    if i.link:
        if m == "jalr":
            return i.rd
        return 31
    if m in ("jr", "j", "mthi", "mtlo", "mult", "multu", "div", "divu", "mtc0", "mtc2", "ctc2", "rfe", "lwc2"):
        return None
    if i.kind == K_COP2:
        return None
    if i.kind == K_ALU and i.word >> 26 == 0:
        return i.rd
    if m in ("mfc0", "mfc2", "cfc2"):
        return i.rt
    return i.rt
