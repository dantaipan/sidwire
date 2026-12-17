#include "msid/MidiOut.h"

#include <algorithm>
#include <cmath>

namespace msid {

CcMap CcMap::defaults()
{
    CcMap m;
    m.cc.fill (kCcUnassigned);
    const std::pair<int, int> d[] = {
        { ccfn::NOTE, 28 }, { ccfn::PWM, 1 }, { ccfn::NOIS, 20 }, { ccfn::PULS, 21 }, { ccfn::SAWT, 22 }, { ccfn::TRIA, 23 }, { ccfn::TEST, 24 },
        { ccfn::RMOD, 25 }, { ccfn::SYNC, 26 }, { ccfn::GATE, 27 }, { ccfn::ATT, 73 }, { ccfn::DEC, 75 }, { ccfn::SUS, 70 }, { ccfn::REL, 72 },
        { ccfn::FFC, 74 }, { ccfn::RES, 71 }, { ccfn::FLT1, 16 }, { ccfn::FLT2, 17 }, { ccfn::FLT3, 18 }, { ccfn::FLTE, 19 }, { ccfn::OFF3, 83 },
        { ccfn::HPF, 82 }, { ccfn::BPF, 81 }, { ccfn::LPF, 80 }, { ccfn::VOL, 7 }, { ccfn::SID1, 104 }, { ccfn::SID2, 105 }, { ccfn::SID3, 106 },
        { ccfn::SID4, 107 }, { ccfn::VCE1, 108 }, { ccfn::VCE2, 109 }, { ccfn::VCE3, 110 }, { ccfn::GTEN, 29 }, { ccfn::SPLY, 111 },
        { ccfn::VELM, 30 }, { ccfn::LFOW, 102 }, { ccfn::LFOR, 76 }, { ccfn::LFOD, 77 }, { ccfn::LFOT, 103 }, { ccfn::PORT, 5 },
        { ccfn::ARPM, 113 }, { ccfn::ARPR, 114 }, { ccfn::ARPO, 115 }, { ccfn::ARPE, 112 }, { ccfn::ARPT, 116 }, { ccfn::LFO2W, 89 },
        { ccfn::LFO2R, 14 }, { ccfn::LFO2D, 15 }, { ccfn::LFO2T, 90 }, { ccfn::UNIS, 93 }, { ccfn::UDET, 94 }, { ccfn::FMEN, 31 },
        { ccfn::CEN, 117 }, { ccfn::CDI, 118 }, { ccfn::CRE, 119 }, { ccfn::ASOF, 120 }, { ccfn::RACT, 121 }, { ccfn::ANOF, 123 },
        { ccfn::MONO, 126 }, { ccfn::POLY, 127 } };
    for (auto [fn, n] : d)
        m.cc[(size_t) fn] = (uint8_t) n;
    return m;   // BMSB, BLSB, MOD, MODL stay unassigned
}

std::vector<uint8_t> buildCcMapDumpRequest (int page)
{
    return { 0xF0, 0x50, 0x2D, (uint8_t) std::clamp (page, 0, 127), 0xF7 };
}

std::optional<CcMap> parseCcMapDump (const std::vector<std::vector<uint8_t>>& pages)
{
    constexpr size_t kIdsPerPage = 24, kSize = 5 + 2 * kIdsPerPage;
    CcMap m;
    m.cc.fill (kCcUnassigned);
    std::array<bool, kCcMapPages> seen {};
    for (auto& f : pages)
    {
        if (f.size() != kSize || f[0] != 0xF0 || f[1] != 0x50 || f[2] != 0x2E || f[kSize - 1] != 0xF7)
            return std::nullopt;
        int page = f[3];
        if (page >= kCcMapPages || seen[(size_t) page])
            return std::nullopt;
        seen[(size_t) page] = true;
        for (size_t i = 0; i < kIdsPerPage; ++i)
        {
            uint8_t hi = f[4 + 2 * i], lo = f[5 + 2 * i];
            if (hi > 0x0F || lo > 0x0F)
                return std::nullopt;
            size_t id = (size_t) page * kIdsPerPage + i;
            if (id < (size_t) kCcFnCount)
                m.cc[id] = (uint8_t) ((hi << 4) | lo);
        }
    }
    if (std::find (seen.begin(), seen.end(), false) != seen.end())
        return std::nullopt;
    return m;
}

int ccFromRange (int x, int outMax)
{
    x = std::clamp (x, 0, outMax);
    return std::min (127, (x * 127 + outMax - 1) / outMax);
}

namespace {
// Nearest CC value for a wide range (PWM 12 bit, cutoff 11 bit); 128 steps cannot hit every value.
int ccNearest (int x, int outMax)
{
    x = std::clamp (x, 0, outMax);
    return std::clamp ((int) std::lround ((double) x * 127.0 / outMax), 0, 127);
}
}

MidiOutEncoder::MidiOutEncoder (Sink s, CcMap m) : sink (std::move (s)), map (m)
{
    resetCache();
}

void MidiOutEncoder::resetCache()
{
    for (auto& ch : last)
        ch.fill (-1);
    lastBend.fill (-1);
}

void MidiOutEncoder::cc (int channel, int fn, int value)
{
    if (! map.assigned (fn))
        return;
    int n = map[fn] & 0x7F;
    auto& slot = last[(size_t) (channel - 1)][(size_t) n];
    if (slot == value)
        return;
    slot = (int16_t) value;
    send ({ (uint8_t) (0xB0 | (channel - 1)), (uint8_t) n, (uint8_t) value });
}

void MidiOutEncoder::noteOn (int sid, int note, int velocity)
{
    int ch = channelFor (sid);
    send ({ (uint8_t) (0x90 | (ch - 1)), (uint8_t) std::clamp (note, 0, 127), (uint8_t) std::clamp (velocity, 1, 127) });
}

void MidiOutEncoder::noteOff (int sid, int note)
{
    int ch = channelFor (sid);
    send ({ (uint8_t) (0x80 | (ch - 1)), (uint8_t) std::clamp (note, 0, 127), 0 });
}

void MidiOutEncoder::pitchBend (int sid, double semitones)
{
    int ch = channelFor (sid);
    int raw = 0x2000 + (int) std::lround (semitones / bendRange * 0x2000);
    raw = std::clamp (raw, 0, 0x3FFF);
    if (lastBend[(size_t) (ch - 1)] == raw)
        return;
    lastBend[(size_t) (ch - 1)] = raw;
    send ({ (uint8_t) (0xE0 | (ch - 1)), (uint8_t) (raw & 0x7F), (uint8_t) (raw >> 7) });
}

void MidiOutEncoder::patch (int sid, const Patch& p)
{
    patch (sid, PatchUpdate::full (p));
}

void MidiOutEncoder::patch (int sid, const PatchUpdate& u)
{
    using namespace ccfn;
    int ch = channelFor (sid);
    auto bit = [&] (int fn, bool on) { cc (ch, fn, on ? 127 : 0); };
    if (u.waveform)
    {
        int w = waveformBits (*u.waveform).value_or (0x40);
        bit (TRIA, w & 0x10);
        bit (SAWT, w & 0x20);
        bit (PULS, w & 0x40);
        bit (NOIS, w & 0x80);
    }
    if (u.pulseWidth)
        cc (ch, PWM, ccNearest (*u.pulseWidth, 4095));
    if (u.attack)
        cc (ch, ATT, ccFromRange (*u.attack, 15));
    if (u.decay)
        cc (ch, DEC, ccFromRange (*u.decay, 15));
    if (u.sustain)
        cc (ch, SUS, ccFromRange (*u.sustain, 15));
    if (u.release)
        cc (ch, REL, ccFromRange (*u.release, 15));
    if (u.cutoff)
        cc (ch, FFC, ccNearest (*u.cutoff, 2047));
    if (u.resonance)
        cc (ch, RES, ccFromRange (*u.resonance, 15));
    if (u.volume)
        cc (ch, VOL, ccFromRange (*u.volume, 15));
    if (u.filterMode)
    {
        int m = filterModeBits (*u.filterMode).value_or (0);
        bit (LPF, m & 0x10);
        bit (BPF, m & 0x20);
        bit (HPF, m & 0x40);
    }
    if (u.filterVoices || u.filterMode)
    {
        // Routing a voice into the filter with no mode selected silences it (as applyPatch does).
        // Needs both fields: an update with only one of them cannot know the other.
        if (u.filterVoices && u.filterMode)
        {
            bool route = *u.filterVoices && *u.filterMode != "off";
            bit (FLT1, route);
            bit (FLT2, route);
            bit (FLT3, route);
        }
        else if (u.filterVoices && ! *u.filterVoices)
        {
            bit (FLT1, false);
            bit (FLT2, false);
            bit (FLT3, false);
        }
    }
}

void MidiOutEncoder::allNotesOff()
{
    // ANOF is device wide; fall back to the standard CC 123.
    int n = map.assigned (ccfn::ANOF) ? map[ccfn::ANOF] & 0x7F : 123;
    send ({ 0xB0, (uint8_t) n, 0 });
    lastBend.fill (-1);
}

void MidiOutEncoder::setBendByBoard (bool on)
{
    if (on == bendBoard)
        return;
    bendBoard = on;
    lastBend.fill (-1);
}

void MidiOutEncoder::setArpByBoard (bool on)
{
    if (on == arpBoard)
        return;
    allNotesOff();   // nothing may hang across the switch
    arpBoard = on;
}

void MidiOutEncoder::rawNote (int channel0, int note, int velocity, bool on)
{
    if (! arpBoard)
        return;
    int ch = std::clamp (channel0, 0, 15);
    if (on)
        send ({ (uint8_t) (0x90 | ch), (uint8_t) std::clamp (note, 0, 127), (uint8_t) std::clamp (velocity, 1, 127) });
    else
        send ({ (uint8_t) (0x80 | ch), (uint8_t) std::clamp (note, 0, 127), 0 });
}

void MidiOutEncoder::rawBend (int channel0, int value)
{
    if (! bendBoard)
        return;
    int raw = std::clamp (value, -8192, 8191) + 0x2000;
    auto emit = [&] (int ch) {
        if (lastBend[(size_t) ch] == raw)
            return;
        lastBend[(size_t) ch] = raw;
        send ({ (uint8_t) (0xE0 | ch), (uint8_t) (raw & 0x7F), (uint8_t) (raw >> 7) });
    };
    if (arpBoard)
        emit (std::clamp (channel0, 0, 15));
    else
        for (int i = 0; i < sidCount; ++i)
            emit (channelFor (i) - 1);
}

void MidiOutEncoder::setArp (bool enabled, const std::string& rate, const std::string& pattern, int octaves)
{
    using namespace ccfn;
    if (! enabled)
    {
        cc (arpChannel, ARPE, 0);
        int n = map.assigned (ANOF) ? map[ANOF] & 0x7F : 123;
        send ({ (uint8_t) (0xB0 | (arpChannel - 1)), (uint8_t) n, 0 });
        return;
    }
    static const std::pair<const char*, int> modes[] = { { "up", 10 }, { "down", 32 }, { "up-down", 53 }, { "random", 74 }, { "as played", 96 } };
    static const std::pair<const char*, int> rates[] = { { "1/4", 9 }, { "1/8", 28 }, { "1/8T", 46 }, { "1/16", 64 }, { "1/16T", 82 }, { "1/32", 100 } };
    static const int oct[] = { 21, 64, 106, 127 };
    for (auto& [k, v] : modes)
        if (pattern == k)
            cc (arpChannel, ARPM, v);
    for (auto& [k, v] : rates)
        if (rate == k)
            cc (arpChannel, ARPR, v);
    cc (arpChannel, ARPO, oct[std::clamp (octaves, 1, 4) - 1]);
    cc (arpChannel, ARPE, 127);
}

void MidiOutEncoder::attach (Engine& e)
{
    int top = 0;
    for (auto& p : e.parts)
        for (int i : p.sids)
            top = std::max (top, i + 1);
    if (top > 0)
        setSidCount (top);
    e.onNote = [this] (int sid, int, int note, int vel, bool on) {
        if (arpBoard)
            return;
        if (on)
            noteOn (sid, note, vel);
        else
            noteOff (sid, note);
    };
    e.onBend = [this] (int sid, double st) {
        if (! bendBoard)
            pitchBend (sid, st);
    };
    e.onRawNote = [this] (int ch, int note, int vel, bool on) { rawNote (ch, note, vel, on); };
    e.onRawBend = [this] (int ch, int value) { rawBend (ch, value); };
    e.onPatch = [this] (int sid, const Patch& p) { patch (sid, p); };
    e.onPanic = [this] { allNotesOff(); };
}

void MidiClockGen::setBpm (double bpm)
{
    bpm = std::clamp (bpm, 20.0, 400.0);
    if (active)
        rebase (base + (double) index * period());   // next pulse keeps its time
    tempo = bpm;
}

void MidiClockGen::rebase (double at)
{
    base = at;
    index = 0;
}

uint8_t MidiClockGen::start (double nowSeconds)
{
    base = nowSeconds;
    index = 1;
    active = true;
    return kStart;
}

uint8_t MidiClockGen::resume (double nowSeconds)
{
    start (nowSeconds);
    return kContinue;
}

uint8_t MidiClockGen::stop()
{
    active = false;
    return kStop;
}

int MidiClockGen::due (double nowSeconds)
{
    if (! active)
        return 0;
    int n = 0;
    while (base + (double) index * period() <= nowSeconds + 1e-9)
    {
        ++index;
        ++n;
    }
    return n;
}

} // namespace msid
