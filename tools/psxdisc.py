#!/usr/bin/env python3
"""PlayStation disc image reader (BIN/CUE, MODE2/2352 + CD-DA).

Reads the ISO9660 filesystem of the data track of a raw (2352 bytes per
sector) disc image, lists and extracts files, and gives access to raw
sectors (needed for XA/STR streams, which use Mode 2 Form 2 sectors) and to
CD audio tracks.

Only reads the image; never writes to it.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

RAW_SECTOR = 2352
SYNC = bytes([0x00] + [0xFF] * 10 + [0x00])


@dataclass
class Track:
    number: int
    mode: str            # 'MODE2/2352' or 'AUDIO'
    path: Path
    pregap_frames: int = 0   # INDEX 00 -> INDEX 01 inside the file
    index1_frames: int = 0   # INDEX 01 position inside the file (frames)

    @property
    def sectors(self) -> int:
        return self.path.stat().st_size // RAW_SECTOR


@dataclass
class DirEntry:
    name: str
    lba: int
    size: int
    is_dir: bool
    xa_attr: int = 0      # CD-XA attributes (0x4000 = Form2/interleaved, ...)
    children: list = field(default_factory=list)


def msf_to_frames(msf: str) -> int:
    m, s, f = (int(x) for x in msf.split(":"))
    return (m * 60 + s) * 75 + f


def parse_cue(cue: Path) -> list[Track]:
    tracks: list[Track] = []
    cur_file: Path | None = None
    for line in cue.read_text(errors="replace").splitlines():
        line = line.strip()
        m = re.match(r'FILE\s+"(.+)"\s+\w+', line)
        if m:
            cur_file = cue.parent / m.group(1)
            continue
        m = re.match(r"TRACK\s+(\d+)\s+(\S+)", line)
        if m:
            tracks.append(Track(int(m.group(1)), m.group(2), cur_file))
            continue
        m = re.match(r"INDEX\s+(\d+)\s+(\d+:\d+:\d+)", line)
        if m and tracks:
            idx, pos = int(m.group(1)), msf_to_frames(m.group(2))
            if idx == 0:
                tracks[-1].pregap_frames = pos
            elif idx == 1:
                tracks[-1].index1_frames = pos
    return tracks


class Disc:
    def __init__(self, cue: Path):
        self.cue = Path(cue)
        self.tracks = parse_cue(self.cue)
        data = [t for t in self.tracks if t.mode.startswith("MODE2")]
        if not data:
            raise ValueError("no MODE2 data track in cue sheet")
        self.data_track = data[0]
        self._f = open(self.data_track.path, "rb")
        self.root = self._read_fs()

    # -- raw access ---------------------------------------------------------
    def raw_sector(self, lba: int) -> bytes:
        self._f.seek(lba * RAW_SECTOR)
        return self._f.read(RAW_SECTOR)

    def sector(self, lba: int) -> bytes:
        """User data of a Mode 2 Form 1 sector (2048 bytes)."""
        raw = self.raw_sector(lba)
        return raw[24:24 + 2048]

    def read(self, lba: int, size: int) -> bytes:
        out = bytearray()
        n = (size + 2047) // 2048
        for i in range(n):
            out += self.sector(lba + i)
        return bytes(out[:size])

    def read_form2(self, lba: int, nsectors: int) -> list[bytes]:
        """Raw sectors starting at lba (for XA/STR streams)."""
        return [self.raw_sector(lba + i) for i in range(nsectors)]

    # -- ISO9660 ------------------------------------------------------------
    def _read_fs(self) -> DirEntry:
        pvd = self.sector(16)
        if pvd[1:6] != b"CD001":
            raise ValueError("no ISO9660 primary volume descriptor")
        self.system_id = pvd[8:40].decode("ascii", "replace").strip()
        self.volume_id = pvd[40:72].decode("ascii", "replace").strip()
        self.volume_blocks = struct.unpack_from("<I", pvd, 80)[0]
        self.publisher = pvd[318:446].decode("ascii", "replace").strip()
        self.preparer = pvd[446:574].decode("ascii", "replace").strip()
        self.application = pvd[574:702].decode("ascii", "replace").strip()
        self.creation_date = pvd[813:830].decode("ascii", "replace")
        rootrec = pvd[156:156 + 34]
        lba, size = struct.unpack_from("<I", rootrec, 2)[0], struct.unpack_from("<I", rootrec, 10)[0]
        root = DirEntry("", lba, size, True)
        self._walk(root, set())
        return root

    def _walk(self, d: DirEntry, seen: set):
        if d.lba in seen:
            return
        seen.add(d.lba)
        data = self.read(d.lba, d.size)
        pos = 0
        while pos < len(data):
            ln = data[pos]
            if ln == 0:
                pos = (pos // 2048 + 1) * 2048
                continue
            rec = data[pos:pos + ln]
            lba = struct.unpack_from("<I", rec, 2)[0]
            size = struct.unpack_from("<I", rec, 10)[0]
            flags = rec[25]
            nlen = rec[32]
            name = rec[33:33 + nlen]
            sys_use_off = 33 + nlen + (1 - nlen % 2)
            xa = 0
            if len(rec) >= sys_use_off + 14 and rec[sys_use_off + 6:sys_use_off + 8] == b"XA":
                xa = struct.unpack_from(">H", rec, sys_use_off + 4)[0]
            pos += ln
            if name in (b"\x00", b"\x01"):
                continue
            sname = name.decode("ascii", "replace")
            e = DirEntry(sname, lba, size, bool(flags & 2), xa)
            d.children.append(e)
            if e.is_dir:
                self._walk(e, seen)

    def walk(self, d: DirEntry | None = None, prefix: str = ""):
        d = d or self.root
        for c in d.children:
            path = prefix + "/" + c.name
            yield path, c
            if c.is_dir:
                yield from self.walk(c, path)

    def find(self, path: str) -> DirEntry | None:
        want = path.upper().lstrip("/")
        for p, e in self.walk():
            pp = p.lstrip("/").upper()
            if pp == want or pp.split(";")[0] == want.split(";")[0]:
                return e
        return None

    def read_file(self, path_or_entry) -> bytes:
        e = path_or_entry if isinstance(path_or_entry, DirEntry) else self.find(path_or_entry)
        if e is None:
            raise FileNotFoundError(path_or_entry)
        return self.read(e.lba, e.size)

    def system_cnf(self) -> dict:
        txt = self.read_file("SYSTEM.CNF").decode("ascii", "replace")
        out = {}
        for line in txt.splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
        return out

    def audio_track_pcm(self, number: int) -> bytes:
        """Raw 44.1 kHz 16-bit stereo LE PCM of a CD-DA track (without pregap)."""
        t = next(t for t in self.tracks if t.number == number)
        data = t.path.read_bytes()
        return data[t.index1_frames * RAW_SECTOR:]


def find_cue(search_dirs) -> Path | None:
    cands = []
    for d in search_dirs:
        d = Path(d)
        if d.is_file() and d.suffix.lower() == ".cue":
            return d
        if d.is_dir():
            cands += sorted(d.glob("*.cue"))
    for c in cands:
        if "bubble" in c.name.lower():
            return c
    return cands[0] if cands else None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("cue", nargs="?", help="cue sheet (default: auto-detect)")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--extract", metavar="DIR")
    args = ap.parse_args()
    root = Path(__file__).resolve().parent.parent
    cue = Path(args.cue) if args.cue else find_cue([root, root / "iso", Path.cwd()])
    if not cue:
        sys.exit("no .cue file found")
    disc = Disc(cue)
    print(f"cue: {cue}")
    for t in disc.tracks:
        print(f"  track {t.number:2d} {t.mode:10s} {t.sectors:7d} sectors  {t.path.name}")
    print(f"system: {disc.system_id!r} volume: {disc.volume_id!r} blocks: {disc.volume_blocks}")
    print(f"publisher: {disc.publisher!r} preparer: {disc.preparer!r}")
    print(f"application: {disc.application!r} date: {disc.creation_date!r}")
    if args.list or not args.extract:
        for p, e in disc.walk():
            kind = "DIR " if e.is_dir else "FILE"
            print(f"{kind} lba={e.lba:6d} size={e.size:9d} xa={e.xa_attr:04x} {p}")
    if args.extract:
        out = Path(args.extract)
        for p, e in disc.walk():
            dst = out / p.lstrip("/").split(";")[0]
            if e.is_dir:
                dst.mkdir(parents=True, exist_ok=True)
            else:
                dst.parent.mkdir(parents=True, exist_ok=True)
                data = disc.read_file(e)
                dst.write_bytes(data)
                print(f"{hashlib.sha1(data).hexdigest()} {p}")


if __name__ == "__main__":
    main()
