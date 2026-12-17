#include "BridgeController.h"
#include "LocalNetwork.h"
#include "SidRestore.h"

#include "msid/UsbSidTransport.h"

#include <chrono>
#include <cmath>


using namespace msid;

// ---------------------------------------------------------------- settings

juce::ValueTree BridgeSettings::toValueTree() const
{
    juce::ValueTree t ("Bridge");
    t.setProperty ("host", host, nullptr);
    t.setProperty ("usbSerials", usbSerials, nullptr);
    t.setProperty ("password", password, nullptr);
    t.setProperty ("layout", layout, nullptr);
    t.setProperty ("mode", mode, nullptr);
    t.setProperty ("bases", bases, nullptr);
    t.setProperty ("voices", voices, nullptr);
    t.setProperty ("video", video, nullptr);
    t.setProperty ("transport", transport, nullptr);
    t.setProperty ("notePort", notePort, nullptr);
    t.setProperty ("midiOutPort", midiOutPort, nullptr);
    t.setProperty ("arpBy", arpBy, nullptr);
    t.setProperty ("bendBy", bendBy, nullptr);
    t.setProperty ("encoderPort", encoderPort, nullptr);
    t.setProperty ("enabled", enabled, nullptr);
    t.setProperty ("hearC64", hearC64, nullptr);
    t.setProperty ("profile", profile, nullptr);
    t.setProperty ("presetsFile", presetsFile, nullptr);
    t.setProperty ("knobsTarget", knobsTarget, nullptr);
    t.setProperty ("setupDone", setupDone, nullptr);
    return t;
}

BridgeSettings BridgeSettings::fromValueTree (const juce::ValueTree& t)
{
    BridgeSettings s;
    if (! t.isValid())
        return s;
    s.host = t.getProperty ("host", s.host);
    s.usbSerials = t.getProperty ("usbSerials", s.usbSerials);
    s.password = t.getProperty ("password", s.password);
    s.layout = t.getProperty ("layout", s.layout);
    s.mode = t.getProperty ("mode", s.mode);
    s.bases = t.getProperty ("bases", s.bases);
    // "D400,D420" was the default before "auto": nearly always untouched, and auto finds the same
    // two SIDs on a usual C64U (and falls back to them when it can't tell)
    if (s.bases.removeCharacters (" $").equalsIgnoreCase ("D400,D420"))
        s.bases = "auto";
    s.voices = t.getProperty ("voices", s.voices);
    s.video = t.getProperty ("video", s.video);
    s.transport = t.getProperty ("transport", s.transport);
    s.notePort = t.getProperty ("notePort", s.notePort);
    s.midiOutPort = t.getProperty ("midiOutPort", s.midiOutPort);
    s.arpBy = t.getProperty ("arpBy", s.arpBy);
    s.bendBy = t.getProperty ("bendBy", s.bendBy);
    s.encoderPort = t.getProperty ("encoderPort", s.encoderPort);
    s.enabled = t.getProperty ("enabled", s.enabled);
    s.hearC64 = t.getProperty ("hearC64", s.hearC64);
    // Saved before profiles existed: the plugin then behaved exactly like the Oxygen profile
    // (Mackie knobs CC16-23, pad note 40 on channel 10), so keep that for old projects.
    s.profile = t.getProperty ("profile", t.hasProperty ("host") ? juce::String ("oxygen-49-mkv") : s.profile);
    s.presetsFile = t.getProperty ("presetsFile", s.presetsFile);
    s.knobsTarget = t.getProperty ("knobsTarget", s.knobsTarget);
    // saved before setupDone existed: set up already if it has an address
    s.setupDone = t.getProperty ("setupDone", s.host.trim().isNotEmpty());
    return s;
}

bool BridgeSettings::operator== (const BridgeSettings& o) const
{
    return host == o.host && usbSerials == o.usbSerials && password == o.password && layout == o.layout && mode == o.mode
        && bases == o.bases && voices == o.voices && video == o.video && transport == o.transport && notePort == o.notePort
        && midiOutPort == o.midiOutPort && arpBy == o.arpBy && bendBy == o.bendBy
        && encoderPort == o.encoderPort && enabled == o.enabled && hearC64 == o.hearC64
        && profile == o.profile && presetsFile == o.presetsFile && knobsTarget == o.knobsTarget;
}

// ---------------------------------------------------------------- lifecycle

BridgeController::BridgeController (BridgeParams p, std::vector<Preset> presets)
    : juce::Thread ("SIDwire"), params (p), builtinPresets (std::move (presets))
{
    presetList = builtinPresets;
    lastParam.fill (-1);
    seenParam.fill (-1);
    for (size_t i = 0; i < (size_t) kNumParams; ++i)
        writebackParams[i] = params.ints[i];
    writebackParams[kNumParams] = params.waveform;
    writebackParams[kNumParams + 1] = params.filterMode;
    writebackParams[kNumParams + 2] = params.voiceMode;
    for (auto& w : writeback)
        w.store (-1.0f);
    startThread (juce::Thread::Priority::high);
}

std::function<std::vector<FoundDevice> (const FindOptions&)> BridgeController::findOverride;

BridgeController::~BridgeController()
{
    findCancel = true;
    if (findThread.joinable())
        findThread.join();
    stopThread (3000);
}

// ---------------------------------------------------------------- finding the C64U

void BridgeController::startFind()
{
    findCancel = true;
    if (findThread.joinable())
        findThread.join();
    findCancel = false;
    {
        std::lock_guard g (findMutex);
        finding = {};
        finding.running = true;
    }
    FindOptions o;
    auto s = getSettings();
    o.alsoNear = s.host.trim().upToFirstOccurrenceOf (":", false, false).toStdString();
    o.password = s.password.toStdString();
    findThread = std::thread ([this, o] {
        auto progress = [this] (int p) { std::lock_guard g (findMutex); finding.progress = p; };
        auto found = findOverride ? findOverride (o) : findUltimates (o, progress, &findCancel);
        // nothing found: is macOS keeping this app off the network?
        bool blocked = found.empty() && ! findCancel
                    && localnet::denied (o.alsoNear.empty() ? localnet::someLanAddress() : juce::String (o.alsoNear));
        std::lock_guard g (findMutex);
        finding.found = found;
        finding.lanBlocked = blocked;
        finding.progress = 100;
        finding.running = false;
        finding.finished = true;
    });
}

BridgeController::FindState BridgeController::findState() const
{
    std::lock_guard g (findMutex);
    return finding;
}

// ---------------------------------------------------------------- MIDI learn

juce::String BridgeController::targetName (const juce::String& target)
{
    static const std::map<juce::String, juce::String> names {
        { "param:pulse_width", "Pulse width" }, { "param:cutoff", "Cutoff" }, { "param:resonance", "Resonance" },
        { "param:attack", "Attack" }, { "param:decay", "Decay" }, { "param:sustain", "Sustain" },
        { "param:release", "Release" }, { "param:volume", "Volume" },
        { "action:filter_mode_next", "Next filter mode" }, { "action:preset_next", "Next preset" },
        { "action:preset_prev", "Previous preset" }, { "action:waveform_next", "Next waveform" },
        { "action:panic", "Silence" }, { "action:sustain_pedal", "Sustain pedal" } };
    auto it = names.find (target);
    return it != names.end() ? it->second : target.fromFirstOccurrenceOf (":", false, false);
}

void BridgeController::startLearn (const juce::String& target)
{
    std::lock_guard g (cmdMutex);
    commands.push_back ([this, t = target.toStdString()] (Engine&) {
        LearnState l;
        l.target = t;
        l.isParam = t.rfind ("param:", 0) == 0;
        l.started = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        learn = l;
        std::lock_guard sg (statusMutex);
        st.learnTarget = juce::String (t);
        st.learnMessage = {};
    });
}

void BridgeController::cancelLearn()
{
    std::lock_guard g (cmdMutex);
    commands.push_back ([this] (Engine&) {
        learn.reset();
        std::lock_guard sg (statusMutex);
        st.learnTarget = {};
    });
}

