"""Address / function database.

One TOML file per executable in symbols/, e.g. symbols/BUBBLE_EXE.toml:

    [functions]
    0x80041D80 = { name = "start", note = "entry point (crt0)" }
    0x80012345 = "player_update"          # short form

    [seeds]                               # extra entry points found manually
    addrs = [0x80023456]

    [data]
    0x800A0000 = { name = "g_player", size = 0x120, note = "player objects" }

Names and notes are our own documentation; no original code is stored here.
"""
from __future__ import annotations

import tomllib
from dataclasses import dataclass, field
from pathlib import Path

A0_NAMES = {
    0x00: "open", 0x01: "lseek", 0x02: "read", 0x03: "write", 0x04: "close", 0x05: "ioctl",
    0x06: "exit", 0x07: "isatty", 0x08: "getc", 0x09: "putc", 0x0A: "todigit", 0x0B: "atof",
    0x0C: "strtoul", 0x0D: "strtol", 0x0E: "abs", 0x0F: "labs", 0x10: "atoi", 0x11: "atol",
    0x12: "atob", 0x13: "setjmp", 0x14: "longjmp", 0x15: "strcat", 0x16: "strncat",
    0x17: "strcmp", 0x18: "strncmp", 0x19: "strcpy", 0x1A: "strncpy", 0x1B: "strlen",
    0x1C: "index", 0x1D: "rindex", 0x1E: "strchr", 0x1F: "strrchr", 0x20: "strpbrk",
    0x21: "strspn", 0x22: "strcspn", 0x23: "strtok", 0x24: "strstr", 0x25: "toupper",
    0x26: "tolower", 0x27: "bcopy", 0x28: "bzero", 0x29: "bcmp", 0x2A: "memcpy",
    0x2B: "memset", 0x2C: "memmove", 0x2D: "memcmp", 0x2E: "memchr", 0x2F: "rand",
    0x30: "srand", 0x31: "qsort", 0x32: "strtod", 0x33: "malloc", 0x34: "free",
    0x35: "lsearch", 0x36: "bsearch", 0x37: "calloc", 0x38: "realloc", 0x39: "InitHeap",
    0x3A: "_exit", 0x3B: "getchar", 0x3C: "putchar", 0x3D: "gets", 0x3E: "puts",
    0x3F: "printf", 0x41: "LoadTest", 0x42: "Load", 0x43: "Exec", 0x44: "FlushCache",
    0x45: "init_a0_b0_c0_vectors", 0x46: "GPU_dw", 0x47: "gpu_send_dma", 0x48: "SendGP1Command",
    0x49: "GPU_cw", 0x4A: "GPU_cwp", 0x4B: "send_gpu_linked_list", 0x4C: "gpu_abort_dma",
    0x4D: "GetGPUStatus", 0x4E: "gpu_sync", 0x51: "LoadExec", 0x52: "GetSysSp",
    0x54: "CdInit", 0x55: "_bu_init", 0x56: "CdRemove", 0x5B: "dev_tty_init",
    0x5C: "dev_tty_open", 0x5D: "dev_tty_in_out", 0x5E: "dev_tty_ioctl", 0x5F: "dev_cd_open",
    0x60: "dev_cd_read", 0x61: "dev_cd_close", 0x62: "dev_cd_firstfile", 0x63: "dev_cd_nextfile",
    0x64: "dev_cd_chdir", 0x65: "dev_card_open", 0x66: "dev_card_read", 0x67: "dev_card_write",
    0x68: "dev_card_close", 0x69: "dev_card_firstfile", 0x6A: "dev_card_nextfile",
    0x6B: "dev_card_erase", 0x6C: "dev_card_undelete", 0x6D: "dev_card_format",
    0x6E: "dev_card_rename", 0x70: "_bu_init_", 0x71: "_96_init", 0x72: "_96_remove",
    0x78: "CdAsyncSeekL", 0x7C: "CdAsyncGetStatus", 0x7E: "CdAsyncReadSector",
    0x81: "CdAsyncSetMode", 0x90: "CdromIoIrqFunc1", 0x91: "CdromDmaIrqFunc1",
    0x92: "CdromIoIrqFunc2", 0x93: "CdromDmaIrqFunc2", 0x94: "CdromGetInt5errCode",
    0x95: "CdInitSubFunc", 0x96: "AddCDROMDevice", 0x97: "AddMemCardDevice",
    0x98: "AddDuartTtyDevice", 0x99: "AddDummyTtyDevice", 0x9C: "SetConf", 0x9D: "GetConf",
    0x9E: "SetCdromIrqAutoAbort", 0x9F: "SetMemSize", 0xA1: "BootFailed", 0xA2: "EnqueueCdIntr",
    0xA3: "DequeueCdIntr", 0xA4: "CdGetLbn", 0xA5: "CdReadSector", 0xA6: "CdGetStatus",
    0xA7: "bufs_cb_0", 0xAB: "_card_info", 0xAC: "_card_load", 0xAD: "_card_auto",
    0xAF: "card_write_test", 0xB4: "GetSystemInfo",
}

