#!/usr/bin/env python3
"""Headless libretro host used to run the ORIGINAL game in a reference
emulator (Beetle PSX / Mednafen) for comparison tests.

This is a development tool only. It loads a libretro core given on the
command line (not shipped with this project), runs the user's disc image
with a user-supplied BIOS, feeds scripted controller input and records
screenshots, RAM snapshots and audio.

Input script format (one entry per line, '#' comments):
    <frame> <buttons...>     hold the listed buttons from <frame> on
    <frame> -                release everything
Buttons: up down left right cross circle square triangle start select l1 r1 l2 r2
Optionally prefixed with "p2:" for the second controller, e.g. "p2:cross".
"""
from __future__ import annotations

import argparse
import ctypes as C
import os
import struct
import sys
import wave
from pathlib import Path

RETRO_ENVIRONMENT_GET_CAN_DUPE = 3
RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL = 8
RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY = 9
RETRO_ENVIRONMENT_SET_PIXEL_FORMAT = 10
RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS = 11
RETRO_ENVIRONMENT_GET_VARIABLE = 15
RETRO_ENVIRONMENT_SET_VARIABLES = 16
RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE = 17
RETRO_ENVIRONMENT_GET_LOG_INTERFACE = 27
RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY = 31
RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION = 52
RETRO_MEMORY_SYSTEM_RAM = 2

JOY = {"b": 0, "y": 1, "select": 2, "start": 3, "up": 4, "down": 5, "left": 6, "right": 7,
       "a": 8, "x": 9, "l": 10, "r": 11, "l2": 12, "r2": 13, "l3": 14, "r3": 15}
# PlayStation names -> RetroPad ids (Beetle mapping: cross=B, circle=A, square=Y, triangle=X)
PSX = {"cross": JOY["b"], "circle": JOY["a"], "square": JOY["y"], "triangle": JOY["x"],
       "start": JOY["start"], "select": JOY["select"], "up": JOY["up"], "down": JOY["down"],
       "left": JOY["left"], "right": JOY["right"], "l1": JOY["l"], "r1": JOY["r"],
       "l2": JOY["l2"], "r2": JOY["r2"]}


class GameInfo(C.Structure):
    _fields_ = [("path", C.c_char_p), ("data", C.c_void_p), ("size", C.c_size_t), ("meta", C.c_char_p)]


class Variable(C.Structure):
    _fields_ = [("key", C.c_char_p), ("value", C.c_char_p)]


class SystemAvInfo(C.Structure):
    _fields_ = [("base_width", C.c_uint), ("base_height", C.c_uint), ("max_width", C.c_uint),
                ("max_height", C.c_uint), ("aspect_ratio", C.c_float), ("fps", C.c_double),
                ("sample_rate", C.c_double)]


ENV_CB = C.CFUNCTYPE(C.c_bool, C.c_uint, C.c_void_p)
VIDEO_CB = C.CFUNCTYPE(None, C.c_void_p, C.c_uint, C.c_uint, C.c_size_t)
AUDIO_CB = C.CFUNCTYPE(None, C.c_int16, C.c_int16)
AUDIO_BATCH_CB = C.CFUNCTYPE(C.c_size_t, C.POINTER(C.c_int16), C.c_size_t)
POLL_CB = C.CFUNCTYPE(None)
STATE_CB = C.CFUNCTYPE(C.c_int16, C.c_uint, C.c_uint, C.c_uint, C.c_uint)
LOG_CB = C.CFUNCTYPE(None, C.c_int, C.c_char_p)


class LogCallback(C.Structure):
    _fields_ = [("log", C.c_void_p)]