void BridgeController::forget (const juce::String& target)
{
    std::lock_guard g (cmdMutex);
    commands.push_back ([this, t = target.toStdString()] (Engine& e) {
        auto p = e.config().profile;
        bool isParam = t.rfind ("param:", 0) == 0;
        auto name = t.substr (t.find (':') + 1);
        p.controls.erase (std::remove_if (p.controls.begin(), p.controls.end(), [&] (const Control& c) {
            return isParam ? c.param == name : c.action == name;
        }), p.controls.end());
        saveProfile (p, targetName (juce::String (t)) + " is no longer controlled by MIDI");
    });
}

bool BridgeController::learnFeed (const MidiEvent& e, Port port)
{
    if (! learn)
        return false;
    using T = MidiEvent::Type;
    auto& l = *learn;
    double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (l.isParam)
    {
        if (e.type != T::ControlChange && e.type != T::PitchBend)
            return false;   // notes keep playing while learning a knob
        Control c;
        c.kind = e.type == T::ControlChange ? Control::Kind::CC : Control::Kind::PitchBend;
        c.number = e.type == T::ControlChange ? e.data1 : 0;
        c.port = port;
        // a fader sent as pitch bend on a controls port is per channel (Mackie); a CC knob is not
        c.channel = (c.kind == Control::Kind::PitchBend && port == Port::Controls) ? e.channel + 1 : 0;
        if (! l.captured)
        {
            if (c.kind == Control::Kind::CC && (e.data1 == 120 || e.data1 == 123 || e.data1 == 64))
                return false;   // panic / pedal: not a knob
            l.captured = true;
            l.trigger = c;
            l.capturedAt = now;
        }
        if (c.kind == l.trigger.kind && c.number == l.trigger.number && c.port == l.trigger.port && c.channel == l.trigger.channel)
            l.values.push_back (c.kind == Control::Kind::CC ? e.data2 : 64);
        return true;   // nothing else moves while learning
    }
    // an action: a pad / key (note on) or a button (CC pressed)
    if (l.captured)
        return e.type == T::NoteOff || (e.type == T::NoteOn && e.data2 == 0);   // its release
    Control c;
    c.port = port;
    if (e.type == T::NoteOn && e.data2 > 0)
    {
        c.kind = Control::Kind::Note;
        c.number = e.data1;
        c.channel = e.channel + 1;   // pads usually have their own channel
    }
    else if (e.type == T::ControlChange && e.data2 >= 64 && e.data1 != 120 && e.data1 != 123)
    {
        c.kind = Control::Kind::CC;
        c.number = e.data1;
    }
    else
        return false;
    l.captured = true;
    l.trigger = c;
    applyLearned (c);
    return true;
}

void BridgeController::learnTick (double now)
{
    if (! learn)
        return;
    auto& l = *learn;
    if (l.isParam && l.captured && now - l.capturedAt > 0.4)
    {
        auto c = l.trigger;
        if (c.kind == Control::Kind::CC)
        {
            // An absolute knob only sends when its value changes; an endless (relative) one
            // repeats the same small step value while it turns. Turned clockwise: 1..15 is the
            // Mackie style (65.. = down), 65..79 is the "64 = no change" style.
            bool repeats = false, low = true, offset = true;
            for (size_t i = 0; i < l.values.size(); ++i)
            {
                int v = l.values[i];
                repeats |= i > 0 && v == l.values[i - 1];
                low &= v >= 1 && v <= 15;
                offset &= v >= 65 && v <= 79;
            }
            if (repeats && low) c.mode = "relative-signed";
            else if (repeats && offset) c.mode = "relative-offset";
        }
        applyLearned (c);
    }
    else if (now - l.started > 20.0)
    {
        learn.reset();
        std::lock_guard g (statusMutex);
        st.learnTarget = {};
        st.learnMessage = "MIDI learn stopped: nothing was received";
    }
}

void BridgeController::applyLearned (const Control& trigger)
{
    auto target = learn->target;
    learn.reset();
    bool isParam = target.rfind ("param:", 0) == 0;
    auto name = target.substr (target.find (':') + 1);
    auto c = trigger;
    if (isParam) c.param = name;
    else         c.action = name;
    auto p = engine->config().profile;
    // the control now does only this, and this has only the new control
    p.controls.erase (std::remove_if (p.controls.begin(), p.controls.end(), [&] (const Control& o) {
        bool sameTrigger = o.kind == c.kind && o.number == c.number && o.port == c.port && o.channel == c.channel;
        return sameTrigger || (isParam ? o.param == name : o.action == name);
    }), p.controls.end());
    p.controls.push_back (c);
    saveProfile (p, targetName (juce::String (target)) + " is now on " + juce::String (shortTrigger (c)));
}

void BridgeController::saveProfile (Profile p, const juce::String& message)
{
    // write to the user's own copy: a built-in profile gets copied to "<id>-mine"
    auto s = getSettings();
    juce::String id = s.profile;
    bool userFile = false;
    for (auto& e : Profiles::list())
        if (e.id == id)
            userFile = e.origin != "built-in";
    if (! userFile)
    {
        if (! id.endsWith ("-mine"))
            id += "-mine";
        if (! juce::String (p.name).endsWith ("(mine)"))
            p.name += " (mine)";
    }
    auto dir = Profiles::userDir();
    dir.createDirectory();
    auto file = dir.getChildFile (id + ".toml");
    bool ok = file.replaceWithText (juce::String (profileToToml (p, "Controller profile written by SIDwire (MIDI learn).\n"
                                                                   "Format: see generic.toml.example in this folder.")));
    engine->setProfile (p);
    {
        std::lock_guard g (settingsMutex);
        settings.profile = id;   // no reconnect: the engine already has it
    }
    std::lock_guard g (statusMutex);
    st.learnTarget = {};
    st.learnMessage = ok ? message : "Could not save " + file.getFullPathName();
    st.profile = p;
    st.profileName = juce::String (p.name);
}

void BridgeController::setSettings (const BridgeSettings& s)
{
    bool presetsChanged, liveOnly;
    {
        std::lock_guard g (settingsMutex);
        if (s == settings)
            return;
        presetsChanged = s.presetsFile != settings.presetsFile;
        // arpBy / bendBy alone: applied to the open port, no reconnect
        auto a = s, b = settings;
        a.arpBy = b.arpBy = juce::String ("sidwire");
        a.bendBy = b.bendBy = juce::String ("sidwire");
        liveOnly = a == b;
        settings = s;
    }
    if (presetsChanged)
        loadPresetsFile (s.presetsFile);
    if (liveOnly)
    {
        midiOptsDirty = true;
        notify();
        return;
    }
    reconnectRequested = true;
    notify();
}

void BridgeController::loadPresetsFile (const juce::String& path)
{
    std::vector<Preset> loaded = builtinPresets;
    juce::String notice;
    if (path.isNotEmpty())
    {
        try
        {
            auto file = loadPresets (path.toStdString());
            if (file.empty())
                notice = "Presets file not found or empty: " + path + " (using the built-in presets)";
            else
                loaded = std::move (file);
        }
        catch (const std::exception& e)
        {
            notice = juce::String (e.what()) + " (using the built-in presets)";
        }
    }
    {
        std::lock_guard g (presetsMutex);
        presetList = std::move (loaded);
        presetsNotice = notice;
    }
    ++presetsGen;
}

std::vector<Preset> BridgeController::presets() const
{
    std::lock_guard g (presetsMutex);
    return presetList;
}

BridgeSettings BridgeController::getSettings() const
{
    std::lock_guard g (settingsMutex);
    return settings;
}

void BridgeController::selectPreset (int index)
{
    std::lock_guard g (cmdMutex);
    commands.push_back ([index] (Engine& e) {
        for (auto* part : e.patchParts())   // layer 1 when there are layers: the others have their own
            e.selectPreset (*part, index);
    });
}

void BridgeController::panic()
{
    std::lock_guard g (cmdMutex);
    commands.push_back ([this] (Engine& e) { e.panic(); heldChannels.fill (0); });
}

BridgeStatus BridgeController::status() const
{
    std::lock_guard g (statusMutex);
    return st;
}

void BridgeController::setStatus (BridgeStatus::State s, const juce::String& msg)
{
    std::lock_guard g (statusMutex);
    st.state = s;
    st.message = msg;
    if (s != BridgeStatus::State::retrying)
        st.lanBlocked = false;
    if (s != BridgeStatus::State::connected && s != BridgeStatus::State::retrying)
    {
        st.voices.clear();
        st.held.reset();
        st.ccMap.clear();
    }
}

