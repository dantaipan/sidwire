# USBSID-Pico support

SIDwire plays [USBSID-Pico](https://github.com/LouDnl/USBSID-Pico) boards over USB, in addition to a
C64 Ultimate over the network. Any number of boards work at once: every SID on every board joins one
list (board order = SID order), and voice modes, split layout and the arpeggiator use all of them.

## Quick start

Python bridge, from the repository root:

```
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
.venv/bin/python bridge.py --list-usbsid      # open boards, show SIDs (6581 / 8580), exit
.venv/bin/python bridge.py --list-ports       # find a MIDI keyboard
.venv/bin/python bridge.py --usbsid --ui      # play every attached board
```

| Option | Effect |
|---|---|
| `--usbsid` | play every attached board |
| `--usbsid SERIAL1,SERIAL2` | play only these boards, in this order |
| `--list-usbsid` | open boards, print boards and SIDs, exit |
| `--dry-run` | log writes, open nothing |
| `--split` | MIDI channel 1 plays SID 1, channel 2 plays SID 2, ... |

Plugin and standalone app: Setup tab, **Send via: USB** under the **More settings** button,
which opens by itself when a board is attached. The address field holds board serials
(comma separated); empty means every board. Card 1 then reads **Your USBSID-Pico**, without
the network fields, and **Knobs and pads change** offers every SID of the attached boards.

## Configuration

`config.toml` (override in `config.local.toml`):

```toml
[device]
transport = "usbsid"     # or "dma" / "http" for a C64 Ultimate

[usbsid]
serials = []             # only these boards, in this order; empty = every attached board
sids = 0                 # play only the first N SIDs; 0 = all
library = ""             # path to libusbsiddrv; empty = USBSID_LIB, then lib/, then system path
```

`[sid] bases` is ignored for USB. `[device] video` still sets the SID clock (PAL or NTSC), which is
sent to the boards and used for pitch.

## Driver library

SIDwire does not contain a USB driver. Both front ends load the USBSID-Pico driver's shared library
(`libusbsiddrv`, its `USBSID_Manager` C interface) at run time:

- Python: `usbsid.py`, through `ctypes`
- C++ (plugin, app, tests): `cpp/core/src/UsbSidDriver.cpp`, through `dlopen` / `LoadLibrary`

Lookup order:

1. `[usbsid] library` (Python only)
2. `USBSID_LIB` environment variable (full path)
3. `lib/lib`, `lib/bin`, `lib`, `bin` beside `usbsid.py` (Python), or beside the app or plugin binary (C++)
4. library search path (`libusbsiddrv.so`, `libusbsiddrv.dylib`, `usbsiddrv.dll`)

Get a library by building it with `test/ci/build_shared.sh <version> <out_dir>` from the
`USBSID-Pico-driver` repository (needs a C++17 compiler, pkg-config and libusb-1.0; MSYS2 UCRT64 on
Windows), then unpack the archive into `lib/`. Archive layout: `lib/` (`bin/` on Windows),
`include/`, license files and a `VERSION` file. Driver v2.2.0 or newer is required.

Linux needs libusb-1.0 installed and USB permission for the board (udev rule). macOS archives bundle
libusb. Windows archives bundle `libusb-1.0.dll`.

## How it works

Engine and `Flusher` are unchanged: they address SIDs as `base + register`. For USB, logical SID n
sits at `0xD400 + 0x20 * n` (`synth_bases()`), and the transport maps an address back to
`(logical SID, register)`:

```
address -> logical = (address - 0xD400) // 0x20, reg = (address - 0xD400) % 0x20
        -> USBSID_Manager::WriteRing(logical, local_slot * 0x20 + reg, value)
flush   -> USBSID_Manager::FlushAll()
```

- `begin_flush` raises `TransportError` when a board was unplugged. The flusher then marks every
  register dirty and rewrites all of them once the board is back.
- Opening resets all registers and unmutes; closing mutes, resets and releases the boards.
- Python: `UsbSidTransport` in `usbsid.py`. C++: `msid::UsbSidTransport` behind a `UsbSidBackend`
  interface: tests run with a fake backend and no board.
- Plugin USB mode skips the host check, C64U audio stream and local network check,
  and uses lock name `usbsid`: two instances cannot drive the same boards.

## Tests

- Python: `tests/test_usbsid.py` (fake driver library, no libusb), run with `pytest tests`
- C++: `cpp/core/tests/UsbSidTests.cpp`, built with the core:
  ```
  cmake -S cpp -B build -DMSID_BUILD_PLUGIN=OFF
  cmake --build build
  USBSID_LIB=<path to libusbsiddrv> ctest --test-dir build
  ```
  With `USBSID_LIB` set, one test asserts the library loads and every entry point binds. No board is
  needed: opening with none attached must end in a `TransportError`.

## CI

| File | Where | What |
|---|---|---|
| `.github/workflows/app.yml` | GitHub | three stages on Linux, macOS arm64, macOS x86_64, Windows: driver library, then core with C++ and Python tests, then JUCE standalone, VST3 and AU |
| `.gitea/workflows/app.yml` | Gitea | same, without macOS arm64 |
| `.github/workflows/windows.yml` | GitHub | on a `v*` tag: driver DLLs with MSYS2, installer with MSVC |

Each platform runs its own chain: a stage starts when the same platform passed the stage before,
so a platform without a runner holds back only itself. The `release` job still needs every app job.
Gitea ignores
`.github/workflows/` while `.gitea/workflows/` exists: installer workflow runs on GitHub only.
Installer workflow (`Windows`) is disabled in the GitHub fork, a `v*` tag builds no installer there
(`gh workflow enable windows.yml` turns it on again).
Workflows check out driver repository tag `v2.3.0` and build it as version 2.3.0
(`DRIVER_REF`, `DRIVER_VERSION` at the top of each file).

On a `v*` tag a last `release` job attaches every build to the release of that tag, on both hosts,
once all app builds passed.

Built apps: open a run of the App workflow and download `SIDwire-<platform>`. Linux and macOS come
as a `.tar.gz` inside the download. Driver library is already packed beside each binary. Linux
needs system `libusb-1.0`. macOS bundles are signed ad hoc and not notarised, so clear the
quarantine flag first: `xattr -dr com.apple.quarantine SIDwire.app`.

Windows installer: `tools/make_release_windows.ps1 -DriverDir <unpacked windows archive>` (or
`USBSID_DRIVER_DIR`) passes `/DDriverDir` to `tools/windows/sidwire.iss`, which installs
`usbsiddrv.dll` and `libusb-1.0.dll` beside the app and inside the VST3 bundle
(`SIDwire.vst3\Contents\x86_64-win`).

## Troubleshooting

| Message | Cause |
|---|---|
| `cannot load the USBSID driver library` / `USBSID driver library (libusbsiddrv) not found` | library missing: unpack it into `lib/` or set `USBSID_LIB` |
| `the USBSID driver library is too old` | rebuild from driver v2.2.0 or newer |
| `no USBSID-Pico opened` | board not plugged in, wrong serial in the list, or no USB permission (udev rule on Linux) |
| `a USBSID-Pico was unplugged` | board vanished while playing; SIDwire retries and rewrites all registers |
| `address $... is not one of the N USBSID SIDs` | `[usbsid] sids` or a custom base list disagrees with the attached boards |

## Limits

- 6581, 8580 and clone SIDs are played as plain SIDs. FM/OPL (`fmoplsid`) is not used.
- The flusher still batches at `flush_ms` (default 5 ms). USB writes are far quicker than network
  writes: latency comes from that interval and the board's ring buffer.
- Tested without a board in CI. Hardware tests to date: opening, resetting and closing one
  USBSID-Pico2 (3 x 8580) through the library.
