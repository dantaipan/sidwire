#include "msid/Engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace msid {

// ---------------------------------------------------------------- names / tables

namespace {
const char* kParamNames[kNumParams] = { "pulse_width", "cutoff", "resonance", "attack",
                                        "decay", "sustain", "release", "volume" };
const int kParamMax[kNumParams] = { 4095, 2047, 15, 15, 15, 15, 15, 15 };
// SID release times for the full envelope, by release nibble (datasheet), seconds
const double kReleaseS[16] = { 0.006, 0.024, 0.048, 0.072, 0.114, 0.168, 0.204, 0.24,
                               0.3, 0.75, 1.5, 2.4, 3.0, 9.0, 15.0, 24.0 };

const std::vector<std::pair<std::string, int>> kWaveforms {
    { "tri", TRI }, { "saw", SAW }, { "pulse", PULSE }, { "noise", NOISE },
    { "tri+saw", TRI | SAW }, { "tri+pulse", TRI | PULSE }, { "saw+pulse", SAW | PULSE },
    { "tri+saw+pulse", TRI | SAW | PULSE } };
const std::vector<std::pair<std::string, int>> kFilterModes {
    { "off", 0 }, { "lp", LP }, { "bp", BP }, { "hp", HP }, { "lp+hp", LP | HP },
    { "lp+bp", LP | BP }, { "bp+hp", BP | HP }, { "lp+bp+hp", LP | BP | HP } };

const std::vector<std::string> kVoiceModes { "poly", "mono", "unison", "octave", "fifth", "chord", "arp" };
const std::vector<std::pair<std::string, int>> kArpRates { { "1/4", 1 }, { "1/8", 2 }, { "1/8T", 3 }, { "1/16", 4 }, { "1/16T", 6 }, { "1/32", 8 } };
const std::vector<std::string> kArpPatterns { "up", "down", "up-down", "random", "as played" };

const std::vector<std::pair<std::string, double>> kEchoTimes { { "1/4", 1.0 }, { "1/8", 0.5 }, { "1/8.", 0.75 }, { "1/8T", 1.0 / 3 }, { "1/16", 0.25 } };

/// A fixed number in -1..1 for a SID (drift): the same every run.
double fixedRandom (int sid, uint32_t salt)
{
    uint32_t x = (uint32_t) (sid + 1) * 2654435761u ^ salt;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return (double) (x % 20001u) / 10000.0 - 1.0;
}

std::vector<int> stackFor (const std::string& mode)
{
    if (mode == "octave") return { 0, 12 };
    if (mode == "fifth") return { 0, 7 };
    if (mode == "chord") return { 0, 7, 12 };
    return {};
}

int arpStepsPerBeat (const std::string& rate)
{
    for (auto& [k, v] : kArpRates)
        if (k == rate)
            return v;
    return 4;
}

template <typename T>
std::vector<std::string> keys (const T& table)
{
    std::vector<std::string> out;
    for (auto& [k, v] : table)
        out.push_back (k);
    return out;
}
} // namespace

const char* paramName (Param p) { return kParamNames[(int) p]; }
const std::vector<std::string>& voiceModeNames() { return kVoiceModes; }
const std::vector<std::string>& arpRateNames()
{
    static const auto names = keys (kArpRates);
    return names;
}
const std::vector<std::string>& arpPatternNames() { return kArpPatterns; }

const std::vector<std::string>& echoTimeNames()
{
    static const auto names = keys (kEchoTimes);
    return names;
}

double echoBeats (const std::string& name)
{
    for (auto& [k, v] : kEchoTimes)
        if (k == name)
            return v;
    return 0.5;
}

std::optional<SidBudget> sidBudget (int nSids, int layers, int repeats)
{
    layers = std::max (1, layers);
    repeats = std::max (0, repeats);
    int rest = nSids - repeats;
    if (rest < layers)
        return std::nullopt;
    SidBudget b;
    int next = 0;
    for (int l = 0; l < layers; ++l)
    {
        int count = rest / layers + (l < rest % layers ? 1 : 0);
        std::vector<int> sids;
        for (int i = 0; i < count; ++i)
            sids.push_back (next++);
        b.layers.push_back (sids);
    }
    for (int k = 0; k < repeats; ++k)
        b.taps.push_back (next++);
    return b;
}
int paramMax (Param p) { return kParamMax[(int) p]; }

std::optional<Param> paramFromName (const std::string& n)
{
    for (int i = 0; i < kNumParams; ++i)
        if (n == kParamNames[i])
            return (Param) i;
    return std::nullopt;
}

const std::vector<std::string>& waveformNames()
{
    static const auto names = keys (kWaveforms);
    return names;
}

std::optional<int> waveformBits (const std::string& name)
{
    for (auto& [k, v] : kWaveforms)
        if (k == name)
            return v;
    return std::nullopt;
}

const std::vector<std::string>& filterModeNames()
{
    static const auto names = keys (kFilterModes);
    return names;
}

std::optional<int> filterModeBits (const std::string& name)
{
    for (auto& [k, v] : kFilterModes)
        if (k == name)
            return v;
    return std::nullopt;
}

int& Patch::get (Param p)
{
    switch (p)
    {
        case Param::PulseWidth: return pulseWidth;
        case Param::Cutoff:     return cutoff;
        case Param::Resonance:  return resonance;
        case Param::Attack:     return attack;
        case Param::Decay:      return decay;
        case Param::Sustain:    return sustain;
        case Param::Release:    return release;
        case Param::Volume:     return volume;
    }
    throw std::logic_error ("bad Param");
}

PatchUpdate PatchUpdate::full (const Patch& p)
{
    PatchUpdate u;
    u.name = p.name; u.waveform = p.waveform; u.filterMode = p.filterMode;
    u.pulseWidth = p.pulseWidth; u.attack = p.attack; u.decay = p.decay; u.sustain = p.sustain;
    u.release = p.release; u.cutoff = p.cutoff; u.resonance = p.resonance; u.volume = p.volume;
    u.filterVoices = p.filterVoices;
    return u;
}

// ---------------------------------------------------------------- engine

Engine::Engine (Flusher& f, EngineConfig c, std::vector<Preset> presets)
    : fl (f), cfg (std::move (c)), presetList (std::move (presets))
{
    now = [] { return std::chrono::duration<double> (std::chrono::steady_clock::now().time_since_epoch()).count(); };
    buildParts();
    setVelocityFields (cfg.velocity, cfg.velocityAmount);
    setArp (cfg.arpRate, cfg.arpPattern, cfg.arpOctaves, cfg.arpGate, cfg.bpm);
    if (std::find (kVoiceModes.begin(), kVoiceModes.end(), cfg.mode) == kVoiceModes.end())
        throw std::invalid_argument ("voice mode must be poly, mono, unison, octave, fifth, chord or arp, not '" + cfg.mode + "'");
    vmode = cfg.mode;
    setOffsets();
    if (cfg.filterCycle.empty())
        throw std::invalid_argument ("filterCycle is empty");
    for (auto& m : cfg.filterCycle)
        if (! filterModeBits (m))
            throw std::invalid_argument ("unknown filter mode in filterCycle: '" + m + "'");
}