// ---------------------------------------------------------------- MIDI in

std::optional<MidiEvent> BridgeController::toEvent (const juce::MidiMessage& m)
{
    int ch = juce::jmax (0, m.getChannel() - 1);
    if (m.isNoteOn (true))   return MidiEvent::noteOn (ch, m.getNoteNumber(), m.getVelocity());
    if (m.isNoteOff (false)) return MidiEvent::noteOff (ch, m.getNoteNumber());
    if (m.isController())    return MidiEvent::cc (ch, m.getControllerNumber(), m.getControllerValue());
    if (m.isPitchWheel())    return MidiEvent::bend (ch, m.getPitchWheelValue() - 8192);
    if (m.isProgramChange()) return MidiEvent::program (ch, m.getProgramChangeNumber());
    if (m.isMidiClock())     return MidiEvent::clock();
    if (m.isMidiStart())     return MidiEvent::start();
    return std::nullopt;
}

bool BridgeController::pushHostMidi (const juce::MidiMessage& m) noexcept
{
    auto e = toEvent (m);
    if (! e)
        return true;
    auto w = fifo.write (1);
    if (w.blockSize1 + w.blockSize2 == 0)
        return false;
    fifoData[(size_t) (w.blockSize1 > 0 ? w.startIndex1 : w.startIndex2)] = *e;
    return true;
}

void BridgeController::pushUiMidi (const juce::MidiMessage& m)
{
    if (auto e = toEvent (m))
    {
        std::lock_guard g (directMutex);
        uiEvents.push_back (*e);
    }
}

void BridgeController::handleIncomingMidiMessage (juce::MidiInput* src, const juce::MidiMessage& m)
{
    auto e = toEvent (m);
    if (! e)
        return;
    std::lock_guard g (directMutex);
    if (src == notePtr.load())
        directNoteEvents.push_back (*e);
    else if (src == encoderPtr.load())
        directEncoderEvents.push_back (*e);
}

// ---------------------------------------------------------------- lock (shared with bridge.py on macOS)

juce::File BridgeController::lockFileFor (const juce::String& host)
{
   #if JUCE_WINDOWS
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory);
   #else
    auto dir = juce::File ("/tmp");
   #endif
    return dir.getChildFile ("midi-sid-bridge-" + host.replaceCharacters (":/", "__") + ".lock");
}

bool BridgeController::acquireLock (const juce::String& host, juce::String& holder)
{
    std::string who;
    if (lock.acquire (lockFileFor (host).getFullPathName().toStdString(), who))
        return true;
    holder = juce::String (who);
    return false;
}

void BridgeController::releaseLock() { lock.release(); }

// ---------------------------------------------------------------- connect / disconnect

static juce::String findInputIdentifier (const juce::String& name)
{
    for (auto& d : juce::MidiInput::getAvailableDevices())
        if (d.name == name)
            return d.identifier;
    for (auto& d : juce::MidiInput::getAvailableDevices())
        if (d.name.containsIgnoreCase (name))
            return d.identifier;
    return {};
}

namespace {

/// Register writes go nowhere in transport midi: the engine still tracks voices and patches.
class NullTransport : public Transport
{
public:
    void write (uint16_t, const std::vector<uint8_t>&) override {}
};

/// Collects the CC map DATA replies (F0 50 2E page ... F7) arriving on a MIDI input.
class CcMapReader : public juce::MidiInputCallback
{
public:
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override
    {
        const auto* d = m.getRawData();
        const auto n = (size_t) m.getRawDataSize();
        if (! m.isSysEx() || n < 5 || d[1] != 0x50 || d[2] != 0x2E)
            return;
        std::lock_guard g (mutex);
        for (auto& f : frames)
            if (f[3] == d[3])   // a page seen already: parseCcMapDump refuses duplicates
                return;
        frames.emplace_back (d, d + n);
    }
    size_t count() const
    {
        std::lock_guard g (mutex);
        return frames.size();
    }
    std::vector<std::vector<uint8_t>> take() const
    {
        std::lock_guard g (mutex);
        return frames;
    }

private:
    mutable std::mutex mutex;
    std::vector<std::vector<uint8_t>> frames;
};

/// What the message thread opens for transport midi. Shared with the callback: a bridge thread
/// that gave up waiting leaves nothing dangling. in is declared after reader: it closes first.
struct MidiPortJob
{
    CcMapReader reader;
    std::unique_ptr<juce::MidiOutput> out;
    std::unique_ptr<juce::MidiInput> in;
    juce::String problem;
    juce::WaitableEvent done;
};

constexpr int kCcMapTimeoutMs = 1500;

/// Raw MIDI bytes out. A sysex frame comes with F0 / F7: JUCE adds its own framing.
void sendMidiBytes (juce::MidiOutput& out, const std::vector<uint8_t>& b)
{
    if (b.empty())
        return;
    if (b.front() == 0xF0)
    {
        const size_t end = b.back() == 0xF7 ? b.size() - 1 : b.size();
        if (end > 1)
            out.sendMessageNow (juce::MidiMessage::createSysExMessage (b.data() + 1, (int) (end - 1)));
        return;
    }
    out.sendMessageNow (juce::MidiMessage (b.data(), (int) b.size()));
}

} // namespace

bool BridgeController::openMidiOut (const juce::String& port, juce::String& problem)
{
    // JUCE lists and opens MIDI devices on the message thread: ask it, wait on this thread
    auto job = std::make_shared<MidiPortJob>();
    juce::MessageManager::callAsync ([job, port] {
        juce::String name, outId;
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (d.name == port)
            {
                name = d.name;
                outId = d.identifier;
                break;
            }
        if (outId.isEmpty())
            for (auto& d : juce::MidiOutput::getAvailableDevices())
                if (d.name.containsIgnoreCase (port))
                {
                    name = d.name;
                    outId = d.identifier;
                    break;
                }
        if (outId.isEmpty())
            job->problem = "no MIDI output named " + port;
        else if (! (job->out = juce::MidiOutput::openDevice (outId)))
            job->problem = "cannot open MIDI output " + name + " (in use by another app?)";
        else if (auto inId = findInputIdentifier (name); inId.isNotEmpty())
        {
            if ((job->in = juce::MidiInput::openDevice (inId, &job->reader)))
                job->in->start();
        }
        job->done.signal();
    });
    const auto t0 = juce::Time::getMillisecondCounter();
    while (! job->done.wait (20))
        if (threadShouldExit() || juce::Time::getMillisecondCounter() - t0 > 3000)
        {
            problem = "MIDI ports did not open in time";
            return false;
        }
    if (job->problem.isNotEmpty())
    {
        problem = job->problem;
        return false;
    }

    // the board's live CC map: one page at a time, 1.5 s in all, answers on the input of the same device
    std::optional<CcMap> map;
    if (job->in != nullptr)
    {
        const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) kCcMapTimeoutMs;
        for (int page = 0; page < kCcMapPages; ++page)
        {
            sendMidiBytes (*job->out, buildCcMapDumpRequest (page));
            while (job->reader.count() <= (size_t) page && juce::Time::getMillisecondCounter() < deadline && ! threadShouldExit())
                juce::Thread::sleep (5);
            if (job->reader.count() <= (size_t) page)
                break;
        }
        map = parseCcMapDump (job->reader.take());
        job->in->stop();
        job->in.reset();
    }
    midiCcNote = map ? "CC map: read from board" : "CC map: defaults (board did not answer)";
    midiOut = std::move (job->out);
    auto* o = midiOut.get();
    midiEnc = std::make_unique<MidiOutEncoder> ([this, o] (const std::vector<uint8_t>& b) {
                                                   std::lock_guard g (midiSendMutex);
                                                   sendMidiBytes (*o, b);
                                               },
                                               map.value_or (CcMap::defaults()));
    return true;
}

