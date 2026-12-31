# SIDwire

<img src="docs/icon.png" alt="SIDwire icon" width="128" align="right">

Play the real SID chips in a Commodore 64 Ultimate from a USB MIDI keyboard on another
computer. The computer works out every SID register value and writes it into the C64's
I/O space over the network, through the Ultimate DMA Service (or the REST API if that's
switched off). Nothing runs on the C64, which just sits at the BASIC prompt.

![How SIDwire works](docs/sidwire-how-it-works.svg)

There are two front ends, and both use the same engine:

- **`bridge.py`**: a Python command-line bridge. It's the prototype, and it's the reference
  that the C++ version is checked against.
- **SIDwire**: a JUCE instrument plugin (VST3 and AU) plus a standalone app, built from
  `cpp/`, for macOS and Windows ([on Windows](#on-windows): the app and the VST3). Up to
  version 0.1.1 it was called SID Bridge (see [the 0.2.0 notes](docs/releases/v0.2.0.md) if
  you have that installed).

Want to play the C64 from a guitar instead? [SIDstring](https://github.com/dantaipan/sidstring)
is SIDwire's sibling: it listens to an electric guitar through an audio interface and plays
each note, bend and slide on the C64U's SIDs, using SIDwire's engine.

![SIDwire: the Play tab, with the arpeggiator running over a chord held on the keyboard](docs/sidwire-plugin.png)

## What it does

- Seven voice modes: **poly** (3 voices per SID, 6 with two, up to 30 with the C64U's split
  UltiSIDs; the oldest note is stolen),
  **mono** (legato), **unison** (every voice, detuned), **octave**, **fifth** and **chord**
  (each note stacked +12 / +7 / +7 and +12), and an **arpeggiator** (1/4 to 1/32 including
  triplets; up, down, up-down, random, as played; 1-3 octaves; gate). The arpeggiator follows
  MIDI clock when it arrives, otherwise the DAW's tempo (plugin) or a BPM setting.
- Split layout: MIDI channel 1 plays SID 1, channel 2 plays SID 2, and so on, each with its own
  patch.
- **24 or 30 voices** if you ask for them: SIDwire can split the C64U's two UltiSIDs into 8 SIDs
  while it is connected (see [Voices](#more-voices-24-or-30)), and then play them as
  [effects](#effects-24-or-30-voices): layers, echo, unison and drift, a filter sweep per note.
- Any MIDI keyboard: a **controller profile** says what its knobs, faders, pads and buttons do
  (see [Your controller](#your-controller-profiles)). Profiles for a generic keyboard and the
  M-Audio Oxygen 49 MKV are included.
- Live control of cutoff, resonance, pulse width, ADSR and volume.
- Pitch bend, a sustain pedal, presets on program change (`presets.toml`), and a panic.
- Velocity: by default each note's sustain level follows how hard you play it. It can also
  drive the master volume instead (set by the first note or chord you play from silence, so
  held notes keep their level), or be switched off (`[engine] velocity`, or the plugin's
  Velocity and Vel Amt controls).
- Pads and buttons can trigger actions: next filter mode, next/previous preset, next waveform,
  panic. With the Oxygen profile, pad 1 steps the filter mode LP → BP → HP → off (set the
  Oxygen's pads to channel 10 first: tap a pad, hold SHIFT and press CHANNEL UP/DOWN).
- Reconnects automatically if the network drops, then rewrites every register.
- Only one bridge can drive a C64U at a time. The script and the plugin share a lock file.

The bridge uses the **Ultimate DMA Service** (C64U menu → Network Settings) by default and
falls back to the REST API when it's off. See [Latency](#latency-what-to-expect).

## USBSID-Pico boards (multiboard)

Instead of a C64 Ultimate, SIDwire can play [USBSID-Pico](https://github.com/LouDnl/USBSID-Pico) boards
over USB. Every attached board is opened and their SIDs are played as one list (board order = SID
order: two boards with two SIDs each give four SIDs, and voice modes and split layout use all of
them). There is no network and no host lock; boards are the device.

```
bridge.py --list-usbsid                  # open the boards, show their SIDs (6581 / 8580), exit
bridge.py --usbsid                       # play every attached board
bridge.py --usbsid SERIAL1,SERIAL2       # only these boards, in this order
```

Or set `[device] transport = "usbsid"` and the `[usbsid]` table in `config.toml` (`serials`, `sids`,
`library`). `[sid] bases` is ignored for USB.

Both front ends load USBSID-Pico's driver library (`libusbsiddrv`, its `USBSID_Manager` C interface) at
run time. Unpack a driver library archive into `lib/` beside `bridge.py` (or beside the app, or into
the VST3 bundle), or point to it with `[usbsid] library` (Python) or `USBSID_LIB` (both).
`test/ci/build_shared.sh` in the driver repository builds an archive for Linux, macOS and Windows.
Windows installer ships those DLLs. Linux needs libusb-1.0 installed; macOS archives bundle it. In
plugin or app, pick **USB** beside *Send via* on the Setup tab (**More settings** opens by itself for a
board attached when Setup opens): its address field holds board serials (empty = every board). The driver is GPLv3-or-later and SIDwire is AGPLv3; GPLv3 section 13 allows
combining both. Details and troubleshooting:
[docs/usbsid.md](docs/usbsid.md).

## Latency: what to expect

Short version: playing live through the C64U's own audio output feels like a hardware synth
over MIDI, about 4 ms behind your key. **Stream C64U audio** is for recording and monitoring
in a DAW, not for tight live playing: it adds about 20 ms.

All numbers were measured on a C64 Ultimate with two 6581s, on wired Ethernet; the details are
in `NOTES.md`.

| Step | Typical time | Notes |
|---|---|---|
| A SID register write reaches the chip | **≈ 1 ms** over the DMA service, **≈ 7 ms** over HTTP | HTTP is limited by the C64U's web server, not the network; Wi-Fi vs Ethernet made no difference to it |
| Note on → the SID plays it (C64U's audio out) | **≈ 4 ms** over DMA, ≈ 6 ms over HTTP | Measured with the C64U's audio out cabled into an audio interface. About 1 note in 10 takes 33 ms longer: see [the SID's envelope](#the-sids-envelope-delay) |
| Note on → sound in the C64U's network audio stream | **≈ 6 ms** (DMA) | The stream carries the sound about 2 ms after the audio out. The Python bridge and the C++ engine (plugin and app) measure the same |
| **Stream C64U audio** in the plugin | adds a **≈ 20 ms** buffer on top | So DAW monitoring of the C64 is roughly 25–30 ms behind the key. On Windows the audio output matters most: see [On Windows](#on-windows) |
| Turning a knob → the new value on the chip | usually a few ms; **25 ms** worst case | Worst case = both SIDs' cutoff changed every millisecond for 3 s (DMA) |

Things that affect it:

- **Use the DMA service.** It's on by default and SIDwire says "via DMA" when it's in use.
  Switch it on in the C64U menu → Network Settings → Ultimate DMA Service.
- **In a DAW**, notes from a track go out when the host processes its audio block, so add up to
  one buffer (e.g. 512 samples ≈ 11 ms at 48 kHz). Playing straight from your keyboard via
  **Notes in** avoids that.
- **Timing jitter:** notes are timed on the computer and sent over the network, so expect a
  few ms of jitter. The arpeggiator measured 250 ms steps at 249.5 ms on average (sd 15 ms).
  Very fast sequences (steps of 20 ms or less) can show the occasional 70–120 ms hiccup from
  the C64U's network handling, so frame-exact chip tricks aren't what this is for.
- **Recording the C64 into a DAW** with Stream C64U audio: the recorded track is late by the
  stream delay. SIDwire doesn't report a latency to the host yet, so nudge the recorded
  audio earlier by about 25–30 ms, or record the C64U's analog output instead.

### The SID's envelope delay

A SID starts a note's attack only when its envelope's internal rate counter reaches the attack
rate. If the rate before the note was slower (the release of the last note), the counter is
usually already past that point and has to go all the way round first: up to 33 ms. With the
default patch (attack 0, release 4) that used to hold back nearly every note: note on → audio
out measured 37 ms on 31 of 32 notes.

SIDwire now sets a voice's release to 0 once its last note has died away, and puts the patch's
release back in the same write as the next note's gate, just after it. Release tails sound as
before, and the same test measures 4 ms. (`[engine] park_release = false` in `config.toml`
turns this off in the Python bridge.) What it can't fix:

- **A voice played again before its release is over** still waits. That's a fast mono line or
  arpeggio on one voice: 5 notes a second with release 4 measured ≈ 38 ms. Poly playing gives
  each new note the voice released longest ago, so it mostly gets a rested one.
- **About 1 note in 10 with attack 0.** Attack 0 and release 0 share the chip's fastest rate,
  and a gate that lands on the counter's last step seems to miss it. With attack 1 or slower,
  none of 48 notes waited.

## Getting the code

```sh
git clone --recursive https://github.com/dantaipan/sidwire.git
# already cloned without --recursive?  git submodule update --init   (JUCE, for the plugin)
```

## Python bridge

```sh
python3.12 -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/python bridge.py --list-ports
.venv/bin/python bridge.py --ui            # play; Ctrl-C = panic + quit
.venv/bin/python bridge.py --split --preset "Saw Bass"
.venv/bin/python bridge.py --find          # look for C64 Ultimates on your network
.venv/bin/python bridge.py --sids          # what the C64U has mapped
.venv/bin/python bridge.py --http          # REST API instead of the DMA service
.venv/bin/python bridge.py --list-profiles # controller profiles; --profile NAME|PATH to pick one
.venv/bin/python -m pytest                 # 139 tests
```

Settings live in `config.toml` (C64U address, SID addresses, the controller profile, sound
and velocity options). Put your own changes in `config.local.toml` (same format, read on top,
kept out of git), for example `[device] host = "192.168.1.64"`. With no address set,
`bridge.py` searches the network and uses the C64U if it finds exactly one.

## Plugin and standalone app

```sh
cd cpp
cmake --preset release && cmake --build --preset release   # also installs the AU/VST3
ctest --preset release                                     # core + parity + plugin tests
```

The build produces `cpp/build/release/plugin/SidBridge_artefacts/Release/{VST3,AU,Standalone}`.
A Release build copies the AU and VST3 into `~/Library/Audio/Plug-Ins`.

To use it:

1. Load **SIDwire** as an instrument (or open the standalone app). The first time, it opens
   on **Setup**:
   - **Your C64 Ultimate**: it searches your network by itself (**Find** does it again) and
     connects when it finds one. You can also type the address. "More settings" has the
     network password, SID addresses, DMA or HTTP, and PAL or NTSC.
   - **Can't reach the C64U, though it's on?** macOS asks once whether SIDwire (or your DAW,
     for the plug-in) may use the local network, and a macOS upgrade can reset that answer.
     SIDwire checks this when it can't connect: Setup then says that macOS is blocking it, and
     **Open Settings** takes you to System Settings → Privacy & Security, where **Local
     Network** has a switch for it.
   - **SID addresses** is empty by default, which means Auto: SIDwire asks the C64U which SIDs
     it has mapped (in its "SID Addressing" settings) and plays exactly those. One SID gives 3
     voices, two give 6, and so on. The empty field shows the addresses in use,
     and its tooltip says what is at each one. If the C64U's settings can't be read, SIDwire
     uses $D400 and $D420 and says so at the bottom of Setup. You can also type addresses
     yourself, e.g. `D400,D420`.
   - **Real and emulated SIDs mix**: SIDwire doesn't mind whether an address is answered by a
     chip in a socket or by an UltiSID (the C64U's emulated SID). Map socket 1 to $D400 and
     UltiSID 1 to $D420, for example, and each plays half the voices; with the split layout,
     channel 1 plays the real chip and channel 2 the UltiSID. A socket and an UltiSID mapped
     to the same address both play every note on it, layered.
   - **No chips in the sockets?** Auto plays the UltiSIDs, so SIDwire works fully with the
     C64U's emulated SIDs alone. An empty socket (the C64U shows "None" as its detected chip)
     is skipped, unless nothing else is mapped.
   - **Voices** (under "More settings"): **As mapped** plays the SIDs above. **24 voices** and
     **30 voices** set the C64U up for more; see [More voices](#more-voices-24-or-30).
   - **Your keyboard**: pick your controller's **Profile**. **Notes in** can open a keyboard
     directly (lowest latency in the standalone app; host MIDI is then ignored). **Controls in**
     is a second input for knobs and buttons; "Auto" uses the one named in the profile.
   - **How you play** (optional): poly or split layout, poly or mono voices, which SID the
     knobs change, and your own presets file. In the standalone app also the **Audio output**
     (only used by Stream C64U audio), and the window's colour **Theme** (C64 by default; the
     app and the plug-ins share it).
   In the standalone app, an empty **Notes in** ("Auto") opens the keys port named in the
   profile; there is no separate Options / Audio-MIDI dialog.
   When it's connected, **Start playing** takes you to the **Play** tab. From then on it opens
   on Play.
2. **Play** has the preset bar and the sound in four sections: oscillator (light two waveforms
   to combine them), filter (LP / BP / HP, none = off), envelope (with the real times), and
   output (volume and velocity). The **Voice mode** bar below picks poly, mono, unison,
   octave, fifth, chord or arp (rate, pattern, octaves, gate and tempo appear for arp). The knobs are ordinary automatable parameters: MIDI CCs, your
   controller and presets move them too, so the host can record them.
   The **Keyboard** at the bottom shows every note in play: keys held on any input (your MIDI
   keyboard, the DAW, a click, typing) in green, and the notes the SIDs add (chord, octave,
   fifth, arpeggio steps, notes held by the sustain pedal) in a lighter green. Click a key to
   play it; the lower on the key, the louder.
   **Typing** (standalone app): the Mac's keyboard plays notes, in the layout Logic ("Musical
   Typing") and Ableton ("Computer MIDI Keyboard") use. The letters show on the keys:

   ```
    W E   T Y U   O P        black keys
   A S D F G H J K L ; '     white keys: C up to the F an octave higher
   Z / X  octave down / up     C / V  velocity down / up     Tab  sustain pedal
   ```

   It starts at middle C (C4) with velocity 100; the octave and velocity show under
   "KEYBOARD". In a DAW, use the DAW's own typing keyboard instead: it sends the plug-in MIDI.
3. **MIDI learn**: right-click a knob, a filter or waveform button, a preset arrow, or Silence,
   choose "MIDI learn...", and move a control on your keyboard. It's saved to your own copy of
   the profile ("... (mine)") and works straight away. The small label under each knob shows
   what controls it; "Forget" in the same menu removes it.
4. **Silence** stops every note on the C64 at once (the volume comes back with the next note):
   for a note stuck because its note-off got lost.
5. **Stream C64U audio** plays the C64U's network audio stream out of SIDwire, so you hear
   the real SIDs through your audio interface and a DAW can record them on the plugin's track.
   It adds roughly 20 ms on top of the C64U's own output, so for playing live the C64U's
   audio out is snappier. The C64U streams to one app at a time: this takes the stream over
   from any other.

Without **Stream C64U audio** the plugin's own output is silent: the sound comes out of the C64U.

**About SIDwire** (version and licensing): click the "SIDwire" title or the "Made with
JUCE" footnote on Setup; in the standalone app also SIDwire menu → About SIDwire.

**Updates:** the standalone app asks GitHub once a day whether a newer release is out (it can
be switched off in About) and has SIDwire → Check for Updates…; the plugin checks only when
you press "Check for updates" in About. Nothing is sent beyond a request for the latest
release of [dantaipan/sidwire](https://github.com/dantaipan/sidwire/releases).

### More voices: 24 or 30

The C64U has two UltiSIDs (emulated SIDs), and its "UltiSID Range Split" setting can split each
into four independent SIDs, each with its own filter. **Voices** (Setup → More settings) uses that:

![SIDwire's Setup tab with More settings open: the network password, the SID addresses, and Voices set to 24](docs/sidwire-setup.png)

| Voices | SIDs | What SIDwire sets in the C64U's SID Addressing |
|---|---|---|
| **As mapped** (the default) | whatever the C64U maps | nothing |
| **24 voices** | 8 UltiSIDs, $D400 to $D4E0 | the sockets unmapped, UltiSID 1 at $D400 and 2 at $D480, Range Split 1/4 (A5,A6) |
| **30 voices** | the two sockets at $D440 / $D460, then 8 UltiSIDs, $D480 to $D560 | the sockets at $D440 and $D460, UltiSID 1 at $D480 and 2 at $D500, Range Split 1/4 (A5,A6) |

The SIDs sit side by side with no gap, so SIDwire sends one DMA write for every SID a change touches,
not one per SID. While SIDwire plays 30 voices, the real chips are at $D440 / $D460, not $D400.

- **The C64U is only borrowed.** SIDwire changes these settings when it connects. It never saves
  them to flash, and it puts back what it changed when it disconnects, quits, or you go back to
  As mapped. If it can't (it was force-quit, or the C64U was off the network), it does so on its
  next connect, and a power cycle of the C64U undoes them too. It changes nothing else, mixer
  included.
- **Poly** spreads notes over every voice. In **split** layout each SID gets a MIDI channel:
  channels 1 to 8 (24) or 1 to 10 (30), and "Knobs and pads change" lists every SID. A profile
  that ignores a channel's notes (the Oxygen ignores channel 10, its pads) leaves that SID unplayed.
- **The mixer**: the C64U's Audio Mixer has one volume and pan per UltiSID, so the four parts of an
  UltiSID share them. With 30 voices the real chips sound a little different from the UltiSIDs
  (and are panned as your mixer has them).
- **Unison** voice mode plays every voice on the note, so 8 or 10 SIDs would add up past what the
  C64U's mix can take. SIDwire turns each SID down in Unison (8 SIDs: volume 15 plays as 5, 10 SIDs
  as 4) so it peaks about as 2 SIDs do; the Volume knob still shows your patch's value.
- **Knob sweeps** write to every SID in one DMA write, so notes are as quick with 30 voices as with
  6, knob moving or not (about 60 ms from key to sound with the C64U's audio streamed back).
- **No thumps.** A SID thumps when its volume, filter mode or filter routing changes (the 6581's
  DC, which the UltiSIDs copy), and 8 or 10 SIDs changing together added up to a full-scale thump:
  a preset with another filter mode, Silence, connecting, an effects change. SIDwire changes those
  registers one SID at a time. A SID that isn't sounding moves its volume a step at a time and
  switches its filter at volume 0, where it can't be heard; a sounding SID takes a new volume at
  once and dips for about 40 ms to take a new filter mode.
- The C64U's own SID player can set up the SIDs for a tune ("SID Player Autoconfig"): play SID
  files on the C64U while SIDwire is disconnected.

### Effects (24 or 30 voices)

With 8 SIDs or more in Poly layout, an **Effects** button appears on Play. It opens a panel over the
sound cards: four effects that use what one SID can't do for another, a filter, volume and sound
of its own. They work with every voice mode (arpeggiator included), and each is a plugin parameter
a DAW saves and automates.

![The Effects panel at 24 voices: two layers, one echo repeat, 2-voice unison with drift and the filter sweep, with a C major chord held across the layers and the echo](docs/sidwire-effects.png)

- **Layers (1 to 4):** every note plays on each layer, a group of SIDs with its own sound, transpose,
  detune and level. Layer 1 plays the preset at the top, and the knobs change it. Each other layer
  plays a preset of its own, or "Same as layer 1", which follows every change to layer 1: a second
  layer at +12 is the same sound an octave up, at +7 a fifth, at +5 cents a thicker one.
- **Echo (up to 3 repeats):** layer 1 plays again on SIDs of its own, a 1/4, 1/8, dotted 1/8, 1/8
  triplet or 1/16 later (the arpeggiator's tempo, the host's or MIDI clock's). Feedback sets each
  repeat's level against the one before, Darken how far the filter closes by the last.
- **Unison and drift:** 2 or 3 detuned voices per note (Spread: cents from lowest to highest).
  They start together, so each SID plays them quieter (volume 15 as 8 with 2 voices, as 5 with 3):
  a note peaks like one voice, and a chord of them like the same chord without unison. Drift puts each SID a little out of tune and a little
  brighter or darker than the next, the same every time, like an analog polysynth.
- **Filter sweep:** each note opens the filter and lets it fall back to the cutoff (Amount, Decay).
  Needs the filter on (LP, BP or HP).

The SIDs are shared out under the panel, for example "Layer 1: 4 SIDs, 12 notes · Layer 2: 3 SIDs,
9 notes · echo: 1 SID, 3 notes each". Echo repeats take one SID each, the layers share the rest.
Unison and the filter sweep give each note a SID of its own, so a layer then plays as many notes
at once as it has SIDs. Changing the number of layers or repeats, or turning unison or the sweep
on or off, ends the notes that sound; everything else changes as you play. The voice tiles are
headed by layer and echo. The Python bridge (`bridge.py`) has none of the effects.

### On Windows

SIDwire runs on Windows 10 and 11 (x64): the standalone app and the VST3 plug-in (there's no
AU on Windows). `SIDwire-<version>-Setup.exe` from the
[releases](https://github.com/dantaipan/sidwire/releases) installs both:

- The app goes in `Program Files\SIDwire`, with a Start menu entry, and the plug-in in
  `Common Files\VST3`. Rescan plug-ins in your DAW.
- The installer isn't signed yet, so SmartScreen may say it "protected your PC": click
  **More info**, then **Run anyway**.
- It adds a Windows Firewall rule so the app can receive the C64U's audio (**Stream C64U
  audio**, over UDP); uninstalling removes it. In a DAW the plug-in runs inside the DAW: if
  Windows asks whether the DAW may use the network, allow it on private networks.
- **A MIDI port may open in only one program at a time** (Windows 11's newer MIDI service
  shares ports; older drivers don't). A port another program has shows in Setup as "in use by
  another app"; close it there and SIDwire picks it up within a few seconds. In a DAW, leave
  the keyboard to the DAW and use "From the host / app".
- **Stream C64U audio plays best through ASIO.** On a Scarlett 2i2 it arrives 29 ms after
  the C64U's own audio output through ASIO at 128 samples, and 168 ms after it through Windows
  Audio. So on its first run the app picks your default output's own ASIO driver (Focusrite
  USB ASIO for a Focusrite, say) at 128 samples, if it has one. Setup's **Audio output** lists
  the Windows Audio outputs and the ASIO drivers, so you can change it.
- Settings and profiles live in `%APPDATA%\SIDwire`.

To build it: Visual Studio 2022 (or its Build Tools) with the C++ workload, and CMake.
Configuring downloads Steinberg's ASIO SDK and checks its hash (`-DMSID_ASIO=OFF` builds
without ASIO).

```powershell
cd cpp
cmake --preset win-release; cmake --build --preset win-release; ctest --preset win-release
```

`bridge.py` is macOS only.

## Releasing

`tools/make_release.sh` builds the app, the AU and the VST3 universal (Apple Silicon + Intel),
signs them with Developer ID (hardened runtime), notarizes and staples them, and makes
`dist/SIDwire-<version>.dmg`, also signed, notarized and stapled. It needs a
"Developer ID Application" certificate and notarytool credentials (see the script). The
version is the CMake project version in `cpp/CMakeLists.txt`. Publish the disk image as GitHub
release `v<version>` with notes from `docs/releases/`; the update checker looks there.

For Windows, pushing the `v<version>` tag is enough: the Windows workflow
(`.github/workflows/windows.yml`) builds `SIDwire-<version>-Setup.exe` with
`tools/make_release_windows.ps1` (Inno Setup) and attaches it to the release, adding its
SHA-256 to the notes. The macOS app picks the disk image and Windows the installer.

## Licence

GNU AGPL 3.0 or later (see LICENSE). The plugin and app are built with
[JUCE](https://juce.com), whose modules are dual-licensed under the
[GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html) and the commercial
[JUCE licence](https://juce.com/legal/juce-9-licence/); SIDwire uses JUCE under the AGPL.
On Windows it is also built with Steinberg's ASIO SDK, used under its GPLv3 option. ASIO is a
registered trademark of Steinberg Media Technologies GmbH.

## Your controller: profiles

A controller profile is a small TOML file that describes one MIDI keyboard or controller:
its MIDI ports, which channel the keys use, the pitch-bend range, and a `[[control]]` entry for
each knob, fader, wheel, pedal, pad or button. `profiles/generic.toml` explains every option at
the top; copy it to start your own. Both the Python bridge and the plugin read the same files.

```toml
name = "My keyboard"

[keys]
channel = 0                 # 0 = any channel
ignore_channels = [10]      # e.g. pads on channel 10 never play notes

[[control]]                 # an ordinary knob sending CC 74
cc = 74
param = "cutoff"

[[control]]                 # an endless knob on a second "DAW" port
port = "controls"
cc = 16
mode = "relative-signed"
param = "resonance"

[[control]]                 # a pad
note = 36
channel = 10
action = "preset_next"
```

- To see what your controller sends: `.venv/bin/python bridge.py --monitor`.
- **Python bridge:** put the file in `profiles/` and set `[controller] profile = "<name>"` in
  `config.toml`, or pass `--profile path/to/file.toml`.
- **Plugin / app:** Profile → "Open profiles folder..." opens
  `~/Library/Application Support/SIDwire/Profiles` (with the built-ins as examples). Files
  there show up in the Profile box. A file with a built-in's name replaces that built-in.
- A mistake in a profile names the file and the line. The plugin then falls back to the generic
  profile and says why in its status line.

## Layout

| Path | What |
|---|---|
| `sid.py`, `transport.py`, `engine.py`, `bridge.py` | Python: SID model, HTTP transport and flusher, engine, CLI |
| `presets.toml`, `config.toml` | Patches; bridge settings |
| `profiles/`, `profiles.py` | Controller profiles (built into the plugin too) and their reader; `tests/profiles/test-all.toml` exercises every option |
| `cpp/core` | C++ port of the engine (no JUCE), with Catch2 tests |
| `cpp/core/tests/vectors` | Golden vectors from `tools/gen_vectors.py`. The C++ engine must reproduce the Python engine's register writes byte for byte |
| `cpp/plugin` | JUCE plugin: `BridgeController` (threads, params, lock), processor, editor, headless tests |
| `listen.py` | Records and analyses the C64U's audio stream, for checking sound without ears |
| `tools/e2e_latency.py` | End-to-end test: virtual MIDI → bridge or plugin → C64U → recorded audio |
| `probe.py`, `bench.py` | Phase 0 and 2 hardware probes and benchmarks |
| `NOTES.md` | Confirmed API details, measurements, gotchas |
| `PLAN.md` | The phased plan, its status, and future enhancements |

After changing the Python engine, regenerate the vectors with
`.venv/bin/python tools/gen_vectors.py`. `pytest` fails if you forget.