// ---------------------------------------------------------------- parts and effects

namespace {
void mergeInto (Patch& p, const PatchUpdate& u)
{
    if (u.name) p.name = *u.name;
    if (u.waveform) p.waveform = *u.waveform;
    if (u.pulseWidth) p.pulseWidth = *u.pulseWidth;
    if (u.attack) p.attack = *u.attack;
    if (u.decay) p.decay = *u.decay;
    if (u.sustain) p.sustain = *u.sustain;
    if (u.release) p.release = *u.release;
    if (u.filterMode) p.filterMode = *u.filterMode;
    if (u.filterVoices) p.filterVoices = *u.filterVoices;
    if (u.cutoff) p.cutoff = *u.cutoff;
    if (u.resonance) p.resonance = *u.resonance;
    if (u.volume) p.volume = *u.volume;
}

/// What decides the parts: a change of it rebuilds them.
std::string shapeKey (int nSids, const std::string& layout, const Effects& fx)
{
    if (nSids < kEffectsMinSids || layout == "split")
        return "-";
    return std::to_string (fx.layers) + "|" + std::to_string (fx.echoRepeats);
}

double spreadOffset (int voice, int voices, int spreadCents)
{
    if (voices <= 1)
        return 0.0;
    return ((double) voice / (voices - 1) - 0.5) * spreadCents / 100.0;
}
} // namespace

void Engine::buildParts()
{
    int n = (int) fl.states.size();
    bool split = cfg.layout == "split" && n > 1;
    layout = split ? "split" : "poly";
    Patch first = parts.empty() ? cfg.patch : parts[0].patch;
    int firstPreset = parts.empty() ? -1 : parts[0].presetIndex;
    fxActive = ! split && n >= kEffectsMinSids;
    std::optional<SidBudget> budget;
    if (fxActive)
        budget = sidBudget (n, fx.layers, fx.echoRepeats);
    fxActive = fxActive && budget.has_value();

    struct Group { int channel; std::vector<int> sids; Part::Role role; int layer; };
    std::vector<Group> groups;
    if (fxActive)
    {
        for (size_t l = 0; l < budget->layers.size(); ++l)
            groups.push_back ({ cfg.profile.channel, budget->layers[l], Part::Role::layer, (int) l });
        for (size_t k = 0; k < budget->taps.size(); ++k)
            groups.push_back ({ -1, { budget->taps[k] }, Part::Role::echo, (int) k + 1 });   // plays no MIDI
    }
    else if (split)
    {
        for (int i = 0; i < n; ++i)
            groups.push_back ({ i + 1, { i }, Part::Role::layer, 0 });
    }
    else
    {
        std::vector<int> all;
        for (int i = 0; i < n; ++i)
            all.push_back (i);
        groups.push_back ({ cfg.profile.channel, all, Part::Role::layer, 0 });
    }

    parts.clear();
    for (size_t i = 0; i < groups.size(); ++i)
    {
        Part p;
        p.index = (int) i;
        p.channel = groups[i].channel;
        p.sids = groups[i].sids;
        p.role = groups[i].role;
        p.layer = groups[i].layer;
        for (int s : p.sids)   // every voice, in every mode
            for (int v = 0; v < kNumVoices; ++v)
            {
                Slot sl;
                sl.sid = s;
                sl.voice = v;
                p.slots.push_back (sl);
            }
        p.patch = first;
        if (fxActive && p.role == Part::Role::layer)
        {
            auto& lf = fx.layer[(size_t) p.layer];
            if (p.layer > 0)
            {
                p.transpose = lf.transpose;
                p.detune = lf.detune / 100.0;
                p.follows = lf.preset < 0 || presetList.empty();
                if (! p.follows)
                {
                    p.presetIndex = std::clamp (lf.preset, 0, (int) presetList.size() - 1);
                    mergeInto (p.patch, presetList[(size_t) p.presetIndex]);
                }
            }
            else
            {
                p.presetIndex = firstPreset;
                p.transpose = lf.transpose;
                p.detune = lf.detune / 100.0;
            }
            p.level = lf.level;
        }
        else if (p.role == Part::Role::echo)
        {
            p.follows = true;
            p.level = std::pow (std::clamp (fx.echoFeedback, 0.0, 1.0), p.layer);
            p.darken = std::clamp (fx.echoDarken, 0.0, 1.0) * p.layer / std::max (1, fx.echoRepeats);
        }
        else if (i == 0)
            p.presetIndex = firstPreset;
        parts.push_back (std::move (p));
    }
    // echo repeats sound like layer 1, transposed and detuned like it
    for (auto& p : parts)
        if (p.role == Part::Role::echo)
        {
            p.transpose = parts[0].transpose;
            p.detune = parts[0].detune;
        }

    knobPartIdx.clear();
    std::vector<int> playing;
    for (size_t i = 0; i < parts.size(); ++i)
        if (parts[i].role == Part::Role::layer)
            playing.push_back ((int) i);
    if (cfg.knobsTarget == 0)
        knobPartIdx = playing;
    else
        knobPartIdx.push_back (playing[(size_t) (std::min (cfg.knobsTarget, (int) playing.size()) - 1)]);
    slotAt.clear();
    for (auto& p : parts)
        for (auto& s : p.slots)
            slotAt[{ s.sid, s.voice }] = &s;

    driftCents.assign ((size_t) n, 0.0);
    driftCutoff.assign ((size_t) n, 0);
    if (fxActive)
        for (int i = 0; i < n; ++i)
        {
            driftCents[(size_t) i] = 6.0 * fx.drift * fixedRandom (i, 0x5EED);
            driftCutoff[(size_t) i] = (int) std::lround (60.0 * fx.drift * fixedRandom (i, 0xF11E));
        }
    env.assign ((size_t) n, {});
    echoQueue.clear();
    fxShape = shapeKey (n, layout, fx);
}

bool Engine::sidPerNote() const
{
    return fxActive && (fx.unisonVoices > 1 || fx.filterEnv) && vmode != "mono" && vmode != "unison";
}