bool BridgeController::connect()
{
    auto s = getSettings();
    if (! s.enabled)
    {
        setStatus (BridgeStatus::State::idle, "Disconnected");
        return false;
    }
    // "usbsid": USBSID-Pico boards over USB, picked by serial (empty = every attached
    // board): no network involved.
    // "midi": a USBSID-Pico's MIDI port, played with notes and CCs; no register transport.
    const bool usb = s.transport == "usbsid";
    const bool midi = s.transport == "midi";
    const juce::String target = midi ? s.midiOutPort : usb ? juce::String ("the USBSID-Pico boards") : s.host.trim();
    if (midi && s.midiOutPort.isEmpty())
    {
        setStatus (BridgeStatus::State::idle, "Choose a MIDI output port");
        return false;
    }
    if (! usb && ! midi && s.host.trim().isEmpty())
    {
        setStatus (BridgeStatus::State::idle, "Enter the C64U's IP address");
        return false;
    }
    juce::String holder;
    if (! acquireLock (midi ? "midi:" + s.midiOutPort : usb ? juce::String ("usbsid") : s.host.trim(), holder))
    {
        setStatus (BridgeStatus::State::lockedOut,
                   "Another bridge (pid " + holder + ") is driving " + target + " - quit it first");
        return false;
    }

    std::vector<SidState> states;
    int clock = s.video.equalsIgnoreCase ("NTSC") ? kNtscClock : kPalClock;
    via = {};
    http = nullptr;
    midiMode = false;
    sidsInfo = {};
    sidAddresses = {};
    sidsProblem = false;
    bool dma = false;
    if (midi)
    {
        juce::String problem;
        if (! openMidiOut (s.midiOutPort, problem))
        {
            releaseLock();
            setStatus (BridgeStatus::State::idle, "MIDI: " + problem);
            return false;
        }
        midiMode = true;
        midiPortName = s.midiOutPort;
        juce::StringArray list;
        for (auto base : UsbSidTransport::synthBases (kMidiOutSids))
        {
            states.emplace_back (base, clock);
            list.add (juce::String::formatted ("$%04X", (unsigned) base));
        }
        sidAddresses = list.joinIntoString (", ");
        sidsInfo = juce::String (kMidiOutSids) + " SIDs over MIDI, channels 1-" + juce::String (kMidiOutSids);
        transport = std::make_unique<NullTransport>();
        via = "MIDI";
    }
    else if (usb)
    {
        std::vector<std::string> serials;
        for (auto& t : juce::StringArray::fromTokens (s.usbSerials, ", ;", ""))
            if (t.trim().isNotEmpty())
                serials.push_back (t.trim().toStdString());
        try
        {
            auto t = UsbSidTransport::open (serials, clock);
            for (auto base : UsbSidTransport::synthBases (t->sidCount()))
                states.emplace_back (base, clock);
            transport = std::move (t);
            via = "USB";
        }
        catch (const std::exception& e)
        {
            releaseLock();
            setStatus (BridgeStatus::State::idle, juce::String ("USBSID-Pico: ") + e.what());
            return false;
        }
    }
    else
    {
        HttpTransport::Options o;
        o.password = s.password.toStdString();
        auto hostOnly = s.host.trim();
        if (hostOnly.containsChar (':'))   // host:port (tests, port forwarding)
        {
            o.port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
            hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
        }

        for (auto base : sidBases (s, hostOnly, o.port))
            states.emplace_back (base, clock);
        dma = s.transport == "dma";
        if (dma)
        {
            int dmaPort = s.host.trim().containsChar (':') ? o.port : 64;
            // a quick failure is tried twice more: macOS can refuse a just-launched app's first
            // local-network connections for a moment (a slow one means the C64U is away)
            for (int attempt = 0; attempt < 3 && ! transport; ++attempt)
            {
                auto t0 = juce::Time::getMillisecondCounterHiRes();
                try
                {
                    {   // probe on its own connection with 2.5 s: the service serves one connection at a
                        // time and drops an idle one only after 1 s
                        DmaSocketTransport probe (hostOnly.toStdString(), dmaPort, o.password, 2.5);
                        probe.identify();
                    }
                    transport = std::make_unique<DmaSocketTransport> (hostOnly.toStdString(), dmaPort, o.password);
                    via = "DMA";
                }
                catch (const std::exception&)   // service switched off (or C64U away): use the REST API
                {
                    if (juce::Time::getMillisecondCounterHiRes() - t0 > 300 || attempt == 2 || threadShouldExit())
                        break;
                    juce::Thread::sleep (400);
                }
            }
            if (! transport)
            {
                dma = false;
                via = "HTTP (DMA service not reachable)";
            }
        }
        if (! transport)
        {
            auto h = std::make_unique<HttpTransport> (hostOnly.toStdString(), o);
            http = h.get();
            transport = std::move (h);
            if (via.isEmpty())
                via = "HTTP";
        }
    }
    flusher = std::make_unique<Flusher> (*transport, std::move (states));
    // 24 / 30 voices: the SIDs sit next to each other, so one DMA write covers every SID a flush
    // changed (the C64U takes one write per SID per flush otherwise: a knob on every SID, or the
    // effects, would queue them up)
    if (dma && flusher->states.size() > 2)
        flusher->setMergeSpan (true);
    // no thumps from the volume / filter mode register: a 6581's step there is loud, and many
    // SIDs stepping together clip (preset changes, Silence, connecting, effects changes)
    flusher->setSoftModeVol (true);

    EngineConfig cfg;
    juce::String profileError;
    cfg.profile = Profiles::load (s.profile, profileError);
    profileNotice = profileError.isEmpty() ? juce::String() : profileError + " (using the generic profile)";
    cfg.layout = s.layout.toStdString();
    cfg.knobsTarget = s.knobsTarget;
    auto choiceOf = [] (juce::RangedAudioParameter* p, const std::vector<std::string>& names, const std::string& fallback) {
        if (p == nullptr)
            return fallback;
        auto i = (size_t) std::lround (p->convertFrom0to1 (p->getValue()));
        return i < names.size() ? names[i] : fallback;
    };
    auto intOf = [] (juce::RangedAudioParameter* p, int fallback) {
        return p != nullptr ? (int) std::lround (p->convertFrom0to1 (p->getValue())) : fallback;
    };
    cfg.mode = choiceOf (params.voiceMode, voiceModeNames(), "poly");
    cfg.arpRate = choiceOf (params.arpRate, arpRateNames(), "1/16");
    cfg.arpPattern = choiceOf (params.arpPattern, arpPatternNames(), "up");
    cfg.arpOctaves = intOf (params.arpOctaves, 1);
    cfg.arpGate = intOf (params.arpGate, 50) / 100.0;
    cfg.bpm = hostBpm.load() > 0 ? hostBpm.load() : (double) intOf (params.arpBpm, 120);
    lastArpKey = {};
    // start from the plugin's current parameter values
    for (int i = 0; i < kNumParams; ++i)
        if (auto* p = params.ints[(size_t) i])
            cfg.patch.get ((Param) i) = (int) std::lround (p->convertFrom0to1 (p->getValue()));
    if (params.waveform)
        cfg.patch.waveform = waveformNames()[(size_t) std::lround (params.waveform->convertFrom0to1 (params.waveform->getValue()))];
    if (params.filterMode)
        cfg.patch.filterMode = filterModeNames()[(size_t) std::lround (params.filterMode->convertFrom0to1 (params.filterMode->getValue()))];
    currentVelocity (cfg.velocity, cfg.velocityAmount);
    engine = std::make_unique<Engine> (*flusher, cfg, presets());
    if (midiMode && midiEnc)
    {
        midiEnc->attach (*engine);   // before initChip: it sends the first patch CCs
        midiArpCfg = s.arpBy == "board";
        midiArpState = -1;
        lastBoardArpKey.clear();
        midiEnc->setBendByBoard (s.bendBy == "board");
        syncMidiOut();   // board arp on or off, once
    }
    lastFx = effectsFrom (params.fx);
    engine->setEffects (lastFx);   // used with 8 SIDs or more in poly layout
    for (size_t i = 0; i < keptPresets.size() && i < engine->parts.size(); ++i)
    {
        auto& part = engine->parts[i];
        const auto& a = keptPresets[i].patch;
        const auto& b = part.patch;
        bool same = a.waveform == b.waveform && a.pulseWidth == b.pulseWidth && a.attack == b.attack && a.decay == b.decay
                 && a.sustain == b.sustain && a.release == b.release && a.filterMode == b.filterMode && a.cutoff == b.cutoff
                 && a.resonance == b.resonance && a.volume == b.volume;
        if (keptPresets[i].index >= 0 && same)   // the same sound: still that preset
        {
            part.patch.name = a.name;
            part.presetIndex = keptPresets[i].index;
        }
    }
    for (int i = 0; i < kNumParams; ++i)
        lastParam[(size_t) i] = seenParam[(size_t) i] = cfg.patch.get ((Param) i);
    for (auto& e : echoes)
        e.clear();
    auto wi = (int) (std::find (waveformNames().begin(), waveformNames().end(), cfg.patch.waveform) - waveformNames().begin());
    auto fi = (int) (std::find (filterModeNames().begin(), filterModeNames().end(), cfg.patch.filterMode) - filterModeNames().begin());
    lastParam[(size_t) kNumParams] = seenParam[(size_t) kNumParams] = wi;
    lastParam[(size_t) kNumParams + 1] = seenParam[(size_t) kNumParams + 1] = fi;
    auto vi = (int) (std::find (voiceModeNames().begin(), voiceModeNames().end(), cfg.mode) - voiceModeNames().begin());
    lastParam[(size_t) kNumParams + 2] = seenParam[(size_t) kNumParams + 2] = vi;

    audioError = {};
    lanDenied = false;
    lastLanCheck = -100;   // a new address: check it at once if it can't be reached
    audioRetryS = 0.5;   // a first failure is tried again after 1 s
    if (s.hearC64 && ! usb && ! midi)
        startAudio (s);

    discardHostMidi();   // drop host MIDI that piled up while disconnected (before "connected" shows)
    engine->initChip();
    try
    {
        flusher->flush();
        setStatus (BridgeStatus::State::connected, "Connected to " + target + " via " + via);
    }
    catch (const std::exception& e)
    {
        setStatus (BridgeStatus::State::retrying, "Cannot reach " + target + ": " + e.what());
    }
    flusher->start();

    auto controlsPort = s.encoderPort.isNotEmpty() ? s.encoderPort : juce::String (cfg.profile.controlsPortHere());
    auto notesPort = s.notePort;
    if (notesPort.isEmpty() && standaloneApp)
        notesPort = cfg.profile.notesPortHere().empty() ? juce::String ("*") : juce::String (cfg.profile.notesPortHere());   // "*" = first input
    requestDirectPorts (notesPort, controlsPort != notesPort ? controlsPort : juce::String());
    return true;
}

