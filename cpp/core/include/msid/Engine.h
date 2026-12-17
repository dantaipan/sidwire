// MIDI engine: MIDI events -> SidState edits. C++ port of engine.py; the golden
// vectors (core/tests/vectors, made by tools/gen_vectors.py) hold the two to the
// same register writes.
#pragma once

#include "msid/Flusher.h"
#include "msid/Profile.h"

#include <array>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace msid {

enum class Param { PulseWidth, Cutoff, Resonance, Attack, Decay, Sustain, Release, Volume };
constexpr int kNumParams = 8;
constexpr double kVelocityChordS = 0.04;   // velocity "volume": notes this close to the one that set it are one chord
constexpr int kVelocityMinVolume = 4;
constexpr double kUnisonSids = 2.5;        // unison over more SIDs plays each quieter: the peak of about this many      // ... and a soft note never takes the volume below this (0-2 is near silent)
const char* paramName (Param);
std::optional<Param> paramFromName (const std::string&);
int paramMax (Param);

/// Waveform names in program-change order (tri, saw, pulse, noise, combos).
const std::vector<std::string>& waveformNames();
std::optional<int> waveformBits (const std::string& name);
const std::vector<std::string>& filterModeNames();
std::optional<int> filterModeBits (const std::string& name);
/// Voice modes (engine.py VOICE_MODES): poly mono unison octave fifth chord arp.
const std::vector<std::string>& voiceModeNames();
const std::vector<std::string>& arpRateNames();      // 1/4 1/8 1/8T 1/16 1/16T 1/32
const std::vector<std::string>& arpPatternNames();   // up down up-down random "as played"

struct Patch
{
    std::string name = "init";
    std::string waveform = "pulse";
    int pulseWidth = 2048, attack = 0, decay = 9, sustain = 10, release = 4;
    std::string filterMode = "lp";
    bool filterVoices = true;
    int cutoff = 2047, resonance = 0, volume = 15;

    int& get (Param p);
    int get (Param p) const { return const_cast<Patch*> (this)->get (p); }
};

/// A partial patch: only the keys that are set are applied (presets, program changes).
struct PatchUpdate
{
    std::optional<std::string> name, waveform, filterMode;
    std::optional<int> pulseWidth, attack, decay, sustain, release, cutoff, resonance, volume;
    std::optional<bool> filterVoices;

    static PatchUpdate full (const Patch&);
    bool hasAdsr() const { return attack || decay || sustain || release; }
};
using Preset = PatchUpdate;

/// presets.toml ([[preset]] tables). Throws std::runtime_error on unknown keys / values.
std::vector<Preset> parsePresets (const std::string& tomlText, const std::string& sourceName = "presets");
std::vector<Preset> loadPresets (const std::string& path);   // empty if the file is missing

/// Effects for many SIDs (Voices 24 / 30): they use what one SID can't do for another, its own
/// filter, volume and patch. C++ only (engine.py has none of this); all off = the engine as before.
struct LayerFx
{
    int preset = -1;           // -1: the same sound as layer 1 (follows it); else a preset index
    int transpose = 0;         // semitones
    int detune = 0;            // cents
    double level = 1.0;        // 0..1 of the patch volume
    bool operator== (const LayerFx& o) const
    {
        return preset == o.preset && transpose == o.transpose && detune == o.detune && same (level, o.level);
    }
    static bool same (double a, double b) { return ! (a < b) && ! (b < a); }
};