void Engine::setEffects (const Effects& in)
{
    std::lock_guard g (engineMutex);
    Effects f = in;
    f.layers = std::clamp (f.layers, 1, 4);
    f.echoRepeats = std::clamp (f.echoRepeats, 0, 3);
    f.unisonVoices = std::clamp (f.unisonVoices, 1, 3);
    f.unisonSpread = std::clamp (f.unisonSpread, 0, 100);
    f.drift = std::clamp (f.drift, 0.0, 1.0);
    f.envAmount = std::clamp (f.envAmount, 0.0, 1.0);
    f.envDecay = std::clamp (f.envDecay, 0.02, 5.0);
    for (auto& l : f.layer)
    {
        l.transpose = std::clamp (l.transpose, -24, 24);
        l.detune = std::clamp (l.detune, -100, 100);
        l.level = std::clamp (l.level, 0.0, 1.0);
    }
    if (f == fx)
        return;
    bool perNoteBefore = sidPerNote();
    auto old = fx;
    fx = f;
    bool shapeChanged = shapeKey ((int) fl.states.size(), layout, fx) != fxShape || sidPerNote() != perNoteBefore;
    if (shapeChanged)
    {
        // as for a new voice mode: what sounds is released, then the SIDs get their new jobs
        for (auto& part : parts)
        {
            for (auto& s : part.slots)
                if (s.gated)
                    releaseVoice (s);
            part.monoStack.clear();
            part.arpNotes.clear();
            part.arpRunning = false;
            part.arpGateOff.reset();
        }
        echoQueue.clear();
        bool wasMuted = ! parts.empty() && parts[0].muted;
        buildParts();
        setOffsets();
        for (auto& part : parts)
        {
            part.muted = wasMuted;
            applyPatch (part, PatchUpdate::full (part.patch), true);
        }
        info ("effects: " + std::to_string (fx.layers) + " layer(s), " + std::to_string (fx.echoRepeats) + " repeat(s)");
        return;
    }
    if (! fxActive)
        return;
    // live: levels, transposes, presets, drift, echo shape
    for (auto& part : parts)
    {
        if (part.role == Part::Role::layer)
        {
            auto& lf = fx.layer[(size_t) part.layer];
            part.transpose = lf.transpose;
            part.detune = lf.detune / 100.0;
            part.level = lf.level;
            if (part.layer > 0 && lf.preset != old.layer[(size_t) part.layer].preset)
            {
                part.follows = lf.preset < 0 || presetList.empty();
                if (! part.follows)
                    selectPreset (part, lf.preset);
            }
        }
        else
        {
            part.level = std::pow (fx.echoFeedback, part.layer);
            part.darken = fx.echoDarken * part.layer / std::max (1, fx.echoRepeats);
            part.transpose = parts[0].transpose;
            part.detune = parts[0].detune;
        }
    }
    for (size_t i = 0; i < driftCents.size(); ++i)
    {
        driftCents[i] = 6.0 * fx.drift * fixedRandom ((int) i, 0x5EED);
        driftCutoff[i] = (int) std::lround (60.0 * fx.drift * fixedRandom ((int) i, 0xF11E));
    }
    syncFollowers();
    for (auto& part : parts)
        refreshPart (part);
}

std::vector<Part*> Engine::patchParts()
{
    std::vector<Part*> out;
    for (auto& p : parts)
        if (p.role == Part::Role::layer && (! fxActive || fx.layers == 1 || p.layer == 0))
            out.push_back (&p);
    return out;
}

Part* Engine::layer1()
{
    return parts.empty() ? nullptr : &parts[0];
}

double Engine::pitchOffset (const Part& part, const Slot& slot) const
{
    if (! fxActive)
        return slot.offset;
    return slot.offset + part.transpose + part.detune + driftCents[(size_t) slot.sid] / 100.0;
}

int Engine::cutoffFor (const Part& part, int sidIndex) const
{
    if (! fxActive)
        return part.patch.cutoff;
    double fc = part.patch.cutoff * (1.0 - part.darken) + driftCutoff[(size_t) sidIndex];
    auto& e = env[(size_t) sidIndex];
    if (e.start >= 0)
        fc += e.amount * (2047 - part.patch.cutoff) * e.at;   // at: how much of the sweep is left (1 -> 0)
    return std::clamp ((int) std::lround (fc), 0, 2047);
}

void Engine::refreshPart (Part& part)
{
    auto e = fl.edit();
    for (int i : part.sids)
    {
        auto& st = fl.states[(size_t) i];
        st.setCutoff (cutoffFor (part, i));
        st.setVolume (part.muted ? 0 : volumeFor (part));
    }
    for (auto& s : part.slots)
        if (s.note && s.gated)
            fl.states[(size_t) s.sid].setNote (s.voice, *s.note, part.bend + pitchOffset (part, s));
}

void Engine::syncFollowers()
{
    if (! fxActive || parts.empty())
        return;
    auto u = PatchUpdate::full (parts[0].patch);
    for (auto& p : parts)
        if (p.follows && &p != &parts[0])
        {
            bool muted = p.muted;
            applyPatch (p, u);
            p.presetIndex = parts[0].presetIndex;
            if (muted != p.muted)   // a follower stays as quiet as it was (panic)
            {
                p.muted = muted;
                auto e = fl.edit();
                for (int i : p.sids)
                    fl.states[(size_t) i].setVolume (muted ? 0 : volumeFor (p));
            }
        }
}

int Engine::allocSid (Part& part, int note, int interval)
{
    auto voicesOf = [&] (int sid) {
        std::vector<Slot*> out;
        for (int v = 0; v < kNumVoices; ++v)
            out.push_back (slotAt[{ sid, v }]);
        return out;
    };
    for (int sid : part.sids)   // this note (and interval) already has a SID -> reuse
        for (auto* s : voicesOf (sid))
            if (s->note == note && s->gated && std::lround (s->offset) == interval)
                return sid;
    int best = -1;
    long long bestOff = 0;
    for (int sid : part.sids)   // free: released longest ago
    {
        auto vs = voicesOf (sid);
        if (std::any_of (vs.begin(), vs.end(), [] (Slot* s) { return s->gated; }))
            continue;
        long long off = 0;
        for (auto* s : vs)
            off = std::max (off, s->offTime);
        if (best < 0 || off < bestOff)
        {
            best = sid;
            bestOff = off;
        }
    }
    if (best >= 0)
        return best;
    long long oldest = std::numeric_limits<long long>::max();   // steal the oldest note's SID
    for (int sid : part.sids)
        for (auto* s : voicesOf (sid))
            if (s->gated && s->onTime < oldest)
            {
                oldest = s->onTime;
                best = sid;
            }
    for (auto* s : voicesOf (best))   // its other voices go quiet: the SID is this note's now
        if (s->gated && s->voice >= fx.unisonVoices)
            releaseVoice (*s);
    return best;
}

std::vector<Slot*> Engine::arpVoices (Part& part)
{
    std::vector<Slot*> out;
    int n = sidPerNote() ? fx.unisonVoices : 1;
    for (int v = 0; v < n && v < (int) part.slots.size(); ++v)
        out.push_back (&part.slots[(size_t) v]);
    return out;
}

void Engine::echoNote (const Part& from, const Slot& slot, int note, std::optional<int> velocity, bool on)
{
    if (! fxActive || fx.echoRepeats == 0 || &from != &parts[0])
        return;
    // one echo per note: not one for each voice of a unison (the repeat has 3 voices in all)
    double offset = slot.offset;
    if (vmode == "unison")
    {
        if (&slot != &parts[0].slots[0])
            return;
        offset = 0.0;
    }
    else if (sidPerNote() && fx.unisonVoices > 1)
    {
        if (slot.voice != 0)
            return;
        offset = (double) std::lround (slot.offset);   // the stack interval, without the spread
    }
    double step = 60.0 / tempo * echoBeats (fx.echoTime), t = now();
    for (int k = 1; k <= fx.echoRepeats; ++k)
    {
        EchoEvent ev { t + k * step, k, note, offset, velocity.value_or (-1), on };
        auto it = std::upper_bound (echoQueue.begin(), echoQueue.end(), ev.at, [] (double at, const EchoEvent& x) { return at < x.at; });
        echoQueue.insert (it, ev);
    }
}