std::vector<uint16_t> BridgeController::sidBases (const BridgeSettings& s, const juce::String& hostOnly, int port)
{
    // what the C64U has mapped (sockets = real chips, UltiSIDs = emulated); a quick failure is
    // tried twice more when it decides the SIDs: macOS can refuse a just-launched app's first
    // local-network connections for a moment
    juce::String voicesProblem;
    bool many = applyVoices (s, hostOnly, port, voicesProblem);
    bool autoBases = many || s.bases.trim().isEmpty() || s.bases.trim().equalsIgnoreCase ("auto");
    std::vector<FoundSid> found;
    std::string error;
    bool detected = false;
    for (int attempt = 0; attempt < (autoBases ? 3 : 1) && ! threadShouldExit(); ++attempt)
    {
        auto t0 = juce::Time::getMillisecondCounterHiRes();
        detected = detectSids (hostOnly.toStdString(), port, s.password.toStdString(), found, error, many);
        if (detected || juce::Time::getMillisecondCounterHiRes() - t0 > 300 || attempt == 2)
            break;
        juce::Thread::sleep (400);
    }
    if (many)
    {
        // the C64U took the settings: it must now list all 8 UltiSID parts
        auto parts = std::count_if (found.begin(), found.end(), [] (const FoundSid& f) {
            return std::any_of (f.sources.begin(), f.sources.end(), [] (const std::string& src) { return src.rfind ("UltiSID", 0) == 0; });
        });
        if (! detected || parts < 8)
        {
            voicesProblem = detected ? "the C64U shows " + juce::String ((int) parts) + " UltiSIDs, not 8" : juce::String (error);
            restoreVoices();
            many = false;
            autoBases = s.bases.trim().isEmpty() || s.bases.trim().equalsIgnoreCase ("auto");
            detected = detectSids (hostOnly.toStdString(), port, s.password.toStdString(), found, error);
        }
    }
    auto hex = [] (uint16_t b) { return juce::String::formatted ("$%04X", (unsigned) b); };
    std::vector<uint16_t> bases;
    sidsProblem = false;
    if (autoBases)
    {
        for (auto& f : found)
            bases.push_back (f.base);
        if (! bases.empty())
            sidsInfo = (many ? juce::String ((int) bases.size() * 3) + " voices: " : juce::String ("Found: "))
                     + juce::String (describeSids (found));
        else
        {
            bases = { 0xD400, 0xD420 };
            sidsProblem = true;
            sidsInfo = detected ? juce::String ("The C64U has no SID mapped: using $D400, $D420")
                                : "Couldn't read the C64U's SID mapping (" + juce::String (error) + "): using $D400, $D420";
        }
    }
    else
    {
        for (auto& b : juce::StringArray::fromTokens (s.bases, ", ;", ""))
            if (b.trim().isNotEmpty())
                bases.push_back ((uint16_t) b.trim().removeCharacters ("$x").getHexValue32());
        if (bases.empty())
            bases.push_back (0xD400);
        juce::StringArray list;
        for (auto b : bases)
            list.add (hex (b));
        sidsInfo = "Using " + list.joinIntoString (", ");
        if (detected)
        {
            sidsInfo << "; the C64U has " << (found.empty() ? juce::String ("no SID mapped") : juce::String (describeSids (found)));
            for (auto b : bases)
                if (std::none_of (found.begin(), found.end(), [b] (const FoundSid& f) { return f.base == b; }))
                {
                    sidsInfo << "; nothing is mapped at " << hex (b);
                    sidsProblem = true;
                }
        }
    }
    if (voicesProblem.isNotEmpty())
    {
        sidsInfo = "Couldn't set up " + s.voices + " voices (" + voicesProblem + "): playing the C64U's own mapping. " + sidsInfo;
        sidsProblem = true;
    }
    if (s.layout == "split" && bases.size() < 2)
    {
        sidsInfo << "; split needs two SIDs: playing poly";
        sidsProblem = true;
    }
    juce::StringArray inUse;
    for (auto b : bases)
        inUse.add (hex (b));
    sidAddresses = inUse.joinIntoString (", ");
    return bases;
}

bool BridgeController::applyVoices (const BridgeSettings& s, const juce::String& hostOnly, int port, juce::String& problem)
{
    auto mode = s.voices == "24" ? MultiSid::ultiSids : s.voices == "30" ? MultiSid::withSockets : MultiSid::off;
    auto key = s.host.trim();
    changedSids = ChangedSids { key, hostOnly, s.password, port, sidrestore::load (key) };
    if (mode == MultiSid::off)
    {
        restoreVoices();   // left changed by an earlier run (killed, or the C64U was away)
        return false;
    }
    std::string body, error;
    if (! getSidAddressing (hostOnly.toStdString(), port, s.password.toStdString(), body, error))
    {
        problem = error;
        changedSids.reset();   // what an earlier run changed stays on file
        return false;
    }
    auto want = multiSidSettings (mode);
    if (changedSids->from.empty())   // as the C64U is now (else as it was before an earlier run)
    {
        changedSids->from = configValues (body, want);
        sidrestore::save (key, changedSids->from);   // before changing anything
    }
    ConfigItems change;
    for (auto& [item, value] : want)
        if (jsonString (body, item) != value)
            change.push_back ({ item, value });
    if (! putSidAddressing (hostOnly.toStdString(), port, s.password.toStdString(), change, error))
    {
        problem = error;
        restoreVoices();
        return false;
    }
    return true;
}

void BridgeController::restoreVoices()
{
    if (! changedSids)
        return;
    auto c = std::move (*changedSids);
    changedSids.reset();
    if (c.from.empty())
        return;
    std::string error;
    if (putSidAddressing (c.host.toStdString(), c.port, c.password.toStdString(), c.from, error))
        sidrestore::clear (c.key);
    // else: kept on file, put back on the next connect (or by a power cycle: nothing was flashed)
}

