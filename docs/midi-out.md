# MIDI out to a USBSID-Pico

Send via "MIDI" plays a USBSID-Pico through its USB MIDI port instead of writing SID registers.
SIDwire leads: it allocates voices and sends each note on the channel of its SID. The board
firmware plays what it receives.

## How it works

- Channel n plays SID n, for three SIDs. Configure the board so channels 1 to 3 reach SID 1 to 3.
- Patch changes (waveform, ADSR, pulse width, cutoff, resonance, volume, filter mode and routing)
  go out as CCs, only when a value changes.
- On connect, SIDwire reads the board's live CC map over SysEx (page 0 to 3 dump). It uses the
  firmware default map when the board does not answer within 1.5 seconds. The status line says
  which one is in use.

## Handled by

Two switches under More settings choose who does the work:

| Feature | SIDwire | USBSID-Pico |
|---|---|---|
| Arpeggio | SIDwire steps the notes and sends each one | Held notes go to the board, which arpeggiates. SIDwire sends enable, mode, rate and octave CCs plus MIDI clock |
| Pitch bend | SIDwire applies its bend range and sends the result | Raw 14-bit bend goes to the board, which applies its own range |

SIDwire is the default for both. Modulation has no switch: the wheel follows the active profile.

## Known gaps

- Bend range: the firmware has no CC, RPN or NRPN for it. Only a full SysEx patch load sets it,
  which replaces the whole patch. SIDwire mode compensates for a 2 semitone range. Board mode
  uses whatever range the board has.
- Board arp octaves: SIDwire sends N octaves as N-1 extra repeats (firmware CC values 21, 64, 106,
  127). This follows the firmware source and is not yet confirmed on hardware.
- Board arp tempo: the board follows MIDI clock only after Start and with pulses at least every
  500 ms. SIDwire sends Start and 24 pulses per quarter note at its tempo from a separate thread.
  Without clock the board free-runs in steps per second and rate names do not apply.
- Board arp and voice modes: layers, unison and effects do not apply. All held notes go to one
  channel, the first part's input channel (channel 1 for omni). The engine runs in poly while
  the board arpeggiates.
- A preset that sets poly while the voice mode parameter says arp counts as arp while board arp
  is on.
- Turning board arp off sends ARPE 0 and then all notes off on the arp channel. The firmware may
  apply all notes off to every channel.
- CC map read: the 53 byte SysEx reply is assumed to arrive whole. A MIDI backend that splits
  SysEx messages makes SIDwire fall back to the default map.
- Only three SIDs play in MIDI mode. Voices 24 and 30 and the Effects panel need a C64
  Ultimate.
- No automated test opens a real MIDI port: opening the port, the CC map read, notes, arp CCs
  and clock are checked by hand on a board only.
- The instance lock file name comes from the port name. Characters Windows does not allow in
  file names are not replaced yet.
