"""PS-X EXE container parsing."""
from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass


@dataclass
class PsxExe:
    name: str
    raw: bytes
    pc0: int
    gp0: int
    t_addr: int
    t_size: int
    d_addr: int
    d_size: int
    b_addr: int
    b_size: int
    s_addr: int
    s_size: int
    region: str

    @property
    def text(self) -> bytes:
        return self.raw[0x800:0x800 + self.t_size]

    @property
    def end(self) -> int:
        return self.t_addr + self.t_size

    @property
    def sha1(self) -> str:
        return hashlib.sha1(self.raw).hexdigest()

    def contains(self, addr: int) -> bool:
        return self.t_addr <= addr < self.end

    def word(self, addr: int) -> int:
        o = addr - self.t_addr
        return struct.unpack_from("<I", self.text, o)[0]

    def half(self, addr: int) -> int:
        o = addr - self.t_addr
        return struct.unpack_from("<H", self.text, o)[0]

    def byte(self, addr: int) -> int:
        return self.text[addr - self.t_addr]


def load_exe(raw: bytes, name: str = "") -> PsxExe:
    if raw[:8] != b"PS-X EXE":
        raise ValueError(f"{name}: not a PS-X EXE")
    f = struct.unpack_from("<10I", raw, 0x10)
    region = raw[0x4C:0x800].split(b"\0")[0].decode("ascii", "replace")
    return PsxExe(name, raw, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], region)