void Engine::echoService (double t)
{
    while (! echoQueue.empty() && echoQueue.front().at <= t)
    {
        auto ev = echoQueue.front();
        echoQueue.erase (echoQueue.begin());
        Part* tap = nullptr;
        for (auto& p : parts)
            if (p.role == Part::Role::echo && p.layer == ev.tap)
                tap = &p;
        if (tap == nullptr)
            continue;
        if (! ev.on)
        {
            for (auto& s : tap->slots)
                if (s.gated && s.note == ev.note && s.offset == ev.offset)
                    releaseVoice (s);
            continue;
        }
        unmute (*tap);
        Slot* slot = nullptr;
        for (auto& s : tap->slots)
            if (s.note == ev.note && s.offset == ev.offset)
                slot = &s;
        if (slot == nullptr)
            for (auto& s : tap->slots)
                if (! s.gated && (slot == nullptr || s.offTime < slot->offTime))
                    slot = &s;
        if (slot == nullptr)
        {
            slot = &tap->slots[0];
            for (auto& s : tap->slots)
                if (s.onTime < slot->onTime)
                    slot = &s;
        }
        slot->offset = ev.offset;
        startVoice (*tap, *slot, ev.note, ev.velocity >= 0 ? std::optional<int> (ev.velocity) : std::nullopt);
    }
}

void Engine::envService (double t)
{
    if (! fxActive)
        return;
    double tau = std::max (0.01, fx.envDecay / 3.0);
    for (auto& part : parts)
        for (int i : part.sids)
        {
            auto& e = env[(size_t) i];
            if (e.start < 0)
                continue;
            double elapsed = t - e.start;
            bool done = elapsed > fx.envDecay * 1.5 || ! fx.filterEnv;
            if (done)
                e.start = -1;   // back at the cutoff
            else
                e.at = std::exp (-elapsed / tau);
            int fc = cutoffFor (part, i);
            if (done || std::abs (fc - e.written) >= 8)
            {
                e.written = fc;
                auto ed = fl.edit();
                fl.states[(size_t) i].setCutoff (fc);
            }
        }
}

// ---------------------------------------------------------------- voice modes / arp

void Engine::setVoiceMode (const std::string& mode)
{
    if (std::find (kVoiceModes.begin(), kVoiceModes.end(), mode) == kVoiceModes.end())
        throw std::invalid_argument ("unknown voice mode '" + mode + "'");
    std::lock_guard g (engineMutex);
    if (mode == vmode)
        return;
    for (auto& part : parts)
    {
        for (auto& s : part.slots)
            if (s.gated)
                releaseVoice (s);
        part.monoStack.clear();
        part.arpNotes.clear();
        part.arpRunning = false;
        part.arpGateOff.reset();
    }
    echoQueue.clear();
    vmode = mode;
    setOffsets();
    {   // into or out of unison: the volume per SID (see volumeFor)
        auto e = fl.edit();
        for (auto& part : parts)
            if (! part.muted)
                for (int i : part.sids)
                    fl.states[(size_t) i].setVolume (volumeFor (part));
    }
    info ("voice mode -> " + mode);
}

std::string Engine::cycleVoiceMode()
{
    std::lock_guard g (engineMutex);
    auto it = std::find (kVoiceModes.begin(), kVoiceModes.end(), vmode);
    auto next = kVoiceModes[(size_t) ((it - kVoiceModes.begin() + 1) % (long) kVoiceModes.size())];
    setVoiceMode (next);
    return next;
}

void Engine::setArp (const std::string& rate, const std::string& pattern, int octaves, double gate, std::optional<double> bpm)
{
    auto rates = arpRateNames();
    if (std::find (rates.begin(), rates.end(), rate) == rates.end())
        throw std::invalid_argument ("unknown arp rate '" + rate + "'");
    if (std::find (kArpPatterns.begin(), kArpPatterns.end(), pattern) == kArpPatterns.end())
        throw std::invalid_argument ("unknown arp pattern '" + pattern + "'");
    std::lock_guard g (engineMutex);
    arpRateName = rate;
    arpPatternName = pattern;
    arpOct = std::clamp (octaves, 1, 3);
    arpGateFrac = std::min (1.0, std::max (0.05, gate));
    if (bpm)
        setBpm (*bpm);
}

void Engine::setBpm (double b)
{
    tempo = std::min (300.0, std::max (20.0, b));
}

void Engine::setOffsets()
{
    for (auto& part : parts)
        for (size_t i = 0; i < part.slots.size(); ++i)
        {
            auto& s = part.slots[i];
            if (vmode == "unison")
            {
                int k = (int) (i + 1) / 2;
                int outer = (int) part.slots.size() / 2;
                double scale = outer > 3 ? 3.0 / outer : 1.0;   // 24 voices would spread 12x the detune
                s.offset = (i % 2 ? k : -k) * cfg.unisonDetune / 100.0 * scale;
            }
            else
                s.offset = 0.0;
        }
}

double Engine::arpStepLen() const
{
    return 60.0 / tempo / arpStepsPerBeat (arpRateName);
}

std::vector<std::pair<int, int>> Engine::arpSequence (const Part& part) const
{
    auto base = part.arpNotes;
    if (arpPatternName != "as played")
        std::sort (base.begin(), base.end());
    std::vector<std::pair<int, int>> seq;
    for (int o = 0; o < arpOct; ++o)
        for (auto& [n, v] : base)
            seq.push_back ({ n + 12 * o, v });
    if (arpPatternName == "down")
        std::reverse (seq.begin(), seq.end());
    else if (arpPatternName == "up-down" && seq.size() >= 3)
        for (size_t i = seq.size() - 2; i >= 1; --i)   // bounce without repeating the ends
            seq.push_back (seq[i]);
    return seq;
}

void Engine::arpStep (Part& part, double t)
{
    auto seq = arpSequence (part);
    if (seq.empty())
        return;
    int n = (int) seq.size();
    if (arpPatternName == "random")
    {
        part.arpRng = (part.arpRng * 1103515245ULL + 12345ULL) & 0x7FFFFFFFULL;
        part.arpIndex = (int) (part.arpRng % (uint64_t) n);
    }
    else
        part.arpIndex = (part.arpIndex + 1) % n;
    auto [note, vel] = seq[(size_t) part.arpIndex];
    auto voices = arpVoices (part);
    for (size_t v = 0; v < voices.size(); ++v)
    {
        voices[v]->offset = spreadOffset ((int) v, (int) voices.size(), fx.unisonSpread);
        startVoice (part, *voices[v], note, vel);
    }
    if (arpGateFrac < 1.0 && ! clockActive (t))
        part.arpGateOff = t + arpStepLen() * arpGateFrac;
    else
        part.arpGateOff.reset();
}

void Engine::arpNoteOn (Part& part, int note, int velocity)
{
    bool found = false;
    for (auto& nv : part.arpNotes)
        if (nv.first == note)
        {
            nv.second = velocity;
            found = true;
            break;
        }
    if (! found)
        part.arpNotes.push_back ({ note, velocity });
    if (! part.arpRunning)   // the first note: play at once
    {
        part.arpRunning = true;
        part.arpIndex = -1;
        part.arpPulse = 0;
        part.arpRng = 1;
        double t = now();
        arpStep (part, t);
        part.arpNext = t + arpStepLen();
    }
}