void BridgeController::startAudio (const BridgeSettings& s)
{
    lastAudioTry = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    HttpTransport::Options o;
    auto hostOnly = s.host.trim();
    if (hostOnly.containsChar (':'))   // host:port (tests, port forwarding)
    {
        o.port = hostOnly.fromLastOccurrenceOf (":", false, false).getIntValue();
        hostOnly = hostOnly.upToLastOccurrenceOf (":", false, false);
    }
    juce::String error;
    if (audio.start (hostOnly.toStdString(), o.port, s.password.toStdString(), error))
    {
        audioError = {};
        audioRetryS = 1.0;
    }
    else
    {
        audioError = "C64 audio not started: " + error;
        audioRetryS = juce::jmin (8.0, audioRetryS * 2);
    }
}

void BridgeController::requestDirectPorts (const juce::String& notes, const juce::String& controls)
{
    {
        std::lock_guard g (directMutex);
        if (notes == wantNotes && controls == wantControls)
            return;
        wantNotes = notes;
        wantControls = controls;
    }
    ++portRequests;
    juce::MessageManager::callAsync ([weak = juce::WeakReference<BridgeController> (this)] {
        if (auto* self = weak.get())
            self->openDirectPorts();
    });
}

void BridgeController::openDirectPorts()
{
    JUCE_ASSERT_MESSAGE_THREAD
    juce::String notes, controls;
    {
        std::lock_guard g (directMutex);
        notes = wantNotes;
        controls = wantControls;
    }
    juce::StringArray couldNotOpen;
    auto reopen = [this, &couldNotOpen] (std::unique_ptr<juce::MidiInput>& input, std::atomic<juce::MidiInput*>& ptr,
                                         const juce::String& name) {
        if (input != nullptr && name.isNotEmpty() && input->getName() == name)
            return;   // already open
        ptr = nullptr;
        if (input != nullptr)
            input->stop();
        input.reset();
        if (name.isEmpty())
            return;
        auto id = findInputIdentifier (name);
        if (id.isEmpty())
            return;
        if ((input = juce::MidiInput::openDevice (id, this)))
        {
            ptr = input.get();
            input->start();
        }
        else   // listed but won't open: Windows lets one app at a time have a port
        {
            for (auto& d : juce::MidiInput::getAvailableDevices())
                if (d.identifier == id)
                    couldNotOpen.addIfNotAlreadyThere (d.name);
        }
    };
    if (notes == "*")   // standalone, no port named anywhere: the first input that isn't the controls port
    {
        notes = {};
        for (auto& d : juce::MidiInput::getAvailableDevices())
            if (controls.isEmpty() || ! d.name.containsIgnoreCase (controls))
            {
                notes = d.name;
                break;
            }
    }
    reopen (noteInput, notePtr, notes);
    reopen (encoderInput, encoderPtr, controls);
    directNotes = noteInput != nullptr;
    std::lock_guard g (directMutex);
    busy = couldNotOpen;
    anyBusy = ! busy.isEmpty();
}

juce::StringArray BridgeController::busyPorts() const
{
    std::lock_guard g (directMutex);
    return busy;
}

juce::String BridgeController::openNotesPort() const
{
    auto* in = notePtr.load();
    return in != nullptr ? in->getName() : juce::String();
}

void BridgeController::disconnect()
{
    audio.stop (true);
    requestDirectPorts ({}, {});
    {
        std::lock_guard g (directMutex);
        directNoteEvents.clear();
        directEncoderEvents.clear();
    }
    if (engine)
    {
        keptPresets.clear();
        for (auto& part : engine->parts)
            keptPresets.push_back ({ part.patch, part.presetIndex });
        engine->panic();
    }
    if (flusher)
        flusher->stop (true);
    engine.reset();
    flusher.reset();
    stopClock();   // sends Stop; before the port closes
    if (midiEnc)
    {
        if (midiArpState == 1)
        {
            midiEnc->setArp (false, {}, {}, 1);
            midiEnc->setArpByBoard (false);
        }
        midiEnc->allNotesOff();
    }
    midiArpState = -1;
    midiEnc.reset();
    midiOut.reset();   // closes the port
    midiMode = false;
    if (transport)
        transport->close();
    http = nullptr;
    transport.reset();
    restoreVoices();   // after the last SID write, before another bridge may take the C64U
    releaseLock();
}

// ---------------------------------------------------------------- bridge thread

void BridgeController::discardHostMidi()
{
    auto r = fifo.read (fifo.getNumReady());   // consumer side only: safe with the audio thread
    juce::ignoreUnused (r);
    std::lock_guard g (directMutex);
    uiEvents.clear();   // a click made while not connected mustn't play on connecting
    heldChannels.fill (0);
}

void BridgeController::applyWritebacks()
{
    for (size_t i = 0; i < writebackParams.size(); ++i)
    {
        float v = writeback[i].exchange (-1.0f);
        if (v >= 0.0f && writebackParams[i] != nullptr)
            writebackParams[i]->setValueNotifyingHost (writebackParams[i]->convertTo0to1 (v));
    }
}

void BridgeController::route (const MidiEvent& e, Port port)
{
    if (port == Port::Notes && e.data1 >= 0 && e.data1 < 128)
    {
        auto bit = (uint16_t) (1u << (e.channel & 15));
        if (e.type == MidiEvent::Type::NoteOn && e.data2 > 0)
            heldChannels[(size_t) e.data1] |= bit;
        else if (e.type == MidiEvent::Type::NoteOff || e.type == MidiEvent::Type::NoteOn)   // velocity 0 = off
            heldChannels[(size_t) e.data1] &= (uint16_t) ~bit;
    }
    if (! learnFeed (e, port))
        engine->handle (e, port);
}

void BridgeController::drainEvents()
{
    // host MIDI (ignored while a direct note port is open: avoids doubled notes)
    auto r = fifo.read (fifo.getNumReady());
    if (! directNotes)
    {
        for (int i = 0; i < r.blockSize1; ++i) route (fifoData[(size_t) (r.startIndex1 + i)], Port::Notes);
        for (int i = 0; i < r.blockSize2; ++i) route (fifoData[(size_t) (r.startIndex2 + i)], Port::Notes);
    }
    std::vector<MidiEvent> notes, enc, ui;
    {
        std::lock_guard g (directMutex);
        notes.swap (directNoteEvents);
        enc.swap (directEncoderEvents);
        ui.swap (uiEvents);
    }
    for (auto& e : notes) route (e, Port::Notes);
    for (auto& e : ui) route (e, Port::Notes);
    for (auto& e : enc) route (e, Port::Controls);

    std::vector<std::function<void (Engine&)>> cmds;
    {
        std::lock_guard g (cmdMutex);
        cmds.swap (commands);
    }
    for (auto& c : cmds) c (*engine);
}

msid::Effects effectsFrom (const FxParams& f)
{
    auto iv = [] (juce::RangedAudioParameter* p, int fallback) {
        return p != nullptr ? (int) std::lround (p->convertFrom0to1 (p->getValue())) : fallback;
    };
    Effects d, e;
    e.layers = iv (f.layers, d.layers);
    for (size_t i = 0; i < 4; ++i)
    {
        e.layer[i].preset = iv (f.preset[i], -1);
        e.layer[i].transpose = iv (f.transpose[i], 0);
        e.layer[i].detune = iv (f.detune[i], 0);
        e.layer[i].level = iv (f.level[i], 100) / 100.0;
    }
    e.echoRepeats = iv (f.echoRepeats, d.echoRepeats);
    auto ti = iv (f.echoTime, 1);
    e.echoTime = ti >= 0 && ti < (int) echoTimeNames().size() ? echoTimeNames()[(size_t) ti] : d.echoTime;
    e.echoFeedback = iv (f.echoFeedback, 50) / 100.0;
    e.echoDarken = iv (f.echoDarken, 30) / 100.0;
    e.unisonVoices = iv (f.unisonVoices, d.unisonVoices);
    e.unisonSpread = iv (f.unisonSpread, d.unisonSpread);
    e.drift = iv (f.drift, 0) / 100.0;
    e.filterEnv = iv (f.filterEnv, 0) != 0;
    e.envAmount = iv (f.envAmount, 50) / 100.0;
    e.envDecay = iv (f.envDecay, 400) / 1000.0;
    return e;
}