class RefHost:
    def __init__(self, core: str, system_dir: str, options: dict | None = None, verbose=False):
        self.lib = C.CDLL(core)
        self.system_dir = C.c_char_p(os.path.abspath(system_dir).encode())
        self.save_dir = C.c_char_p(os.path.abspath(system_dir).encode())
        self.options = {
            "beetle_psx_renderer": "software",
            "beetle_psx_cpu_dynarec": "disabled",
            "beetle_psx_skip_bios": "disabled",
            "beetle_psx_crop_overscan": "disabled",
            "beetle_psx_initial_scanline_pal": "0",
            "beetle_psx_last_scanline_pal": "287",
            "beetle_psx_frame_duping": "disabled",
        }
        self.options.update(options or {})
        self._optbufs = {}
        self.verbose = verbose
        self.frame = None
        self.fw = self.fh = self.fpitch = 0
        self.audio = bytearray()
        self.buttons = [0, 0]
        self._keep = []
        self._setup()

    def _env(self, cmd, data):
        cmd &= 0xFFFF
        if cmd == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
            C.cast(data, C.POINTER(C.c_char_p))[0] = self.system_dir
            return True
        if cmd == RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
            C.cast(data, C.POINTER(C.c_char_p))[0] = self.save_dir
            return True
        if cmd == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
            fmt = C.cast(data, C.POINTER(C.c_int))[0]
            self.pixfmt = fmt
            return fmt in (1, 2)  # XRGB8888 or RGB565
        if cmd == RETRO_ENVIRONMENT_GET_VARIABLE:
            v = C.cast(data, C.POINTER(Variable))[0]
            key = v.key.decode()
            if key in self.options:
                buf = self._optbufs.setdefault(key, C.c_char_p(self.options[key].encode()))
                C.cast(data, C.POINTER(Variable))[0].value = buf.value
                v2 = C.cast(data, C.POINTER(Variable))
                v2[0].value = buf.value
                return True
            return False
        if cmd == RETRO_ENVIRONMENT_GET_CAN_DUPE:
            C.cast(data, C.POINTER(C.c_bool))[0] = True
            return True
        if cmd == RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
            return False
        if cmd == RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
            C.cast(data, C.POINTER(C.c_bool))[0] = False
            return True
        if cmd == RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
            C.cast(data, C.POINTER(C.c_uint))[0] = 0
            return True
        return False

    def _video(self, data, w, h, pitch):
        if data:
            self.fw, self.fh, self.fpitch = w, h, pitch
            self.frame = C.string_at(data, pitch * h)

    def _audio(self, l, r):
        self.audio += struct.pack("<hh", l, r)

    def _audio_batch(self, data, frames):
        self.audio += C.string_at(data, frames * 4)
        return frames

    def _poll(self):
        pass

    def _state(self, port, device, index, id_):
        if port > 1 or device != 1:
            return 0
        return 1 if (self.buttons[port] >> id_) & 1 else 0

    def _setup(self):
        L = self.lib
        cbs = [ENV_CB(self._env), VIDEO_CB(self._video), AUDIO_CB(self._audio),
               AUDIO_BATCH_CB(self._audio_batch), POLL_CB(self._poll), STATE_CB(self._state)]
        self._keep += cbs
        L.retro_set_environment(cbs[0])
        L.retro_init()
        L.retro_set_video_refresh(cbs[1])
        L.retro_set_audio_sample(cbs[2])
        L.retro_set_audio_sample_batch(cbs[3])
        L.retro_set_input_poll(cbs[4])
        L.retro_set_input_state(cbs[5])
        L.retro_load_game.argtypes = [C.POINTER(GameInfo)]
        L.retro_load_game.restype = C.c_bool
        L.retro_get_memory_data.restype = C.c_void_p
        L.retro_get_memory_size.restype = C.c_size_t
        L.retro_serialize_size.restype = C.c_size_t
        L.retro_serialize.argtypes = [C.c_void_p, C.c_size_t]
        L.retro_serialize.restype = C.c_bool
        L.retro_unserialize.argtypes = [C.c_void_p, C.c_size_t]
        L.retro_unserialize.restype = C.c_bool

    def load(self, cue: str):
        gi = GameInfo(os.path.abspath(cue).encode(), None, 0, None)
        if not self.lib.retro_load_game(C.byref(gi)):
            raise RuntimeError("retro_load_game failed")
        for port in (0, 1):
            self.lib.retro_set_controller_port_device(port, 1)
        av = SystemAvInfo()
        self.lib.retro_get_system_av_info(C.byref(av))
        self.av = av

    def run(self):
        self.lib.retro_run()

    def ram(self) -> bytes:
        p = self.lib.retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM)
        n = self.lib.retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM)
        return C.string_at(p, n)

    def poke32(self, addr: int, value: int, or_bits: bool = False) -> None:
        p = self.lib.retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM)
        a = C.cast(p, C.c_void_p).value + (addr & 0x1FFFFC)
        cur = C.c_uint32.from_address(a)
        cur.value = (cur.value | value) if or_bits else value

    def save_state(self) -> bytes:
        n = self.lib.retro_serialize_size()
        buf = C.create_string_buffer(n)
        if not self.lib.retro_serialize(buf, n):
            raise RuntimeError("serialize failed")
        return buf.raw

    def load_state(self, data: bytes):
        buf = C.create_string_buffer(data, len(data))
        if not self.lib.retro_unserialize(buf, len(data)):
            raise RuntimeError("unserialize failed")

    def screenshot(self, path: str):
        from PIL import Image
        if self.frame is None:
            return
        if getattr(self, "pixfmt", 1) == 1:
            img = Image.frombuffer("RGBX", (self.fw, self.fh), self.frame, "raw", "BGRX", self.fpitch, 1)
        else:
            img = Image.frombuffer("RGB", (self.fw, self.fh), self.frame, "raw", "BGR;16", self.fpitch, 1)
        img.convert("RGB").save(path)

    def write_wav(self, path: str):
        with wave.open(path, "wb") as w:
            w.setnchannels(2)
            w.setsampwidth(2)
            w.setframerate(44100)
            w.writeframes(bytes(self.audio))