void Engine::arpNoteOff (Part& part, int note)
{
    part.arpNotes.erase (std::remove_if (part.arpNotes.begin(), part.arpNotes.end(),
                                         [note] (auto& nv) { return nv.first == note; }), part.arpNotes.end());
    if (part.arpNotes.empty() && part.arpRunning)
    {
        part.arpRunning = false;
        part.arpGateOff.reset();
        for (auto* s : arpVoices (part))
            if (s->gated)
                releaseVoice (*s);
    }
}

void Engine::arpService (double t)
{
    bool clocked = clockActive (t);
    for (auto& part : parts)
    {
        if (! part.arpRunning)
            continue;
        if (! clocked)
        {
            double step = arpStepLen();
            if (t - part.arpNext > 1.0)   // stalled (e.g. the computer slept): no burst
                part.arpNext = t;
            while (t >= part.arpNext)
            {
                double at = part.arpNext;
                if (part.arpGateOff && *part.arpGateOff <= at)
                {
                    for (auto* s : arpVoices (part))
                        if (s->gated)
                            releaseVoice (*s);
                    part.arpGateOff.reset();
                }
                arpStep (part, at);
                part.arpNext = at + step;
            }
        }
        if (part.arpGateOff && t >= *part.arpGateOff)
        {
            for (auto* s : arpVoices (part))
                if (s->gated)
                    releaseVoice (*s);
            part.arpGateOff.reset();
        }
    }
}

void Engine::clockPulse()
{
    double t = now();
    clockSeenAt = t;
    if (vmode != "arp")
        return;
    int pps = 24 / arpStepsPerBeat (arpRateName);
    int gatePulses = std::max (1, (int) pyRound (pps * arpGateFrac));
    for (auto& part : parts)
    {
        if (! part.arpRunning)
            continue;
        part.arpNext = t + arpStepLen();   // time-based stepping waits while clocked
        part.arpPulse += 1;
        if (arpGateFrac < 1.0 && part.arpPulse == gatePulses)
            for (auto* s : arpVoices (part))
                if (s->gated)
                    releaseVoice (*s);
        if (part.arpPulse >= pps)
        {
            part.arpPulse = 0;
            arpStep (part, t);
        }
    }
}

void Engine::clockStart()
{
    for (auto& part : parts)
    {
        part.arpPulse = 0;
        part.arpIndex = -1;
    }
}

std::vector<Slot*> Engine::monoVoices (Part& part)
{
    std::vector<Slot*> out;
    if (vmode == "unison")
        for (auto& s : part.slots)
            out.push_back (&s);
    else
        out.push_back (&part.slots[0]);
    return out;
}

Slot& Engine::allocStack (Part& part, int note, int interval)
{
    for (auto& s : part.slots)   // this note's voice for this interval -> reuse
        if (s.note == note && s.offset == (double) interval)
            return s;
    Slot* best = nullptr;
    for (auto& s : part.slots)
        if (! s.gated && (best == nullptr || s.offTime < best->offTime))
            best = &s;
    if (best)
        return *best;
    best = &part.slots[0];
    for (auto& s : part.slots)
        if (s.onTime < best->onTime)
            best = &s;
    return *best;
}

// ---------------------------------------------------------------- velocity

void Engine::setVelocityFields (const std::string& mode, double amount)
{
    if (mode != "off" && mode != "sustain" && mode != "volume")
        throw std::invalid_argument ("velocity must be off, sustain or volume, not '" + mode + "'");
    velMode = mode;
    velAmount = std::min (1.0, std::max (0.0, amount));
}

void Engine::setVelocity (const std::string& mode, double amount)
{
    std::lock_guard g (engineMutex);
    setVelocityFields (mode, amount);
    auto e = fl.edit();
    for (auto& part : parts)
    {
        part.vel = 1.0;
        for (auto& s : part.slots)
            s.vel = 1.0;
        for (int i : part.sids)
        {
            auto& st = fl.states[(size_t) i];
            for (int v = 0; v < kNumVoices; ++v)
                st.setAdsr (v, {}, {}, sustainFor (part, i, v));
            if (! part.muted)
                st.setVolume (volumeFor (part));
        }
    }
}

int Engine::sustainFor (const Part& part, int sidIndex, int voice) const
{
    if (velMode != "sustain")
        return part.patch.sustain;
    auto it = slotAt.find ({ sidIndex, voice });
    return (int) pyRound (part.patch.sustain * (it != slotAt.end() ? it->second->vel : 1.0));
}

int Engine::releaseFor (const Part& part, int sidIndex, int voice) const
{
    auto it = slotAt.find ({ sidIndex, voice });
    if (cfg.parkRelease && it != slotAt.end() && it->second->parked)
        return 0;
    return part.patch.release;
}

int Engine::volumeFor (const Part& part) const
{
    // Unison over more than 2 SIDs: every voice plays the note, starting in phase, so the SIDs add
    // up; at full volume 8 or 10 of them clip the C64U's mix (peak ~1.5 where 2 SIDs give 0.4).
    // Each SID is turned down to keep about the peak of 2 (8 SIDs: 15 -> 5, 10: 15 -> 4).
    double level = part.level;
    if (vmode == "unison" && part.sids.size() > 2)
        level *= kUnisonSids / (double) part.sids.size();
    // the unison effect: n voices per note on its SID start in phase, so a note peaks n times as
    // high and a chord of them clipped the mix (Organ, 5 notes x 3 voices: full scale at 1/sqrt n).
    // Each voice plays at 1/n, so a note peaks like one voice and a chord like the same chord
    // without unison (3 voices: 15 -> 5, 2: 15 -> 8)
    if (part.role == Part::Role::layer && sidPerNote() && fx.unisonVoices > 1)
        level *= 1.0 / (double) fx.unisonVoices;
    int vol = level >= 1.0 ? part.patch.volume : (int) pyRound (part.patch.volume * std::max (0.0, level));
    if (velMode != "volume")
        return vol;
    return std::min (vol, std::max (kVelocityMinVolume, (int) pyRound (vol * part.vel)));
}

void Engine::initChip()
{
    std::lock_guard g (engineMutex);
    {
        auto e = fl.edit();
        for (auto& st : fl.states)
        {
            st.regs.fill (0);
            st.markAllDirty();
        }
    }
    for (auto& part : parts)
        applyPatch (part, PatchUpdate::full (part.patch), true);
}

