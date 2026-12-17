// BridgeController: everything between the plugin and the C64U.
//
// Threads
//   audio thread   -> pushHostMidi(): lock-free FIFO only (RT-safe)
//   MIDI threads   -> direct note / encoder ports (MidiInput callbacks) -> small locked queues
//   message thread -> setSettings(), commands (preset, panic), status() for the editor
//   bridge thread  -> owns the msid::Engine / Flusher / HttpTransport: connects, drains the
//                     queues into the engine, syncs plugin parameters <-> engine patch
//   flusher thread -> msid::Flusher's own sender (see core)
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "msid/Engine.h"
#include "msid/DmaSocketTransport.h"
#include "msid/RestGet.h"
#include "msid/SidDetect.h"
#include "msid/Finder.h"
#include "msid/HttpTransport.h"
#include "msid/MidiOut.h"

#include "AudioStreamReceiver.h"
#include "InstanceLock.h"
#include "Profiles.h"

#include <array>
#include <bitset>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

struct BridgeSettings
{
    juce::String host, password;
    juce::String usbSerials;              // transport usbsid: board serials, comma separated ("" = every board)
    juce::String layout = "poly";        // poly | split
    juce::String mode = "poly";          // poly | mono
    juce::String bases = "auto";         // "auto" = what the C64U has mapped; else SID base addresses (hex, comma separated)
    juce::String voices = "mapped";      // mapped (the SIDs the C64U maps) | 24 (8 UltiSIDs) | 30 (8 UltiSIDs + the sockets):
                                         // 24 and 30 change the C64U's SID addressing while connected (see sidrestore)
    juce::String video = "PAL";          // PAL | NTSC
    juce::String transport = "dma";      // dma (Ultimate DMA Service, TCP 64; falls back to HTTP) | http | usbsid | midi
    juce::String midiOutPort;            // transport midi: MIDI output port name of a USBSID-Pico ("" = none chosen)
    juce::String arpBy = "sidwire";      // transport midi: who arpeggiates, sidwire | board (the board's own arp, SIDwire sends the clock)
    juce::String bendBy = "sidwire";     // transport midi: who applies pitch bend, sidwire | board (raw bend, board's own range)
    juce::String notePort;               // direct MIDI input for notes ("" = host MIDI)
    juce::String encoderPort;            // direct MIDI input for knobs / buttons ("" = the profile's controls port, if present)
    juce::String profile = "generic";    // controller profile id (Profiles)
    juce::String presetsFile;            // presets .toml ("" = built-in presets)
    int knobsTarget = 0;                 // controls-port knobs and actions change: 0 = all parts, n = part n
    bool setupDone = false;              // connected successfully once (the window then opens on Play); not compared
    bool enabled = true;
    bool hearC64 = false;                // play the C64U's audio stream out of the plugin
    juce::ValueTree toValueTree() const;
    static BridgeSettings fromValueTree (const juce::ValueTree&);
    bool operator== (const BridgeSettings&) const;
};

struct VoiceView
{
    uint16_t base = 0;
    int voice = 0;
    int note = -1;
    bool gated = false;
    int pitch = -1;                      // the note it sounds (note + a stack's interval), -1 = not gated
    juce::String group;                  // effects: "Layer 2", "Echo 1" ("" = none)
};

struct BridgeStatus
{
    enum class State { idle, lockedOut, connected, retrying } state = State::idle;
    juce::String message;
    juce::String via;                    // "DMA" or "HTTP ..."
    juce::String audio;                  // C64 audio stream state ("" = off)
    juce::String notice;                 // a problem with the profile / presets file ("" = none)
    juce::String ccMap;                  // transport midi: where the CC map came from ("" = other transports)
    juce::String sids;                   // which SIDs are played, e.g. "Found: $D400 socket 1 (6581)"
    juce::String sidAddresses;           // the addresses in use, e.g. "$D400, $D420"
    bool sidsProblem = false;            // sids needs the user's attention (fallback, unmapped address, split on one SID)
    bool lanBlocked = false;             // not connected because macOS Local Network privacy blocks this app (message says so)
    juce::String profileName;
    msid::Profile profile;               // the profile in use (for "what controls this" badges)
    juce::String learnTarget;            // MIDI learn waiting for a control ("" = not learning)
    juce::String learnMessage;           // last learn result, e.g. "Cutoff is now on CC20"
    double latencyMs = 0;
    double writesPerSec = 0;
    int errors = 0;
    juce::String presetName;
    juce::String layout;
    std::vector<VoiceView> voices;
    bool effectsAvailable = false;       // 8 SIDs or more in poly layout: the Effects panel can be used
    juce::String effectsInfo;            // what the effects do with the SIDs, e.g. "Layer 1: 4 SIDs, 4 notes"
    std::bitset<128> held;               // notes held on the notes inputs (any channel): the on-screen keyboard
};