struct Effects
{
    int layers = 1;                    // 1-4: every note plays on each layer's SIDs
    std::array<LayerFx, 4> layer {};
    int echoRepeats = 0;               // 0-3: layer 1 again on SIDs of its own, later and quieter
    std::string echoTime = "1/8";      // echoTimeNames()
    double echoFeedback = 0.5;         // each repeat's level against the one before
    double echoDarken = 0.3;           // 0..1: how far the cutoff drops by the last repeat
    int unisonVoices = 1;              // 1-3 voices per note, on one SID of its own (>1)
    int unisonSpread = 14;             // cents, lowest voice to highest
    double drift = 0.0;                // 0..1: a fixed small detune and cutoff offset per SID
    bool filterEnv = false;            // a filter sweep per note, on a SID of its own
    double envAmount = 0.5;            // 0..1 of the room above the cutoff
    double envDecay = 0.4;             // seconds, to almost back at the cutoff
    bool operator== (const Effects& o) const
    {
        auto same = LayerFx::same;
        return layers == o.layers && layer == o.layer && echoRepeats == o.echoRepeats && echoTime == o.echoTime
            && same (echoFeedback, o.echoFeedback) && same (echoDarken, o.echoDarken) && unisonVoices == o.unisonVoices
            && unisonSpread == o.unisonSpread && same (drift, o.drift) && filterEnv == o.filterEnv
            && same (envAmount, o.envAmount) && same (envDecay, o.envDecay);
    }
};

constexpr int kEffectsMinSids = 8;
const std::vector<std::string>& echoTimeNames();    // 1/4 1/8 1/8. 1/8T 1/16
double echoBeats (const std::string& name);         // 1/8. -> 0.75

/// Which SIDs (indices) each layer and each echo repeat gets: repeats take one SID each from the
/// end, the layers share the rest (the first ones get any spare). Empty when a layer would get none.
struct SidBudget
{
    std::vector<std::vector<int>> layers;
    std::vector<int> taps;
};
std::optional<SidBudget> sidBudget (int nSids, int layers, int repeats);

struct EngineConfig
{
    std::string mode = "poly";      // voice mode: voiceModeNames()
    double unisonDetune = 8;        // cents
    std::string arpRate = "1/16", arpPattern = "up";
    int arpOctaves = 1;
    double arpGate = 0.5;           // of a step
    double bpm = 120;               // when no MIDI clock arrives
    std::string layout = "poly";    // poly | split
    bool legato = true;
    bool hardRestart = false;
    bool muteAfterRelease = true;   // zero a voice's frequency once its release is over (6581 leak hum)
    bool parkRelease = true;        // ... and its release rate, put back by the next gate-on (6581 ADSR delay; engine.py)
    std::string velocity = "sustain";   // off | sustain | volume (see engine.py)
    double velocityAmount = 1.0;        // 0..1: scale = 1 - amount * (1 - velocity/127)
    Patch patch;
    std::vector<std::string> waveformPrograms = waveformNames();
    Profile profile = genericProfile();   // the controller: channel, bend range, CC/note/bend mapping
    int knobsTarget = 0;            // controls-port params and actions go to: 0 = all parts, n = part n
    std::vector<std::string> filterCycle { "lp", "bp", "hp", "off" };   // filter_mode_next steps
};

struct MidiEvent
{
    enum class Type { NoteOn, NoteOff, ControlChange, PitchBend, ProgramChange, Clock, Start };
    Type type = Type::NoteOn;
    int channel = 0;   // 0-15
    int data1 = 0;     // note / controller / program / bend (-8192..8191)
    int data2 = 0;     // velocity / value

    static MidiEvent noteOn (int ch, int note, int vel) { return { Type::NoteOn, ch, note, vel }; }
    static MidiEvent noteOff (int ch, int note) { return { Type::NoteOff, ch, note, 0 }; }
    static MidiEvent cc (int ch, int num, int val) { return { Type::ControlChange, ch, num, val }; }
    static MidiEvent bend (int ch, int pitch) { return { Type::PitchBend, ch, pitch, 0 }; }
    static MidiEvent program (int ch, int prog) { return { Type::ProgramChange, ch, prog, 0 }; }
    static MidiEvent clock() { return { Type::Clock, 0, 0, 0 }; }
    static MidiEvent start() { return { Type::Start, 0, 0, 0 }; }
};

struct Slot
{
    int sid = 0, voice = 0;
    std::optional<int> note;   // assigned (sounding or releasing)
    bool gated = false;
    long long onTime = 0, offTime = 0;
    double offAt = 0;          // clock time of the note-off (seconds, for muteAfterRelease)
    bool parked = true;        // release set to 0 while it rests (parkRelease); a note-on restores it
    double vel = 1.0;          // velocity scale of the note (velocity "sustain")
    double offset = 0.0;       // semitones above the note: a stack interval or unison detune
};