class Script:
    """Input script with sync phases (see src/app/input_script.h)."""

    def __init__(self, text: str):
        self.phases = [{"cond": None, "host": False, "start": 0, "events": []}]
        for line in text.splitlines():
            line = line.split("#")[0].strip()
            if not line:
                continue
            parts = line.split()
            if parts[0] == "sync":
                ph = {"cond": None, "host": len(parts) == 1, "start": None, "events": []}
                if len(parts) > 1 and "=" in parts[1]:
                    a_, v_ = parts[1].split("=")
                    ph["cond"] = (int(a_, 16) & 0x1FFFFC, int(v_, 16))
                self.phases.append(ph)
                continue
            masks = [0, 0]
            for btn in parts[1:]:
                if btn == "-":
                    continue
                port = 0
                if btn.startswith("p2:"):
                    port, btn = 1, btn[3:]
                masks[port] |= 1 << PSX[btn]
            self.phases[-1]["events"].append((int(parts[0]), masks))
        self.current = [0, 0]

    def sync_armed(self, addr, value):
        """The --sync point is armed once the phase with the same condition is next."""
        for i in range(len(self.phases) - 1, 0, -1):
            c = self.phases[i]["cond"]
            if c and (c[0] & 0x1FFFFC) == (addr & 0x1FFFFC) and c[1] == value:
                return self.phases[i - 1]["start"] is not None
        return True

    def update(self, frame, ram, host_rel):
        for i in range(1, len(self.phases)):
            ph = self.phases[i]
            if ph["start"] is not None:
                continue
            if self.phases[i - 1]["start"] is None:
                break
            if ph["host"]:
                hit = host_rel >= 0
            elif ph["cond"]:
                hit = struct.unpack_from("<I", ram, ph["cond"][0])[0] == ph["cond"][1]
            else:
                hit = False
            if not hit:
                break
            ph["start"] = frame - host_rel if ph["host"] else frame
        for ph in self.phases:
            if ph["start"] is None:
                break
            for ef, masks in ph["events"]:
                if ef + ph["start"] == frame:
                    self.current = list(masks)
        return self.current


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--core", required=True)
    ap.add_argument("--bios-dir", required=True, help="directory containing scph5502.bin etc.")
    ap.add_argument("--cue", required=True)
    ap.add_argument("--frames", type=int, default=600)
    ap.add_argument("--script", help="input script file")
    ap.add_argument("--shot-every", type=int, default=0)
    ap.add_argument("--shots", default="", help="comma separated frame numbers to capture")
    ap.add_argument("--out", default="refout")
    ap.add_argument("--ram-at", default="", help="comma separated frames to dump RAM")
    ap.add_argument("--wav", action="store_true")
    ap.add_argument("--load-state")
    ap.add_argument("--save-state-at", type=int, default=-1)
    ap.add_argument("--sync", help="ADDR=VALUE: frame numbers of --script/--shots/--ram-at count from the "
                                   "first frame where the 32-bit RAM word at ADDR equals VALUE")
    ap.add_argument("--ram-every", type=int, default=0)
    ap.add_argument("--poke", action="append", default=[],
                    help="ADDR=VAL (at the sync point), ADDR=VAL@N or ADDR|=BITS@N (N frames after it); like the native host")
    ap.add_argument("--watch", default="", help="comma separated RAM addresses printed every frame after sync")
    args = ap.parse_args()

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    h = RefHost(args.core, args.bios_dir)
    h.load(args.cue)
    print(f"fps={h.av.fps:.4f} rate={h.av.sample_rate} base={h.av.base_width}x{h.av.base_height}")
    if args.load_state:
        h.load_state(Path(args.load_state).read_bytes())
    script = Script(Path(args.script).read_text()) if args.script else None
    shots = {int(x) for x in args.shots.split(",") if x}
    rams = {int(x) for x in args.ram_at.split(",") if x}
    sync_addr = sync_val = None
    if args.sync:
        a_, v_ = args.sync.split("=")
        sync_addr, sync_val = int(a_, 16) & 0x1FFFFF, int(v_, 16)
    t0 = None if sync_addr is not None else 0
    watch = [int(x, 16) for x in args.watch.split(",") if x]
    pokes = []
    for spec in args.poke:
        lhs, rhs = spec.split("=", 1)
        or_bits = lhs.endswith("|")
        val, _, at = rhs.partition("@")
        pokes.append((int(at) if at else 0, int(lhs.rstrip("|"), 16), int(val, 16), or_bits))
    # Mirrors the native headless host: after each emulated frame (vblank),
    # evaluate the sync condition, take snapshots, then set the pad state that
    # the BIOS will read during the following vertical blank.
    for f in range(args.frames):
        h.run()
        if t0 is None and struct.unpack_from("<I", h.ram(), sync_addr)[0] == sync_val \
                and (script is None or script.sync_armed(sync_addr, sync_val)):
            t0 = f
            print(f"sync at frame {f}")
        rf = f - t0 if t0 is not None else -1
        for (at, a_, v_, ob) in pokes:
            if rf == at:
                h.poke32(a_, v_, ob)
        if rf >= 0 and watch:
            r = h.ram()
            print("W %d %s" % (rf, " ".join("%08X" % struct.unpack_from("<I", r, a_ & 0x1FFFFC)[0] for a_ in watch)))
        if rf >= 0 and (rf in shots or (args.shot_every and rf % args.shot_every == 0)):
            h.screenshot(str(out / f"f{rf:06d}.png"))
        if rf >= 0 and (rf in rams or (args.ram_every and rf % args.ram_every == 0)):
            (out / f"ram_{rf:06d}.bin").write_bytes(h.ram())
        if f == args.save_state_at:
            (out / f"state_{f:06d}.bin").write_bytes(h.save_state())
        if script:
            h.buttons = script.update(f, h.ram(), rf)
    h.screenshot(str(out / f"f{args.frames:06d}_last.png"))
    if args.wav:
        h.write_wav(str(out / "audio.wav"))


if __name__ == "__main__":
    main()