/// The effects parameters (fx_*): host / GUI -> engine only.
struct FxParams
{
    juce::RangedAudioParameter *layers = nullptr, *echoRepeats = nullptr, *echoTime = nullptr, *echoFeedback = nullptr,
                               *echoDarken = nullptr, *unisonVoices = nullptr, *unisonSpread = nullptr, *drift = nullptr,
                               *filterEnv = nullptr, *envAmount = nullptr, *envDecay = nullptr;
    std::array<juce::RangedAudioParameter*, 4> preset {}, transpose {}, detune {}, level {};   // by layer (no preset for layer 1)
};
/// The engine's effects as the parameters have them.
msid::Effects effectsFrom (const FxParams&);

/// Plugin parameters the bridge keeps in sync with the engine's patch.
struct BridgeParams
{
    std::array<juce::RangedAudioParameter*, msid::kNumParams> ints {};   // indexed by msid::Param
    juce::RangedAudioParameter* waveform = nullptr;                       // choice: msid::waveformNames()
    juce::RangedAudioParameter* filterMode = nullptr;                     // choice: msid::filterModeNames()
    juce::RangedAudioParameter* velocity = nullptr;                       // choice: velocityModes()
    juce::RangedAudioParameter* velocityAmount = nullptr;                 // int 0..100 (%)
    juce::RangedAudioParameter* voiceMode = nullptr;                      // choice: msid::voiceModeNames()
    juce::RangedAudioParameter* arpRate = nullptr;                        // choice: msid::arpRateNames()
    juce::RangedAudioParameter* arpPattern = nullptr;                     // choice: msid::arpPatternNames()
    juce::RangedAudioParameter* arpOctaves = nullptr;                     // int 1..3
    juce::RangedAudioParameter* arpGate = nullptr;                        // int 5..100 (%)
    juce::RangedAudioParameter* arpBpm = nullptr;                         // int 40..240: when the host gives no tempo
    FxParams fx;
};

/// Velocity response choices, in parameter order (msid::Engine::setVelocity names).
inline const juce::StringArray& velocityModes()
{
    static const juce::StringArray m { "off", "sustain", "volume" };
    return m;
}

/// SIDs the engine drives in transport midi (firmware channels 1-3).
constexpr int kMidiOutSids = 3;

class BridgeController : private juce::Thread, private juce::MidiInputCallback
{
    JUCE_DECLARE_WEAK_REFERENCEABLE (BridgeController)
public:
    BridgeController (BridgeParams params, std::vector<msid::Preset> presets);
    ~BridgeController() override;

    void setSettings (const BridgeSettings&);
    BridgeSettings getSettings() const;

    /// Audio thread. Returns false if the event FIFO is full (event dropped).
    bool pushHostMidi (const juce::MidiMessage&) noexcept;
    /// Message thread: notes from the on-screen keyboard / the Mac's keyboard. Played like the
    /// notes port's (also when a direct note port is open); dropped while not connected.
    void pushUiMidi (const juce::MidiMessage&);
    /// True when a direct note port is in use: host MIDI is then ignored (avoids doubled notes).
    bool usingDirectNotes() const noexcept { return directNotes.load(); }

    /// Audio thread: the host's tempo (0 = none / not playing in a host). The arpeggiator uses it.
    void setHostBpm (double bpm) noexcept { hostBpm = bpm; }
    double tempoInUse() const noexcept { return tempoNow.load(); }

    /// Standalone app: there is no host MIDI, so an empty notes port means "auto": the profile's
    /// notes port (or the first MIDI input that isn't the controls port).
    void setStandalone (bool s) { standaloneApp = s; }
    bool isStandalone() const noexcept { return standaloneApp.load(); }
    /// The notes port actually opened ("" = none / host MIDI).
    juce::String openNotesPort() const;
    /// MIDI ports that are there but wouldn't open: on Windows another app has them. Retried
    /// every few seconds while connected.
    juce::StringArray busyPorts() const;

