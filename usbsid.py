"""USBSID-Pico transport: SID register writes to one or more USBSID-Pico boards over USB.

Uses the USBSID-Pico driver library (libusbsiddrv, its USBSID_Manager C interface) through
ctypes, so any number of boards work as one list of SIDs. The Flusher and Engine are unchanged:
they still address SIDs as base + register. The base of SID n is SYNTH_BASE + 0x20 * n, and this
transport turns an address back into (logical SID, register).

Library lookup: [usbsid] library in config, else USBSID_LIB, else a driver release archive
unpacked into lib/ (or bin/) beside this file, else libusbsiddrv.so / .dylib / usbsiddrv.dll on
the library search path.
"""
from __future__ import annotations

import ctypes
import ctypes.util
import logging
import os
import sys
from dataclasses import dataclass
from typing import Sequence

from transport import Transport, TransportError

log = logging.getLogger(__name__)

SYNTH_BASE = 0xD400      # base of logical SID 0; SID n is at SYNTH_BASE + 0x20 * n
SID_STRIDE = 0x20
SERIAL_LEN = 64          # USBSID_SERIAL_LEN
PORTPATH_LEN = 8         # USBSID_PORTPATH_LEN (only used to size the struct, see _DevInfo)
SOCKETCONFIG_LEN = 12    # USBSID_SOCKETCONFIG_LEN

LIB_HINT = ("Build the USBSID-Pico driver as a shared library (libusbsiddrv) and point to it: "
            "[usbsid] library = \"...\" in config.local.toml or the USBSID_LIB environment variable")


def synth_bases(n: int) -> list[int]:
    """Addresses the engine uses for n logical SIDs."""
    return [SYNTH_BASE + SID_STRIDE * i for i in range(n)]


class _BoardInfo(ctypes.Structure):          # USBSIDboardinfo
    _fields_ = [("serial", ctypes.c_char * SERIAL_LEN), ("index", ctypes.c_int),
                ("numsids", ctypes.c_int), ("fmoplsid", ctypes.c_int),
                ("pcbversion", ctypes.c_int), ("socketconfig_valid", ctypes.c_bool),
                ("socketconfig", ctypes.c_uint8 * SOCKETCONFIG_LEN)]


class _Slot(ctypes.Structure):               # USBSIDlogicalslot
    _fields_ = [("board_index", ctypes.c_int), ("local_slot", ctypes.c_int),
                ("sid_type", ctypes.c_int)]


SID_TYPES = {0: "unknown", 1: "n/a", 2: "8580", 3: "6581", 4: "FMopl"}


@dataclass
class BoardInfo:
    index: int
    serial: str
    numsids: int
    fmoplsid: int
    pcbversion: int


@dataclass
class SidSlot:
    logical: int
    board: int
    local_slot: int
    sid_type: int

    @property
    def type_name(self) -> str:
        return SID_TYPES.get(self.sid_type, "?")


def load_library(path: str = "") -> ctypes.CDLL:
    candidates = [p for p in (path, os.environ.get("USBSID_LIB", "")) if p]
    if not candidates:
        # a release archive of the driver unpacked into lib/ beside this file
        here = os.path.dirname(os.path.abspath(__file__))
        for sub in ("lib/lib", "lib/bin", "lib", "bin"):
            for name in ("libusbsiddrv.so", "libusbsiddrv.dylib", "usbsiddrv.dll"):
                f = os.path.join(here, sub, name)
                if os.path.exists(f):
                    candidates.append(f)
    if not candidates:
        found = ctypes.util.find_library("usbsiddrv")
        names = {"win32": ["usbsiddrv.dll", "libusbsiddrv.dll"],
                 "darwin": ["libusbsiddrv.dylib"]}.get(sys.platform, ["libusbsiddrv.so"])
        candidates = ([found] if found else []) + names
    err = None
    for c in candidates:
        try:
            return ctypes.CDLL(c)
        except OSError as e:
            err = e
    raise TransportError(f"cannot load the USBSID driver library ({err}). {LIB_HINT}")


