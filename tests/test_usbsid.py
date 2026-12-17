"""UsbSidTransport against a fake driver library (no board, no libusb)."""
import pytest

from sid import SidState
from transport import Flusher, TransportError
from usbsid import SID_STRIDE, SYNTH_BASE, UsbSidTransport, synth_bases


class FakeLib:
    """Stands in for libusbsiddrv's manager C API; ctypes byref objects are unwrapped by hand."""

    def __init__(self, slots=((0, 0, 3), (0, 1, 2), (1, 0, 3)), open_ok=True, lost=False):
        self.slots, self.open_ok, self.lost = list(slots), open_ok, lost
        self.writes, self.calls, self.opened_with = [], [], None

    def __getattr__(self, name):
        if not name.endswith("_USBSIDMgr"):
            raise AttributeError(name)
        fn = getattr(self, "_" + name[:-len("_USBSIDMgr")], None)
        if fn is None:
            fn = lambda *a: self.calls.append(name)  # noqa: E731
        # accept ctypes' restype/argtypes assignment
        return _Fn(fn)

    # --- calls the transport uses
    def _create(self): return 1
    def _openall(self, m, arr, n, threaded, cycles):
        self.opened_with = [arr[i].decode() for i in range(n)] if n else []
        return self.open_ok
    def _totalsids(self, m): return len(self.slots)
    def _boardcount(self, m): return len({s[0] for s in self.slots})
    def _getboardinfo(self, m, i, ref):
        b = ref._obj
        b.serial, b.index, b.numsids, b.fmoplsid, b.pcbversion = f"SN{i}".encode(), i, 2, -1, 13
        return True
    def _getlogicalslot(self, m, i, ref):
        s = ref._obj
        s.board_index, s.local_slot, s.sid_type = self.slots[i]
        return True
    def _writering(self, m, logical, reg, val): self.writes.append((logical, reg, val))
    def _anyboardlost(self, m): return self.lost
    def _flushall(self, m): self.calls.append("flush")


class _Fn:
    def __init__(self, f): self.f = f
    def __call__(self, *a): return self.f(*a)
    restype = argtypes = None


def test_synth_bases():
    assert synth_bases(3) == [0xD400, 0xD420, 0xD440]


def test_write_maps_address_to_logical_sid_and_register():
    lib = FakeLib()
    t = UsbSidTransport(lib=lib)
    t.write(0xD400 + 0x20 + 4, bytes([0x41, 0x10]))
    t.write(0xD400 + 2 * SID_STRIDE + 0x18, bytes([0x0F]))
    # logical SID 1 is the second SID of board 0 (block 0x20), SID 2 the first of board 1
    assert lib.writes == [(1, 0x24, 0x41), (1, 0x25, 0x10), (2, 0x18, 0x0F)]
    assert t.sid_count == 3 and "6581" in t.describe() and "8580" in t.describe()
    assert [b.serial for b in t.boards] == ["SN0", "SN1"]


def test_four_sids_on_one_board_use_their_own_register_blocks():
    lib = FakeLib(slots=((0, 0, 2), (0, 1, 2), (0, 2, 2), (0, 3, 2)))
    t = UsbSidTransport(lib=lib)
    for base in synth_bases(t.sid_count):
        t.write(base + 4, bytes([0x41]))
    assert lib.writes == [(0, 0x04, 0x41), (1, 0x24, 0x41), (2, 0x44, 0x41), (3, 0x64, 0x41)]


def test_serials_are_passed_in_order():
    lib = FakeLib()
    UsbSidTransport(["B", "A"], lib=lib)
    assert lib.opened_with == ["B", "A"]


def test_bad_addresses_raise():
    t = UsbSidTransport(lib=FakeLib())
    for addr, data in [(SYNTH_BASE - 1, b"\0"), (SYNTH_BASE + 3 * SID_STRIDE, b"\0"), (SYNTH_BASE + 0x1F, b"\0\0")]:
        with pytest.raises(TransportError):
            t.write(addr, data)


def test_no_board_raises():
    with pytest.raises(TransportError):
        UsbSidTransport(lib=FakeLib(open_ok=False))


def test_unplugged_board_fails_the_flush_and_resyncs():
    lib = FakeLib(slots=((0, 0, 3),))
    t = UsbSidTransport(lib=lib)
    st = SidState(SYNTH_BASE)
    fl = Flusher(t, [st])
    with fl.edit():
        st.set_cutoff(100)
    lib.lost = True
    with pytest.raises(TransportError):
        fl.flush()
    assert not fl.connected
    lib.lost = False
    assert fl.flush() > 0 and fl.connected          # everything marked dirty is sent again
    assert "flush" in lib.calls


def test_close_mutes_and_releases():
    lib = FakeLib()
    t = UsbSidTransport(lib=lib)
    t.close(); t.close()
    assert lib.calls.count("closeall_USBSIDMgr") == 1 and "close_USBSIDMgr" in lib.calls
