SIDwire for Windows
===================

Play the real SID chips in a C64 Ultimate from a MIDI keyboard or your DAW.

What was installed
------------------
- The app: Start menu > SIDwire.
- The VST3 plug-in (if you ticked it): C:\Program Files\Common Files\VST3\SIDwire.vst3.
  Rescan plug-ins in your DAW; SIDwire is an instrument.
- A Windows Firewall rule that lets the SIDwire app receive the C64U's audio
  ("Stream C64U audio"). Uninstalling SIDwire removes it again.

Before you start
----------------
- The C64 Ultimate must be on the same network as this PC, with
  C64U menu > Network Settings > Web Remote Control switched on, and preferably
  Ultimate DMA Service too (faster; without it SIDwire uses the REST API).
- SIDwire opens on its Setup tab and searches the network for your C64U by itself.
- In a DAW, the plug-in runs inside the DAW: if Windows asks whether your DAW may use
  the network, allow it on private networks, or "Stream C64U audio" stays silent.

MIDI keyboards
--------------
On Windows a MIDI port may open in only one program at a time (Windows 11's newer MIDI
service shares ports; older drivers don't). If SIDwire shows a port as "in use by another
app", close it in the other program (or quit it). In a DAW, the
simplest is to leave the keyboard to the DAW and choose "From the host / app" as
SIDwire's notes port: the DAW passes its MIDI on to the plug-in.

Windows SmartScreen
-------------------
This version isn't signed yet, so Windows may say it "protected your PC" the first
time. Click "More info", then "Run anyway".

More: https://github.com/dantaipan/sidwire

SIDwire is free software under the GNU AGPL 3.0 or later. It is built with JUCE
(https://juce.com), used under the AGPLv3.