struct Part
{
    enum class Role { layer, echo };
    int index = 0;
    Role role = Role::layer;
    int layer = 0;             // layer index, or the echo repeat (1..)
    bool follows = false;      // takes layer 1's sound (echo repeats, "same as layer 1" layers)
    int transpose = 0;         // semitones (layers)
    double detune = 0.0;       // semitones (layers)
    double level = 1.0;        // volume scale (layers, echo repeats)
    double darken = 0.0;       // cutoff scale down (echo repeats)
    int channel = 0;           // 1-16, 0 = omni
    std::vector<int> sids;
    std::vector<Slot> slots;
    Patch patch;
    double bend = 0.0;
    bool pedal = false;
    std::set<int> heldByPedal;
    std::vector<int> monoStack;
    bool muted = false;
    std::array<std::optional<double>, kNumParams> norm {};   // fractional encoder positions
    double vel = 1.0;          // velocity scale of the note that set the volume (velocity "volume")
    double velAt = -std::numeric_limits<double>::infinity();   // when that note came (a chord's later notes can still raise it)
    int presetIndex = -1;      // last preset selected (preset_next / preset_prev)
    std::vector<std::pair<int, int>> arpNotes;   // held (note, velocity), in order
    bool arpRunning = false;
    int arpIndex = -1;
    double arpNext = 0;
    std::optional<double> arpGateOff;
    int arpPulse = 0;
    uint64_t arpRng = 1;
};

class Engine
{
public:
    Engine (Flusher& fl, EngineConfig cfg, std::vector<Preset> presets = {});

    void initChip();
    void applyPatch (Part& part, const PatchUpdate& patch, bool force = false);
    const Preset* selectPreset (Part& part, int index);
    const Preset* selectPreset (Part& part, const std::string& name);   // throws std::out_of_range

    Part* partFor (int channel);
    /// A MIDI message from the notes port (keys) or the controls port (knobs / buttons).
    void handle (const MidiEvent& e, Port port = Port::Notes);

    void noteOn (int note, int velocity, Part& part);
    void noteOff (int note, Part& part);
    void pitchBend (int pitch, Part& part);
    /// A CC from the notes port (channel0 = 0-15, -1 = any).
    void controlChange (int cc, int value, Part& part, int channel0 = -1);
    void setPedal (Part& part, bool down);
    void programChange (int program, Part& part);
    /// Change the voice mode while running; sounding notes are released first.
    void setVoiceMode (const std::string& mode);
    const std::string& voiceMode() const { return vmode; }
    std::string cycleVoiceMode();
    void setArp (const std::string& rate, const std::string& pattern, int octaves, double gate, std::optional<double> bpm = {});
    void setBpm (double bpm);
    double bpm() const { return tempo; }
    /// Replace the controller profile while running (MIDI learn). Notes keep playing.
    void setProfile (const Profile& p);
    /// Next filter mode in filterCycle for the knob target parts; returns it.
    std::string cycleFilterMode();
    void panic();
    /// Mute and park voices whose release has run out (see engine.py). Call every ~20-50 ms.
    void service();
    /// Clock in seconds; replaceable (golden vectors use a fake one).
    std::function<double()> now;

    /// Change the velocity response at run time; sounding notes go back to full level.
    /// Throws std::invalid_argument for an unknown mode.
    void setVelocity (const std::string& mode, double amount);

    /// Effects (see Effects). Only with kEffectsMinSids SIDs or more in poly layout; else kept
    /// but not used. A change of layers, repeats or SIDs per note releases what sounds; the rest
    /// change live.
    void setEffects (const Effects& fx);
    const Effects& effects() const { return fx; }
    bool effectsActive() const { return fxActive; }
    /// The parts the plugin's patch parameters and preset choice edit: layer 1 when there are
    /// layers, else every part that plays MIDI.
    std::vector<Part*> patchParts();
    /// Semitones a slot sounds above its note: stack / unison offset, layer transpose and detune, drift.
    double pitchOffset (const Part& part, const Slot& slot) const;
    const std::string& velocityMode() const { return velMode; }
    double velocityAmount() const { return velAmount; }