    void selectPreset (int index);
    void panic();
    BridgeStatus status() const;
    /// The presets in use (built-in, or the presets file). Any thread.
    std::vector<msid::Preset> presets() const;
    /// Changes whenever presets() does (the editor rebuilds its list).
    int presetsVersion() const noexcept { return presetsGen.load(); }

    static juce::File lockFileFor (const juce::String& host);

    // MIDI learn. target = "param:<name>" or "action:<name>". The next control moved is mapped
    // to it in the user's own copy of the profile (written to the profiles folder) and used at once.
    void startLearn (const juce::String& target);
    void cancelLearn();
    void forget (const juce::String& target);
    static juce::String targetName (const juce::String& target);   // "Cutoff", "Next preset", ...

    // Finding the C64U on the network (in the background).
    struct FindState
    {
        bool running = false, finished = false;
        bool lanBlocked = false;   // found nothing because macOS Local Network privacy blocks this app
        int progress = 0;
        std::vector<msid::FoundDevice> found;
    };
    void startFind();
    FindState findState() const;
    /// Tests: replace the network search.
    static std::function<std::vector<msid::FoundDevice> (const msid::FindOptions&)> findOverride;

    /// The C64U audio stream (started on connect when hearC64 is set). render() is RT-safe.
    AudioStreamReceiver& audioStream() noexcept { return audio; }

    /// Message thread (processor timer): push engine-side changes (MIDI CCs, knobs, presets)
    /// back into the plugin parameters so the host / GUI show them.
    void applyWritebacks();

private:
    void run() override;
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;

    bool connect();
    void startAudio (const BridgeSettings&);
    /// The SID addresses to drive: the C64U's mapping for 'auto', else the typed list (sets sidsInfo).
    std::vector<uint16_t> sidBases (const BridgeSettings&, const juce::String& hostOnly, int port);   // the C64U's audio stream; retried by run() until it starts
    /// Voices 24 / 30: sets the C64U's SID addressing, first saving what it replaces (sidrestore).
    /// With Voices "mapped", puts back what an earlier run left changed. False with problem set
    /// when 24 / 30 couldn't be set up (then nothing stays changed).
    bool applyVoices (const BridgeSettings&, const juce::String& hostOnly, int port, juce::String& problem);
    /// Puts back what applyVoices changed (kept for the next connect when the C64U doesn't answer).
    void restoreVoices();
    /// Transport midi: opens the output port (and its input twin) and reads the board's CC map.
    /// False with problem set when the port can't be opened. Sets midiOut, midiEnc and midiCcNote.
    bool openMidiOut (const juce::String& port, juce::String& problem);
    void disconnect();
    void drainEvents();
    void syncParams();
    void syncEffects();
    /// Transport midi: board-side arp and bend follow the settings and the voice mode parameter.
    void syncMidiOut();
    void startClock (juce::MidiOutput* out);
    void stopClock();
    void clockLoop (juce::MidiOutput* out);
    void route (const msid::MidiEvent& e, msid::Port port);
    bool learnFeed (const msid::MidiEvent& e, msid::Port port);
    void learnTick (double now);
    void applyLearned (const msid::Control& c);
    void saveProfile (msid::Profile p, const juce::String& message);
    void currentVelocity (std::string& mode, double& amount) const;
    void discardHostMidi();
    void publishStatus();
    void setStatus (BridgeStatus::State, const juce::String&);
    static std::optional<msid::MidiEvent> toEvent (const juce::MidiMessage&);
    bool acquireLock (const juce::String& host, juce::String& holder);
    void releaseLock();

    BridgeParams params;
    void loadPresetsFile (const juce::String& path);
    std::vector<msid::Preset> builtinPresets;
    mutable std::mutex presetsMutex;
    std::vector<msid::Preset> presetList;
    juce::String presetsNotice;
    std::atomic<int> presetsGen { 0 };
    juce::String profileNotice;

    struct LearnState
    {
        std::string target;   // "param:cutoff" / "action:preset_next"
        bool isParam = true;
        double started = 0, capturedAt = 0;
        bool captured = false;
        msid::Control trigger;
        std::vector<int> values;
    };
    std::optional<LearnState> learn;   // bridge thread only

    mutable std::mutex findMutex;
    FindState finding;
    std::thread findThread;
    std::atomic<bool> findCancel { false };

    mutable std::mutex settingsMutex;
    BridgeSettings settings;
    std::atomic<bool> reconnectRequested { true };
    std::atomic<bool> directNotes { false };
    std::atomic<bool> standaloneApp { false };
    std::atomic<double> hostBpm { 0.0 }, tempoNow { 120.0 };
    std::string lastArpKey;
    msid::Effects lastFx;   // the effects parameters as last given to the engine