void BridgeController::currentVelocity (std::string& mode, double& amount) const
{
    if (params.velocity)
    {
        auto i = (int) std::lround (params.velocity->convertFrom0to1 (params.velocity->getValue()));
        mode = velocityModes()[juce::jlimit (0, velocityModes().size() - 1, i)].toStdString();
    }
    if (params.velocityAmount)
        amount = (double) std::lround (params.velocityAmount->convertFrom0to1 (params.velocityAmount->getValue())) / 100.0;
}

void BridgeController::syncParams()
{
    // velocity response: host/GUI -> engine only (nothing on the MIDI side changes it)
    {
        std::string mode = engine->velocityMode();
        double amount = engine->velocityAmount();
        currentVelocity (mode, amount);
        if (mode != engine->velocityMode() || std::lround (amount * 100) != std::lround (engine->velocityAmount() * 100))
            engine->setVelocity (mode, amount);
    }

    // Two sources of truth meet here: the plugin parameters (host automation, GUI) and the
    // engine's patch (MIDI CCs, encoders, presets). Rules, per parameter slot:
    //   * the parameter moved since we last looked (v != seen) and it is not one of our own
    //     write-backs landing (echo)  -> a host/GUI change: push it into the engine;
    //   * the engine's value differs from what we last knew (ev != last) -> post a write-back.
    // Write-backs land on the message thread a little later; until then the parameter keeps
    // showing an older value, which must not count as a host change (it would drag the engine
    // back mid-sweep).
    auto& part0 = engine->parts[0];
    auto post = [this] (size_t slot, int plain) {
        writeback[slot].store ((float) plain);
        auto& e = echoes[slot];
        e.push_back (plain);
        if (e.size() > 64)
            e.erase (e.begin());
    };
    auto isEcho = [this] (size_t slot, int v) {
        auto& e = echoes[slot];
        auto it = std::find (e.begin(), e.end(), v);
        if (it == e.end())
            return false;
        e.erase (e.begin(), it + 1);   // this and anything older has now landed
        return true;
    };

    for (int i = 0; i < kNumParams; ++i)
    {
        auto slot = (size_t) i;
        auto* p = params.ints[slot];
        if (p == nullptr)
            continue;
        int v = (int) std::lround (p->convertFrom0to1 (p->getValue()));
        if (v != seenParam[slot])
        {
            seenParam[slot] = v;
            if (! isEcho (slot, v))
            {
                echoes[slot].clear();
                for (auto* part : engine->patchParts())
                    engine->setParam (*part, (Param) i, v / (double) paramMax ((Param) i));
            }
        }
        int ev = part0.patch.get ((Param) i);
        if (ev != lastParam[slot])
        {
            lastParam[slot] = ev;
            if (ev != seenParam[slot])
                post (slot, ev);
        }
    }

    auto syncChoice = [&] (size_t slot, juce::RangedAudioParameter* p, const std::vector<std::string>& names,
                           const std::string& engineValue, const std::function<void (const std::string&)>& apply) {
        if (p == nullptr)
            return;
        int v = (int) std::lround (p->convertFrom0to1 (p->getValue()));
        if (v != seenParam[slot])
        {
            seenParam[slot] = v;
            if (! isEcho (slot, v) && v >= 0 && v < (int) names.size())
            {
                echoes[slot].clear();
                apply (names[(size_t) v]);
            }
        }
        int ev = (int) (std::find (names.begin(), names.end(), engineValue) - names.begin());
        if (ev < (int) names.size() && ev != lastParam[slot])
        {
            lastParam[slot] = ev;
            if (ev != seenParam[slot])
                post (slot, ev);
        }
    };
    auto patchAll = [this] (auto setter) {
        return [this, setter] (const std::string& v) {
            PatchUpdate u;
            setter (u, v);
            for (auto* part : engine->patchParts())
                engine->applyPatch (*part, u);
        };
    };
    syncChoice ((size_t) kNumParams, params.waveform, waveformNames(), part0.patch.waveform,
                patchAll ([] (PatchUpdate& u, const std::string& v) { u.waveform = v; }));
    syncChoice ((size_t) kNumParams + 1, params.filterMode, filterModeNames(), part0.patch.filterMode,
                patchAll ([] (PatchUpdate& u, const std::string& v) { u.filterMode = v; }));
    // board arp: the engine plays poly while the parameter says arp, and must not write that back
    const std::string shownVoice = midiArpState == 1 && engine->voiceMode() == "poly" ? std::string ("arp") : engine->voiceMode();
    syncChoice ((size_t) kNumParams + 2, params.voiceMode, voiceModeNames(), shownVoice,
                [this] (const std::string& v) { engine->setVoiceMode (v); });

    // arpeggiator settings: host/GUI -> engine; tempo from the host when it has one
    auto choiceOf = [] (juce::RangedAudioParameter* p, const std::vector<std::string>& names, const std::string& fallback) {
        if (p == nullptr)
            return fallback;
        auto i = (size_t) std::lround (p->convertFrom0to1 (p->getValue()));
        return i < names.size() ? names[i] : fallback;
    };
    auto intOf = [] (juce::RangedAudioParameter* p, int fallback) {
        return p != nullptr ? (int) std::lround (p->convertFrom0to1 (p->getValue())) : fallback;
    };
    auto arpRateNow = choiceOf (params.arpRate, arpRateNames(), "1/16");
    auto pattern = choiceOf (params.arpPattern, arpPatternNames(), "up");
    int octaves = intOf (params.arpOctaves, 1), gate = intOf (params.arpGate, 50);
    auto key = arpRateNow + "|" + pattern + "|" + std::to_string (octaves) + "|" + std::to_string (gate);
    if (key != lastArpKey)
    {
        lastArpKey = key;
        engine->setArp (arpRateNow, pattern, octaves, gate / 100.0);
    }
    double tempo = hostBpm.load() > 0 ? hostBpm.load() : (double) intOf (params.arpBpm, 120);
    if (std::abs (tempo - engine->bpm()) > 1e-6)
        engine->setBpm (tempo);
    tempoNow = engine->bpm();
    syncMidiOut();
}

void BridgeController::syncMidiOut()
{
    if (! midiMode || ! midiEnc || ! engine)
        return;
    if (midiOptsDirty.exchange (false))
    {
        const auto s = getSettings();
        midiArpCfg = s.arpBy == "board";
        midiEnc->setBendByBoard (s.bendBy == "board");
    }
    std::string voice = "poly", rate = "1/16", pattern = "up";
    int octaves = 1;
    auto index = [] (juce::RangedAudioParameter* p) { return (size_t) std::lround (p->convertFrom0to1 (p->getValue())); };
    if (params.voiceMode && index (params.voiceMode) < voiceModeNames().size())
        voice = voiceModeNames()[index (params.voiceMode)];
    if (params.arpRate && index (params.arpRate) < arpRateNames().size())
        rate = arpRateNames()[index (params.arpRate)];
    if (params.arpPattern && index (params.arpPattern) < arpPatternNames().size())
        pattern = arpPatternNames()[index (params.arpPattern)];
    if (params.arpOctaves)
        octaves = (int) index (params.arpOctaves);

    clockBpm = engine->bpm();
    const int want = midiArpCfg && voice == "arp" ? 1 : 0;
    if (want != midiArpState)
    {
        const int was = midiArpState;
        midiArpState = want;
        if (want == 1)
        {
            engine->setVoiceMode ("poly");   // the board arpeggiates
            midiEnc->setArpByBoard (true);
            midiEnc->setArpChannel (engine->parts.empty() || engine->parts[0].channel < 1 ? 1 : engine->parts[0].channel);
            lastBoardArpKey.clear();
        }
        else
        {
            stopClock();
            midiEnc->setArp (false, {}, {}, 1);
            midiEnc->setArpByBoard (false);
            if (was == 1)
                engine->setVoiceMode (voice);   // SIDwire's own arp, when the parameter says arp
        }
    }
    if (midiArpState != 1)
        return;
    const auto key = rate + "|" + pattern + "|" + std::to_string (octaves);
    if (key != lastBoardArpKey)
    {
        lastBoardArpKey = key;
        midiEnc->setArp (true, rate, pattern, octaves);
    }
    if (! clockThread.joinable())
        startClock (midiOut.get());
}