void Engine::applyPatch (Part& part, const PatchUpdate& u, bool force)
{
    std::lock_guard g (engineMutex);
    auto& p = part.patch;
    if (u.name) p.name = *u.name;
    if (u.waveform) p.waveform = *u.waveform;
    if (u.pulseWidth) p.pulseWidth = *u.pulseWidth;
    if (u.attack) p.attack = *u.attack;
    if (u.decay) p.decay = *u.decay;
    if (u.sustain) p.sustain = *u.sustain;
    if (u.release) p.release = *u.release;
    if (u.filterMode) p.filterMode = *u.filterMode;
    if (u.filterVoices) p.filterVoices = *u.filterVoices;
    if (u.cutoff) p.cutoff = *u.cutoff;
    if (u.resonance) p.resonance = *u.resonance;
    if (u.volume) p.volume = *u.volume;
    if (u.volume)
        part.muted = false;
    part.norm.fill (std::nullopt);   // encoders resume from the new values

    auto e = fl.edit();
    for (int i : part.sids)
    {
        auto& st = fl.states[(size_t) i];
        for (int v = 0; v < kNumVoices; ++v)
        {
            if (force || u.waveform)
                st.setWaveform (v, waveformBits (p.waveform).value_or (PULSE));
            if (force || u.pulseWidth)
                st.setPulseWidth (v, p.pulseWidth);
            if (force || u.hasAdsr())
                st.setAdsr (v, p.attack, p.decay, sustainFor (part, i, v), releaseFor (part, i, v));
            if (force || u.filterVoices || u.filterMode)
                // routing a voice into the filter with no mode selected silences it
                st.setFilterRoute (v, p.filterVoices && p.filterMode != "off");
        }
        if (force || u.filterMode)
            st.setFilterMode (filterModeBits (p.filterMode).value_or (0));
        if (force || u.cutoff)
            st.setCutoff (cutoffFor (part, i));
        if (force || u.resonance)
            st.setResonance (p.resonance);
        if (force || u.volume)
            st.setVolume (part.muted ? 0 : volumeFor (part));
    }
    if (fxActive && &part == &parts[0])
        syncFollowers();
    if (onPatch)
        for (int i : part.sids)
            onPatch (i, p);
}

const Preset* Engine::selectPreset (Part& part, int index)
{
    if (presetList.empty())
        return nullptr;
    int n = (int) presetList.size();
    int i = ((index % n) + n) % n;
    const auto& pr = presetList[(size_t) i];
    applyPatch (part, pr);
    part.presetIndex = i;
    info ("part " + std::to_string (part.index + 1) + ": preset '" + pr.name.value_or ("") + "'");
    return &pr;
}