    // host MIDI: lock-free single producer (audio) / single consumer (bridge thread)
    static constexpr int kFifoSize = 4096;
    juce::AbstractFifo fifo { kFifoSize };
    std::array<msid::MidiEvent, kFifoSize> fifoData {};

    // direct ports: JUCE opens / lists MIDI devices on the message thread only, so the bridge
    // thread asks (requestDirectPorts) and openDirectPorts() does it there.
    void requestDirectPorts (const juce::String& notes, const juce::String& controls);
    void openDirectPorts();
    std::unique_ptr<juce::MidiInput> noteInput, encoderInput;            // message thread only
    std::atomic<juce::MidiInput*> notePtr { nullptr }, encoderPtr { nullptr };   // for the MIDI callback
    juce::String wantNotes, wantControls;                                 // guarded by directMutex
    juce::StringArray busy;                                               // guarded by directMutex
    std::atomic<bool> anyBusy { false };
    double lastBusyRetry = 0;
    std::atomic<int> portRequests { 0 };
    mutable std::mutex directMutex;
    std::vector<msid::MidiEvent> directNoteEvents, directEncoderEvents, uiEvents;
    std::array<uint16_t, 128> heldChannels {};   // bridge thread: per note, the channels holding it

    // commands from the message thread
    std::mutex cmdMutex;
    std::vector<std::function<void (msid::Engine&)>> commands;

    // live objects (bridge thread only)
    std::unique_ptr<msid::Transport> transport;
    msid::HttpTransport* http = nullptr;   // set when transport is HTTP (latency stats)
    juce::String via;
    // transport midi: notes and CCs go out as raw MIDI, the engine writes to a null transport
    std::unique_ptr<juce::MidiOutput> midiOut;
    std::unique_ptr<msid::MidiOutEncoder> midiEnc;   // declared after midiOut: closes first
    bool midiMode = false;
    juce::String midiPortName, midiCcNote;
    std::mutex midiSendMutex;                  // the encoder sink and the clock thread share the port
    std::atomic<bool> midiOptsDirty { false };  // arpBy / bendBy changed at run time
    bool midiArpCfg = false;                   // bridge thread: settings say arpBy board
    int midiArpState = -1;                     // bridge thread: -1 unknown, 0 board arp off, 1 board arp on
    std::string lastBoardArpKey;
    std::thread clockThread;                   // MIDI clock while the board arpeggiates
    std::atomic<bool> clockStop { false };
    std::atomic<double> clockBpm { 120.0 };
    AudioStreamReceiver audio;
    juce::String audioError;
    juce::String sidsInfo, sidAddresses;  // BridgeStatus::sids / sidAddresses
    struct ChangedSids { juce::String key, host, password; int port = 80; msid::ConfigItems from; };
    std::optional<ChangedSids> changedSids;   // the C64U's SID addressing as it was before Voices 24 / 30
    bool sidsProblem = false;
    bool lanDenied = false;                // the last Local Network check (while not connected)
    double lastLanCheck = -100;
    double lastAudioTry = 0, audioRetryS = 1.0;   // backs off to 8 s while the C64U will not stream
    std::unique_ptr<msid::Flusher> flusher;
    std::unique_ptr<msid::Engine> engine;
    // the preset each part last chose: a reconnect (Voices, layout, a new host) builds a new
    // engine from the parameters, which have the sound but not which preset it came from
    struct KeptPreset { msid::Patch patch; int index = -1; };
    std::vector<KeptPreset> keptPresets;
    // per slot: kNumParams ints, then waveform, filter mode, voice mode
    std::array<int, msid::kNumParams + 3> lastParam {};   // engine value last seen
    std::array<int, msid::kNumParams + 3> seenParam {};   // parameter value last seen
    InstanceLock lock;
    double lastRetry = 0;
    double rateT0 = 0;
    int rateW0 = 0;
    double rate = 0;

    std::array<juce::RangedAudioParameter*, msid::kNumParams + 3> writebackParams {};
    std::array<std::atomic<float>, msid::kNumParams + 3> writeback;   // plain value, -1 = none
    std::array<std::vector<int>, msid::kNumParams + 3> echoes;        // values posted, not yet seen back

    mutable std::mutex statusMutex;
    BridgeStatus st;
};