    double getParam (const Part& part, Param p) const;
    void setParam (Part& part, Param p, double norm);
    void nudgeParam (Part& part, Param p, double delta);

    std::vector<Part> parts;
    std::string layout;
    const std::vector<Preset>& presets() const { return presetList; }
    const EngineConfig& config() const { return cfg; }
    std::recursive_mutex& mutex() { return engineMutex; }
    std::function<void (const std::string&)> log;

    /// Optional observers, empty by default (no effect on register output). Called with the
    /// engine mutex held: keep them short, no calls back into the engine.
    std::function<void (int sid, int voice, int note, int velocity, bool on)> onNote;
    std::function<void (int sid, double semitones)> onBend;   // once per SID of the part
    std::function<void (int sid, const Patch&)> onPatch;      // once per SID, patch after the edit
    std::function<void()> onPanic;
    /// Raw input, fired before voice allocation. channel0 = input channel of the part (0-15, 0 if
    /// omni). Pitch bend value is -8192..8191.
    std::function<void (int channel0, int note, int velocity, bool on)> onRawNote;
    std::function<void (int channel0, int value)> onRawBend;

private:
    long long tick() { return ++clock; }
    void unmute (Part& part);
    Slot& alloc (Part& part, int note);
    void startVoice (Part& part, Slot& slot, int note, std::optional<int> velocity = {});
    void setVelocityFields (const std::string& mode, double amount);
    double velScale (int velocity) const { return 1.0 - velAmount * (1.0 - velocity / 127.0); }
    int sustainFor (const Part& part, int sidIndex, int voice) const;
    int releaseFor (const Part& part, int sidIndex, int voice) const;
    int volumeFor (const Part& part) const;
    void releaseVoice (Slot& slot);
    void buildParts();
    bool sidPerNote() const;
    int cutoffFor (const Part& part, int sidIndex) const;
    void refreshPart (Part& part);
    void syncFollowers();
    Part* layer1();
    int allocSid (Part& part, int note, int interval);
    std::vector<Slot*> arpVoices (Part& part);
    void echoNote (const Part& from, const Slot& slot, int note, std::optional<int> velocity, bool on);
    void echoService (double t);
    void envService (double t);
    void info (const std::string& s) { if (log) log (s); }
    std::vector<const Control*> match (Port port, Control::Kind kind, int channel0, int number = 0) const;
    void setOffsets();
    double arpStepLen() const;
    bool clockActive (double t) const { return t - clockSeenAt < 0.5; }
    std::vector<std::pair<int, int>> arpSequence (const Part& part) const;
    void arpStep (Part& part, double t);
    void arpNoteOn (Part& part, int note, int velocity);
    void arpNoteOff (Part& part, int note);
    void arpService (double t);
    void clockPulse();
    void clockStart();
    std::vector<Slot*> monoVoices (Part& part);
    Slot& allocStack (Part& part, int note, int interval);
    void applyControl (const Control& c, int value, const std::vector<Part*>& targets);
    void action (const std::string& name);
    std::vector<Part*> knobParts();

    Flusher& fl;
    EngineConfig cfg;
    std::vector<Preset> presetList;
    std::vector<int> knobPartIdx;   // part indices
    std::string vmode = "poly";
    std::string arpRateName = "1/16", arpPatternName = "up";
    int arpOct = 1;
    double arpGateFrac = 0.5, tempo = 120.0, clockSeenAt = -1e300;
    std::string velMode = "off";
    double velAmount = 0.0;
    std::map<std::pair<int, int>, Slot*> slotAt;   // (sid, voice) -> slot
    Effects fx;
    bool fxActive = false;
    std::string fxShape;                 // layers / repeats / SID per note: a change rebuilds the parts
    std::vector<double> driftCents;      // per SID
    std::vector<int> driftCutoff;        // per SID
    struct SidEnv { double start = -1; double amount = 0; int written = -1; double at = 0; };
    std::vector<SidEnv> env;             // per SID: the filter sweep
    struct EchoEvent { double at; int tap; int note; double offset; int velocity; bool on; };
    std::vector<EchoEvent> echoQueue;    // in time order
    long long clock = 0;
    std::recursive_mutex engineMutex;
};

} // namespace msid