def _bind(lib: ctypes.CDLL) -> ctypes.CDLL:
    """Declare the C signatures once (ctypes defaults to int and truncates pointers)."""
    c = ctypes
    sigs = {
        "create_USBSIDMgr": (c.c_void_p, []),
        "close_USBSIDMgr": (None, [c.c_void_p]),
        "openall_USBSIDMgr": (c.c_bool, [c.c_void_p, c.POINTER(c.c_char_p), c.c_size_t, c.c_bool, c.c_bool]),
        "closeall_USBSIDMgr": (None, [c.c_void_p]),
        "totalsids_USBSIDMgr": (c.c_int, [c.c_void_p]),
        "boardcount_USBSIDMgr": (c.c_int, [c.c_void_p]),
        "getboardinfo_USBSIDMgr": (c.c_bool, [c.c_void_p, c.c_int, c.POINTER(_BoardInfo)]),
        "getlogicalslot_USBSIDMgr": (c.c_bool, [c.c_void_p, c.c_int, c.POINTER(_Slot)]),
        "writering_USBSIDMgr": (None, [c.c_void_p, c.c_int, c.c_uint8, c.c_uint8]),
        "flushall_USBSIDMgr": (None, [c.c_void_p]),
        "resetallregistersall_USBSIDMgr": (None, [c.c_void_p]),
        "unmuteall_USBSIDMgr": (None, [c.c_void_p]),
        "muteall_USBSIDMgr": (None, [c.c_void_p]),
        "anyboardlost_USBSIDMgr": (c.c_bool, [c.c_void_p]),
        "setclockrateall_USBSIDMgr": (None, [c.c_void_p, c.c_long, c.c_bool]),
    }
    for name, (res, args) in sigs.items():
        try:
            f = getattr(lib, name)
        except AttributeError as e:
            raise TransportError(f"USBSID driver library lacks {name}: it is too old. {LIB_HINT}") from e
        f.restype, f.argtypes = res, args
    return lib


class UsbSidTransport(Transport):
    """Writes to every attached USBSID-Pico (or only the listed serials), as one list of SIDs."""

    def __init__(self, serials: Sequence[str] = (), library: str = "", lib: ctypes.CDLL | None = None,
                 clock_hz: int = 0, with_cycles: bool = False):
        self._lib = _bind(lib if lib is not None else load_library(library))
        self._mgr = self._lib.create_USBSIDMgr()
        if not self._mgr:
            raise TransportError("cannot allocate the USBSID manager")
        arr = (ctypes.c_char_p * len(serials))(*[s.encode() for s in serials]) if serials else None
        if not self._lib.openall_USBSIDMgr(self._mgr, arr, len(serials), True, with_cycles):
            self.close()
            raise TransportError("no USBSID-Pico opened" + (f" (wanted {', '.join(serials)})" if serials else "")
                                 + ": is it plugged in, and do you have USB permission (udev rules)?")
        self.boards = self._read_boards()
        self.slots = self._read_slots()
        if not self.slots:
            self.close()
            raise TransportError("the USBSID-Pico boards report no SIDs")
        if clock_hz:
            self._lib.setclockrateall_USBSIDMgr(self._mgr, clock_hz, False)
        self._lib.resetallregistersall_USBSIDMgr(self._mgr)
        self._lib.unmuteall_USBSIDMgr(self._mgr)
        self._dirty = False

    # --- info
    def _read_boards(self) -> list[BoardInfo]:
        out = []
        for i in range(self._lib.boardcount_USBSIDMgr(self._mgr)):
            b = _BoardInfo()
            if self._lib.getboardinfo_USBSIDMgr(self._mgr, i, ctypes.byref(b)):
                out.append(BoardInfo(i, b.serial.decode(errors="replace"), b.numsids, b.fmoplsid, b.pcbversion))
        return out

    def _read_slots(self) -> list[SidSlot]:
        out = []
        for i in range(self._lib.totalsids_USBSIDMgr(self._mgr)):
            s = _Slot()
            if self._lib.getlogicalslot_USBSIDMgr(self._mgr, i, ctypes.byref(s)):
                out.append(SidSlot(i, s.board_index, s.local_slot, s.sid_type))
        return out

    @property
    def sid_count(self) -> int:
        return len(self.slots)

    def describe(self) -> str:
        return (f"{len(self.boards)} board(s), " + ", ".join(
            f"SID {s.logical + 1} = {s.type_name} on board {s.board + 1}" for s in self.slots))

    # --- Transport
    def write(self, address: int, data: bytes) -> None:
        logical, reg = divmod(address - SYNTH_BASE, SID_STRIDE)
        if address < SYNTH_BASE or logical >= len(self.slots):
            raise TransportError(f"address ${address:04X} is not one of the {len(self.slots)} USBSID SIDs")
        if reg + len(data) > SID_STRIDE:
            raise TransportError(f"write of {len(data)} bytes at ${address:04X} crosses a SID boundary")
        # the driver picks the board from the logical SID, the register picks the SID on that board
        base = self.slots[logical].local_slot * SID_STRIDE + reg
        for i, v in enumerate(data):
            self._lib.writering_USBSIDMgr(self._mgr, logical, base + i, v)
        self._dirty = True

    def begin_flush(self) -> None:
        if self._lib.anyboardlost_USBSIDMgr(self._mgr):
            raise TransportError("a USBSID-Pico was unplugged")

    def end_flush(self) -> None:
        self._lib.flushall_USBSIDMgr(self._mgr)
        self._dirty = False

    def close(self) -> None:
        mgr, self._mgr = getattr(self, "_mgr", None), None
        if not mgr:
            return
        try:
            self._lib.muteall_USBSIDMgr(mgr)
            self._lib.resetallregistersall_USBSIDMgr(mgr)
            self._lib.closeall_USBSIDMgr(mgr)
        finally:
            self._lib.close_USBSIDMgr(mgr)