B0_NAMES = {
    0x00: "alloc_kernel_memory", 0x01: "free_kernel_memory", 0x02: "init_timer",
    0x03: "get_timer", 0x04: "enable_timer_irq", 0x05: "disable_timer_irq",
    0x06: "restart_timer", 0x07: "DeliverEvent", 0x08: "OpenEvent", 0x09: "CloseEvent",
    0x0A: "WaitEvent", 0x0B: "TestEvent", 0x0C: "EnableEvent", 0x0D: "DisableEvent",
    0x0E: "OpenThread", 0x0F: "CloseThread", 0x10: "ChangeThread", 0x11: "jump_to_00000000",
    0x12: "InitPAD", 0x13: "StartPAD", 0x14: "StopPAD", 0x15: "OutdatedPadInitAndStart",
    0x16: "OutdatedPadGetButtons", 0x17: "ReturnFromException",
    0x18: "SetDefaultExitFromException", 0x19: "SetCustomExitFromException",
    0x20: "UnDeliverEvent", 0x32: "FileOpen", 0x33: "FileSeek", 0x34: "FileRead",
    0x35: "FileWrite", 0x36: "FileClose", 0x37: "FileIoctl", 0x38: "exit",
    0x39: "FileGetDeviceFlag", 0x3A: "FileGetc", 0x3B: "FilePutc", 0x3C: "std_in_getchar",
    0x3D: "std_out_putchar", 0x3E: "std_in_gets", 0x3F: "std_out_puts", 0x40: "chdir",
    0x41: "FormatDevice", 0x42: "firstfile", 0x43: "nextfile", 0x44: "FileRename",
    0x45: "FileDelete", 0x46: "FileUndelete", 0x47: "AddDevice", 0x48: "RemoveDevice",
    0x49: "PrintInstalledDevices", 0x4A: "InitCARD", 0x4B: "StartCARD", 0x4C: "StopCARD",
    0x4D: "_card_info_subfunc", 0x4E: "write_card_sector", 0x4F: "read_card_sector",
    0x50: "allow_new_card", 0x51: "Krom2RawAdd", 0x53: "Krom2Offset", 0x54: "GetLastError",
    0x55: "GetLastFileError", 0x56: "GetC0Table", 0x57: "GetB0Table",
    0x58: "get_bu_callback_port", 0x59: "testdevice", 0x5B: "ChangeClearPad",
    0x5C: "get_card_status", 0x5D: "wait_card_status",
}

C0_NAMES = {
    0x00: "EnqueueTimerAndVblankIrqs", 0x01: "EnqueueSyscallHandler", 0x02: "SysEnqIntRP",
    0x03: "SysDeqIntRP", 0x04: "get_free_EvCB_slot", 0x05: "get_free_TCB_slot",
    0x06: "ExceptionHandler", 0x07: "InstallExceptionHandlers", 0x08: "SysInitMemory",
    0x09: "SysInitKernelVariables", 0x0A: "ChangeClearRCnt", 0x0C: "InitDefInt",
    0x0D: "SetIrqAutoAck", 0x12: "InstallDevices", 0x13: "FlushStdInOutPut",
    0x15: "tty_cdevinput", 0x16: "tty_cdevscan", 0x17: "tty_circgetc", 0x18: "tty_circputc",
    0x19: "ioabort", 0x1A: "set_card_find_mode", 0x1B: "KernelRedirect",
    0x1C: "AdjustA0Table", 0x1D: "get_card_find_mode",
}


def bios_name(table: int, fn: int) -> str:
    names = {0xA0: A0_NAMES, 0xB0: B0_NAMES, 0xC0: C0_NAMES}[table]
    return "bios_%s" % names.get(fn, "%02X_%02X" % (table, fn))


@dataclass
class Sym:
    addr: int
    name: str
    note: str = ""
    size: int = 0


@dataclass
class SymbolFile:
    functions: dict[int, Sym] = field(default_factory=dict)
    data: dict[int, Sym] = field(default_factory=dict)
    seeds: list[int] = field(default_factory=list)
    not_functions: set[int] = field(default_factory=set)

    def function_seeds(self):
        yield from self.seeds
        yield from (a for a, s in self.functions.items() if a not in self.not_functions)

    def name_for(self, a: int) -> str | None:
        s = self.functions.get(a)
        return s.name if s else None


def _sym(addr: int, v) -> Sym:
    if isinstance(v, str):
        return Sym(addr, v)
    return Sym(addr, v.get("name", f"fn_{addr:08X}"), v.get("note", ""), v.get("size", 0))


def load(path: Path) -> SymbolFile:
    d = tomllib.loads(Path(path).read_text())
    sf = SymbolFile()
    for k, v in d.get("functions", {}).items():
        a = int(k, 0)
        sf.functions[a] = _sym(a, v)
    for k, v in d.get("data", {}).items():
        a = int(k, 0)
        sf.data[a] = _sym(a, v)
    sf.seeds = [int(x) for x in d.get("seeds", {}).get("addrs", [])]
    sf.not_functions = {int(x) for x in d.get("seeds", {}).get("not_functions", [])}
    return sf