void BridgeController::startClock (juce::MidiOutput* out)
{
    stopClock();
    if (out == nullptr)
        return;
    clockStop = false;
    clockThread = std::thread ([this, out] { clockLoop (out); });
}

void BridgeController::stopClock()
{
    if (! clockThread.joinable())
        return;
    clockStop = true;
    clockThread.join();
}

/// Own thread: 24 pulses per quarter on an absolute schedule. Reads clockBpm (atomic) only.
void BridgeController::clockLoop (juce::MidiOutput* out)
{
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    auto seconds = [&t0] { return std::chrono::duration<double> (Clock::now() - t0).count(); };
    auto sendByte = [this, out] (uint8_t b) {
        std::lock_guard g (midiSendMutex);
        out->sendMessageNow (juce::MidiMessage ((int) b));   // one byte realtime message
    };
    MidiClockGen gen;
    gen.setBpm (clockBpm.load());
    sendByte (gen.start (seconds()));
    auto next = Clock::now();
    while (! clockStop.load())
    {
        const double bpm = clockBpm.load();
        if (std::abs (bpm - gen.bpm()) > 1e-6)
            gen.setBpm (bpm);
        for (int n = gen.due (seconds()); n > 0; --n)
            sendByte (MidiClockGen::kPulse);
        next += std::chrono::milliseconds (1);
        if (next < Clock::now() - std::chrono::milliseconds (100))
            next = Clock::now();   // far behind (suspend): do not replay the schedule
        std::this_thread::sleep_until (next);
    }
    sendByte (gen.stop());
}

void BridgeController::syncEffects()
{
    // host/GUI -> engine. Before the MIDI that came with it: a change of layers or repeats
    // releases what sounds, and must not cut a note that came after it
    auto fx = effectsFrom (params.fx);
    if (! (fx == lastFx))
    {
        lastFx = fx;
        engine->setEffects (fx);
    }
}

void BridgeController::publishStatus()
{
    double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    if (now - rateT0 >= 1.0)
    {
        rate = (flusher->writesSent - rateW0) / (now - rateT0);
        rateT0 = now;
        rateW0 = flusher->writesSent;
    }
    // a MIDI port another app had: try it again now and then, so closing it there is enough
    if (anyBusy && now - lastBusyRetry > 3.0)
    {
        lastBusyRetry = now;
        juce::MessageManager::callAsync ([weak = juce::WeakReference<BridgeController> (this)] {
            if (auto* self = weak.get())
                self->openDirectPorts();
        });
    }
    // can't reach the C64U: ask macOS whether Local Network privacy is the reason (every few s)
    if (flusher->connected)
        lanDenied = false;
    else if (now - lastLanCheck > 5.0 && getSettings().transport != "usbsid" && ! midiMode)
    {
        lastLanCheck = now;
        lanDenied = localnet::denied (getSettings().host.trim().upToFirstOccurrenceOf (":", false, false));
    }
    std::lock_guard g (statusMutex);
    auto host = getSettings().host.trim();
    st.lanBlocked = ! flusher->connected && lanDenied;
    if (flusher->connected)
    {
        {
            std::lock_guard sg (settingsMutex);
            settings.setupDone = true;   // the window opens on Play from now on
        }
        st.state = BridgeStatus::State::connected;
        st.message = "Connected to " + (midiMode ? midiPortName : host) + " via " + via;
    }
    else
    {
        st.state = BridgeStatus::State::retrying;
        st.message = lanDenied ? localnet::hint() : "Retrying " + host + ": " + juce::String (flusher->lastError());
    }
    st.latencyMs = http ? http->medianLatencyMs() : 0.0;   // DMA writes have no reply to time
    st.writesPerSec = rate;
    if (audio.isActive())
    {
        auto a = audio.stats();
        st.audio = a.receiving ? "C64 audio " + juce::String (juce::roundToInt (a.bufferMs)) + " ms buffer, "
                                     + juce::String ((juce::int64) a.lost) + " lost"
                               : juce::String ("C64 audio: no packets yet (firewall?)");
    }
    else
        st.audio = audioError;
    st.via = via;
    st.ccMap = midiMode ? midiCcNote : juce::String();
    st.errors = flusher->errors;
    st.presetName = engine->parts[0].patch.name;
    st.profileName = engine->config().profile.name;
    st.profile = engine->config().profile;
    {
        std::lock_guard pg (presetsMutex);
        st.notice = profileNotice;
        st.sids = sidsInfo;
        st.sidAddresses = sidAddresses;
        st.sidsProblem = sidsProblem;
        if (presetsNotice.isNotEmpty())
            st.notice << (st.notice.isEmpty() ? "" : "; ") << presetsNotice;
    }
    st.layout = engine->layout;
    st.voices.clear();
    const auto& fx = engine->effects();
    bool fxOn = engine->effectsActive();
    for (auto& part : engine->parts)
    {
        juce::String group = ! fxOn                          ? juce::String()
                           : part.role == Part::Role::echo  ? "Echo " + juce::String (part.layer)
                           : fx.layers > 1                  ? "Layer " + juce::String (part.layer + 1)
                                                            : juce::String();
        for (auto& s : part.slots)
            st.voices.push_back ({ flusher->states[(size_t) s.sid].base, s.voice, s.note.value_or (-1), s.gated,
                                   s.gated && s.note ? *s.note + (int) std::lround (engine->pitchOffset (part, s)) : -1, group });
    }
    // the voices by slot order: SIDs are listed by address, so sort the tiles back into place
    std::stable_sort (st.voices.begin(), st.voices.end(), [] (const VoiceView& a, const VoiceView& b) { return a.base < b.base; });
    st.effectsAvailable = fxOn;
    st.effectsInfo = {};
    if (fxOn)
    {
        bool perNote = (fx.unisonVoices > 1 || fx.filterEnv) && engine->voiceMode() != "mono" && engine->voiceMode() != "unison";
        juce::StringArray bits;
        for (auto& part : engine->parts)
        {
            int n = (int) part.sids.size();
            auto sids = juce::String (n) + (n == 1 ? " SID" : " SIDs");
            if (part.role == Part::Role::echo)
                continue;
            int notes = perNote ? n : n * 3;
            bits.add ((fx.layers > 1 ? "Layer " + juce::String (part.layer + 1) + ": " : juce::String()) + sids + ", "
                      + juce::String (notes) + (notes == 1 ? " note" : " notes"));
        }
        if (fx.echoRepeats > 0)
            bits.add ("echo: " + juce::String (fx.echoRepeats) + (fx.echoRepeats == 1 ? " SID" : " SIDs") + ", 3 notes each");
        st.effectsInfo = bits.joinIntoString (juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")));
    }
    st.held.reset();
    for (size_t n = 0; n < heldChannels.size(); ++n)
        st.held[n] = heldChannels[n] != 0;
}

void BridgeController::run()
{
    double lastPublish = 0, lastService = 0;
    while (! threadShouldExit())
    {
        double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (reconnectRequested.exchange (false))
        {
            disconnect();
            connect();
            lastRetry = now;
        }
        else if (! engine && now - lastRetry > 2.0)
        {
            // locked out / no host yet: try again (e.g. after bridge.py quits)
            lastRetry = now;
            connect();
        }
        if (engine)
        {
            // a stream that would not start (macOS can refuse a just-launched app's first
            // local-network connections for a moment) is tried again until it does
            if (! audio.isActive() && now - lastAudioTry > audioRetryS && getSettings().hearC64)
                startAudio (getSettings());
            syncEffects();
            drainEvents();
            learnTick (now);
            syncParams();
            // the arpeggiator, echoes and filter sweeps step in service(): every couple of ms then, else every 20 ms
            bool timed = engine->voiceMode() == "arp"
                      || (engine->effectsActive() && (engine->effects().echoRepeats > 0 || engine->effects().filterEnv));
            if (now - lastService > (timed ? 0.002 : 0.02))
            {
                engine->service();   // mute released voices (6581 leak hum)
                lastService = now;
            }
            if (now - lastPublish > 0.05)
            {
                publishStatus();
                lastPublish = now;
            }
        }
        else
        {
            discardHostMidi();   // nothing to play into
            std::lock_guard g (cmdMutex);
            commands.clear();
        }
        wait (1);
    }
    disconnect();
}