const Preset* Engine::selectPreset (Part& part, const std::string& name)
{
    auto lower = [] (std::string s) {
        std::transform (s.begin(), s.end(), s.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
        return s;
    };
    for (size_t i = 0; i < presetList.size(); ++i)
        if (lower (presetList[i].name.value_or ("")) == lower (name))
        {
            applyPatch (part, presetList[i]);
            part.presetIndex = (int) i;
            return &presetList[i];
        }
    throw std::out_of_range ("no preset named '" + name + "'");
}

Part* Engine::partFor (int channel)
{
    for (auto& p : parts)
        if (p.channel == 0 || channel == p.channel - 1)
            return &p;
    return nullptr;
}

std::vector<Part*> Engine::knobParts()
{
    std::vector<Part*> out;
    for (int i : knobPartIdx)
        out.push_back (&parts[(size_t) i]);
    return out;
}

std::vector<const Control*> Engine::match (Port port, Control::Kind kind, int channel0, int number) const
{
    std::vector<const Control*> out;
    for (auto& c : cfg.profile.controls)
        if (c.matches (port, kind, channel0, number))
            out.push_back (&c);
    return out;
}

void Engine::handle (const MidiEvent& e, Port port)
{
    std::lock_guard g (engineMutex);
    using T = MidiEvent::Type;
    using K = Control::Kind;
    if (e.type == T::Clock)
    {
        clockPulse();
        return;
    }
    if (e.type == T::Start)
    {
        clockStart();
        return;
    }
    if (e.type == T::NoteOn || e.type == T::NoteOff)
    {
        auto hits = match (port, K::Note, e.channel, e.data1);
        if (! hits.empty())   // a pad / button: never plays the SID
        {
            if (e.type == T::NoteOn && e.data2 > 0)
                for (auto* c : hits)
                    action (c->action);
            return;
        }
        auto& ign = cfg.profile.ignoreChannels;
        if (port != Port::Notes || std::find (ign.begin(), ign.end(), e.channel + 1) != ign.end())
            return;
    }
    else if (port != Port::Notes)   // knobs / faders / buttons
    {
        if (e.type == T::ControlChange)
        {
            auto targets = knobParts();
            for (auto* c : match (port, K::CC, e.channel, e.data1))
                applyControl (*c, e.data2, targets);
        }
        else if (e.type == T::PitchBend)
        {
            for (auto* c : match (port, K::PitchBend, e.channel))
                if (auto p = paramFromName (c->param))
                    for (auto* part : knobParts())
                        setParam (*part, *p, (e.data1 + 8192) / 16383.0);
        }
        return;
    }
    std::vector<Part*> layers;   // one part, or every layer (effects): all on the channel
    for (auto& p : parts)
        if (p.role == Part::Role::layer && (p.channel == 0 || e.channel == p.channel - 1))
        {
            layers.push_back (&p);
            if (! fxActive)
                break;
        }
    if (layers.empty())
        return;
    if (e.type == T::ProgramChange)   // the sound of layer 1 (the others have their own, or follow it)
    {
        programChange (e.data1, *layers[0]);
        return;
    }
    for (auto* part : layers)
        switch (e.type)
        {
            case T::NoteOn:
                if (e.data2 > 0) noteOn (e.data1, e.data2, *part);
                else             noteOff (e.data1, *part);
                break;
            case T::NoteOff:       noteOff (e.data1, *part); break;
            case T::ControlChange: controlChange (e.data1, e.data2, *part, e.channel); break;
            case T::PitchBend:
            {
                auto hits = match (Port::Notes, K::PitchBend, e.channel);
                if (hits.empty())
                    pitchBend (e.data1, *part);
                for (auto* c : hits)
                    if (auto p = paramFromName (c->param))
                        setParam (*part, *p, (e.data1 + 8192) / 16383.0);
                break;
            }
            case T::ProgramChange: case T::Clock: case T::Start: break;   // handled above
        }
}

void Engine::applyControl (const Control& c, int value, const std::vector<Part*>& targets)
{
    if (! c.param.empty())
    {
        auto p = paramFromName (c.param);
        if (! p)
            return;
        for (auto* part : targets)
        {
            if (c.mode == "absolute")
                setParam (*part, *p, value / 127.0);
            else
                nudgeParam (*part, *p, c.decodeRelative (value) / c.steps);
        }
    }
    else if (c.action == "sustain_pedal")
    {
        for (auto* part : targets)
            setPedal (*part, value >= 64);
    }
    else if (value >= 64)   // actions act on the knob target parts
    {
        action (c.action);
    }
}

void Engine::action (const std::string& name)
{
    auto targets = knobParts();
    if (name == "filter_mode_next")
    {
        cycleFilterMode();
    }
    else if ((name == "preset_next" || name == "preset_prev") && ! presetList.empty())
    {
        int n = (int) presetList.size();
        int cur = targets[0]->presetIndex;
        int next = name == "preset_next" ? (cur + 1) % n : (cur >= 0 ? ((cur - 1) % n + n) % n : n - 1);
        for (auto* part : targets)
            selectPreset (*part, next);
    }
    else if (name == "waveform_next")
    {
        const auto& names = waveformNames();
        auto it = std::find (names.begin(), names.end(), targets[0]->patch.waveform);
        auto next = it == names.end() ? names[0] : names[(size_t) ((it - names.begin() + 1) % (long) names.size())];
        PatchUpdate u;
        u.waveform = next;
        for (auto* part : targets)
            applyPatch (*part, u);
    }
    else if (name == "panic")
    {
        panic();
    }
    else if (name == "voice_mode_next")
    {
        cycleVoiceMode();
    }
}

// ---------------------------------------------------------------- notes

void Engine::unmute (Part& part)
{
    if (part.muted)
    {
        part.muted = false;
        auto e = fl.edit();
        for (int i : part.sids)
            fl.states[(size_t) i].setVolume (volumeFor (part));
    }
}

Slot& Engine::alloc (Part& part, int note)
{
    for (auto& s : part.slots)   // same note already assigned -> reuse
        if (s.note == note)
            return s;
    Slot* best = nullptr;
    for (auto& s : part.slots)   // free: released longest ago first
        if (! s.gated && (best == nullptr || s.offTime < best->offTime))
            best = &s;
    if (best)
        return *best;
    best = &part.slots[0];       // steal oldest
    for (auto& s : part.slots)
        if (s.onTime < best->onTime)
            best = &s;
    return *best;
}

void Engine::startVoice (Part& part, Slot& slot, int note, std::optional<int> velocity)
{
    auto& st = fl.states[(size_t) slot.sid];
    int v = slot.voice;
    auto& p = part.patch;
    if (velocity && velMode == "sustain")
        slot.vel = velScale (*velocity);
    if (onNote && slot.gated && slot.note)   // steal / retrigger: report the old note off
        onNote (slot.sid, v, *slot.note, 0, false);
    if (cfg.hardRestart)
    {
        {
            auto e = fl.edit();
            st.setGate (v, false);
            st.setAdsr (v, 0, 0, 0, 0);
        }
        fl.barrier();
        auto e = fl.edit();
        st.setAdsr (v, p.attack, p.decay, sustainFor (part, slot.sid, v), p.release);
    }
    else if (slot.gated)   // steal / retrigger: gate-off goes out first
    {
        if (slot.note)
            echoNote (part, slot, *slot.note, {}, false);
        fl.gate (slot.sid, v, false);
        fl.barrier();
    }
    slot.parked = false;
    {
        auto e = fl.edit();
        st.setNote (v, note, part.bend + pitchOffset (part, slot));
        // the sustain level rides with the gate; a parked release comes back after it (flush order)
        st.setAdsr (v, {}, {}, sustainFor (part, slot.sid, v), p.release);
        if (fxActive && fx.filterEnv)   // the filter sweep starts with the note
        {
            auto& en = env[(size_t) slot.sid];
            double amount = fx.envAmount * (velocity && velMode != "off" ? velScale (*velocity) : 1.0);
            if (en.start < 0 || now() - en.start > 0.005)   // the other voices of a unison note don't restart it
                en = { now(), amount, -1, 1.0 };
            en.written = cutoffFor (part, slot.sid);
            st.setCutoff (en.written);
        }
    }
    fl.gate (slot.sid, v, true);
    slot.note = note;
    slot.gated = true;
    slot.onTime = tick();
    if (onNote)
        onNote (slot.sid, slot.voice, note, velocity.value_or (100), true);
    echoNote (part, slot, note, velocity, true);
}

void Engine::releaseVoice (Slot& slot)
{
    if (fxActive && fx.echoRepeats > 0 && slot.note && slot.gated
        && std::find (parts[0].sids.begin(), parts[0].sids.end(), slot.sid) != parts[0].sids.end())
        echoNote (parts[0], slot, *slot.note, {}, false);
    fl.gate (slot.sid, slot.voice, false);
    if (onNote && slot.gated && slot.note)
        onNote (slot.sid, slot.voice, *slot.note, 0, false);
    slot.gated = false;
    slot.offTime = tick();
    slot.offAt = now();
}

void Engine::service()
{
    std::lock_guard g (engineMutex);
    double t = now();
    if (vmode == "arp")
        arpService (t);
    echoService (t);
    envService (t);
    if (! cfg.muteAfterRelease && ! cfg.parkRelease)
        return;
    for (auto& part : parts)
    {
        double doneAfter = kReleaseS[std::clamp (part.patch.release, 0, 15)] * 1.2 + 0.05;
        for (auto& s : part.slots)
        {
            if (s.gated || t - s.offAt < doneAfter)
                continue;
            if (cfg.muteAfterRelease && s.note)
            {
                {
                    auto e = fl.edit();
                    fl.states[(size_t) s.sid].setFreq (s.voice, 0);
                }
                s.note.reset();
            }
            if (cfg.parkRelease && ! s.parked)   // silent: release 0 until the next gate-on
            {
                s.parked = true;
                auto e = fl.edit();
                fl.states[(size_t) s.sid].setAdsr (s.voice, {}, {}, {}, 0);
            }
        }
    }
}

void Engine::noteOn (int note, int velocity, Part& part)
{
    std::lock_guard g (engineMutex);
    if (onRawNote)
        onRawNote (std::max (part.channel - 1, 0), note, velocity, true);
    // volume: only a note that starts from silence sets it, or a louder note of the same chord
    // (within kVelocityChordS): one volume per SID, so changing it under held notes jumps
    // their level, and each change thumps on a 6581
    if (velMode == "volume")
    {
        double scale = velScale (velocity), t = now();
        bool set = true;
        if (! part.arpRunning && std::none_of (part.slots.begin(), part.slots.end(), [] (const Slot& s) { return s.gated; }))
        {
            part.vel = scale;
            part.velAt = t;
        }
        else if (t - part.velAt <= kVelocityChordS && scale > part.vel)
            part.vel = scale;
        else
            set = false;
        if (set && ! part.muted)
        {
            auto e = fl.edit();
            for (int i : part.sids)
                fl.states[(size_t) i].setVolume (volumeFor (part));
        }
    }
    unmute (part);
    part.heldByPedal.erase (note);
    if (vmode == "arp")
    {
        arpNoteOn (part, note, velocity);
        return;
    }
    if (vmode == "mono" || vmode == "unison")
    {
        auto voices = monoVoices (part);
        auto& stack = part.monoStack;
        stack.erase (std::remove (stack.begin(), stack.end(), note), stack.end());
        stack.push_back (note);
        if (voices[0]->gated && cfg.legato)
        {
            auto e = fl.edit();
            for (auto* slot : voices)
            {
                fl.states[(size_t) slot->sid].setNote (slot->voice, note, part.bend + pitchOffset (part, *slot));
                slot->note = note;
            }
        }
        else
            for (auto* slot : voices)
                startVoice (part, *slot, note, velocity);
        return;
    }
    auto intervals = stackFor (vmode);
    if (sidPerNote())   // effects: a SID of its own for each note (and stack interval)
    {
        if (intervals.empty())
            intervals = { 0 };
        for (int interval : intervals)
        {
            int sid = allocSid (part, note, interval);
            for (int v = 0; v < fx.unisonVoices; ++v)
            {
                auto& slot = *slotAt[{ sid, v }];
                slot.offset = interval + spreadOffset (v, fx.unisonVoices, fx.unisonSpread);
                startVoice (part, slot, note, velocity);
            }
        }
        return;
    }
    if (! intervals.empty())
    {
        for (int interval : intervals)
        {
            auto& slot = allocStack (part, note, interval);
            slot.offset = (double) interval;
            startVoice (part, slot, note, velocity);
        }
        return;
    }
    startVoice (part, alloc (part, note), note, velocity);
}

void Engine::noteOff (int note, Part& part)
{
    std::lock_guard g (engineMutex);
    if (onRawNote)
        onRawNote (std::max (part.channel - 1, 0), note, 0, false);
    if (part.pedal)
    {
        part.heldByPedal.insert (note);
        return;
    }
    if (vmode == "arp")
    {
        arpNoteOff (part, note);
        return;
    }
    if (vmode == "mono" || vmode == "unison")
    {
        auto voices = monoVoices (part);
        auto& stack = part.monoStack;
        stack.erase (std::remove (stack.begin(), stack.end(), note), stack.end());
        if (voices[0]->note != note)
            return;
        if (! stack.empty() && cfg.legato)
        {
            int prev = stack.back();
            auto e = fl.edit();
            for (auto* slot : voices)
            {
                fl.states[(size_t) slot->sid].setNote (slot->voice, prev, part.bend + pitchOffset (part, *slot));
                slot->note = prev;
            }
        }
        else if (! stack.empty())
        {
            int prev = stack.back();
            for (auto* slot : voices)
                startVoice (part, *slot, prev);
        }
        else
            for (auto* slot : voices)
                releaseVoice (*slot);
        return;
    }
    for (auto& s : part.slots)
        if (s.note == note && s.gated)
            releaseVoice (s);
}

// ---------------------------------------------------------------- controllers

void Engine::pitchBend (int pitch, Part& part)
{
    std::lock_guard g (engineMutex);
    if (onRawBend)
        onRawBend (std::max (part.channel - 1, 0), pitch);
    part.bend = bendToSemitones (pitch, cfg.profile.bendRange);
    auto e = fl.edit();
    for (auto& s : part.slots)
        if (s.note)
            fl.states[(size_t) s.sid].setNote (s.voice, *s.note, part.bend + pitchOffset (part, s));
    if (onBend)
        for (int i : part.sids)
            onBend (i, part.bend);
}

void Engine::controlChange (int cc, int value, Part& part, int channel0)
{
    std::lock_guard g (engineMutex);
    if (cc == 120 || cc == 123)
    {
        panic();
        return;
    }
    for (auto* c : match (Port::Notes, Control::Kind::CC, channel0, cc))
        applyControl (*c, value, { &part });
}

void Engine::setPedal (Part& part, bool down)
{
    std::lock_guard g (engineMutex);
    part.pedal = down;
    if (! down)
    {
        auto held = part.heldByPedal;   // sorted
        for (int n : held)
            noteOff (n, part);
        part.heldByPedal.clear();
    }
}

double Engine::getParam (const Part& part, Param p) const
{
    return part.patch.get (p) / (double) paramMax (p);
}

void Engine::setParam (Part& part, Param p, double norm)
{
    std::lock_guard g (engineMutex);
    norm = std::min (1.0, std::max (0.0, norm));
    part.norm[(size_t) p] = norm;
    int value = (int) pyRound (norm * paramMax (p));
    if (value == part.patch.get (p) && ! (p == Param::Volume && part.muted))
        return;
    part.patch.get (p) = value;
    {
        auto e = fl.edit();
        for (int i : part.sids)
        {
            auto& st = fl.states[(size_t) i];
            switch (p)
            {
                case Param::PulseWidth:
                    for (int v = 0; v < kNumVoices; ++v) st.setPulseWidth (v, value);
                    break;
                case Param::Cutoff:    st.setCutoff (cutoffFor (part, i)); break;
                case Param::Resonance: st.setResonance (value); break;
                case Param::Attack:  for (int v = 0; v < kNumVoices; ++v) st.setAdsr (v, value); break;
                case Param::Decay:   for (int v = 0; v < kNumVoices; ++v) st.setAdsr (v, {}, value); break;
                case Param::Sustain: for (int v = 0; v < kNumVoices; ++v) st.setAdsr (v, {}, {}, sustainFor (part, i, v)); break;
                case Param::Release: for (int v = 0; v < kNumVoices; ++v) st.setAdsr (v, {}, {}, {}, releaseFor (part, i, v)); break;
                case Param::Volume:  st.setVolume (volumeFor (part)); break;
            }
        }
    }
    if (p == Param::Volume)
        part.muted = false;
    if (fxActive && &part == &parts[0])
        syncFollowers();
}

void Engine::nudgeParam (Part& part, Param p, double delta)
{
    std::lock_guard g (engineMutex);
    auto cur = part.norm[(size_t) p].value_or (getParam (part, p));
    setParam (part, p, cur + delta);
}

void Engine::programChange (int program, Part& part)
{
    std::lock_guard g (engineMutex);
    if (! presetList.empty())
    {
        selectPreset (part, program);
        return;
    }
    auto& progs = cfg.waveformPrograms;
    const auto& name = progs[(size_t) (program % (int) progs.size())];
    PatchUpdate u;
    u.waveform = name;
    applyPatch (part, u);
    info ("part " + std::to_string (part.index + 1) + ": program " + std::to_string (program) + " -> " + name);
}

void Engine::setProfile (const Profile& p)
{
    std::lock_guard g (engineMutex);
    cfg.profile = p;
    if (layout == "poly")
        for (auto& part : parts)
            if (part.role == Part::Role::layer)
                part.channel = p.channel;
}

std::string Engine::cycleFilterMode()
{
    std::lock_guard g (engineMutex);
    auto targets = knobParts();
    const auto& modes = cfg.filterCycle;
    const auto& cur = targets[0]->patch.filterMode;
    auto it = std::find (modes.begin(), modes.end(), cur);
    std::string next = it == modes.end() ? modes[0] : modes[(size_t) ((it - modes.begin() + 1) % (long) modes.size())];
    PatchUpdate u;
    u.filterMode = next;
    for (auto* part : targets)
        applyPatch (*part, u);
    info ("filter mode -> " + next);
    return next;
}

void Engine::panic()
{
    std::lock_guard g (engineMutex);
    {
        auto e = fl.edit();
        for (auto& st : fl.states)
        {
            for (int v = 0; v < kNumVoices; ++v)
                st.setGate (v, false);
            st.setVolume (0);
        }
    }
    for (auto& part : parts)
    {
        for (auto& s : part.slots)
        {
            s.gated = false;
            s.offTime = tick();
            s.offAt = now();
        }
        part.monoStack.clear();
        part.arpNotes.clear();
        part.arpRunning = false;
        part.arpGateOff.reset();
        part.heldByPedal.clear();
        part.pedal = false;
        part.muted = true;
    }
    echoQueue.clear();
    for (auto& en : env)
        en.start = -1;
    if (onPanic)
        onPanic();
    info ("panic");
}

} // namespace msid
