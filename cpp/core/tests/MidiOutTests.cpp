// MIDI out: CC map defaults and DUMP parsing, value scaling, change-only sending, Engine hooks.
#include "msid/MidiOut.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace msid;
using Bytes = std::vector<uint8_t>;

namespace {
std::vector<Bytes> capture;
MidiOutEncoder::Sink grab() { return [] (const Bytes& b) { capture.push_back (b); }; }

Bytes dumpFrame (int page, const CcMap& m)
{
    Bytes f { 0xF0, 0x50, 0x2E, (uint8_t) page };
    for (int i = 0; i < 24; ++i)
    {
        size_t id = (size_t) page * 24 + (size_t) i;
        uint8_t v = id < 64 ? m.cc[id] : 0xFF;
        f.push_back (v >> 4);
        f.push_back (v & 0x0F);
    }
    f.push_back (0xF7);
    return f;
}

// Firmware side of a CC value (src/midi/midi_handler.c): nibble = v * 15 / 127.
int fwNibble (int v) { return v * 15 / 127; }
}

TEST_CASE ("midiout: defaults table", "[midiout]")
{
    auto m = CcMap::defaults();
    CHECK (m[ccfn::NOTE] == 28);
    CHECK (m[ccfn::PWM] == 1);
    CHECK (m[ccfn::ATT] == 73);
    CHECK (m[ccfn::FFC] == 74);
    CHECK (m[ccfn::VOL] == 7);
    CHECK (m[ccfn::LPF] == 80);
    CHECK (m[ccfn::ANOF] == 123);
    CHECK (m[ccfn::POLY] == 127);
    CHECK (! m.assigned (ccfn::BMSB));
    CHECK (! m.assigned (ccfn::MODL));
}

TEST_CASE ("midiout: defaults round trip through a DUMP", "[midiout]")
{
    auto m = CcMap::defaults();
    std::vector<Bytes> pages;
    for (int p = 3; p >= 0; --p)   // order does not matter
        pages.push_back (dumpFrame (p, m));
    auto parsed = parseCcMapDump (pages);
    REQUIRE (parsed);
    CHECK (*parsed == m);
    CHECK (buildCcMapDumpRequest (2) == Bytes { 0xF0, 0x50, 0x2D, 0x02, 0xF7 });
}

TEST_CASE ("midiout: DUMP with unassigned and remapped ids", "[midiout]")
{
    auto m = CcMap::defaults();
    m.cc[ccfn::ATT] = 0x1C;                 // remapped: wire 01 0C
    m.cc[ccfn::FFC] = kCcUnassigned;        // unbound: wire 0F 0F
    std::vector<Bytes> pages;
    for (int p = 0; p < 4; ++p)
        pages.push_back (dumpFrame (p, m));
    CHECK (pages[0][4 + 2 * ccfn::ATT] == 0x01);
    CHECK (pages[0][5 + 2 * ccfn::ATT] == 0x0C);
    auto parsed = parseCcMapDump (pages);
    REQUIRE (parsed);
    CHECK ((*parsed)[ccfn::ATT] == 0x1C);
    CHECK (! parsed->assigned (ccfn::FFC));
    CHECK ((*parsed)[ccfn::DEC] == 75);
}

TEST_CASE ("midiout: bad DUMP is refused", "[midiout]")
{
    auto m = CcMap::defaults();
    auto all = [&] { std::vector<Bytes> v; for (int p = 0; p < 4; ++p) v.push_back (dumpFrame (p, m)); return v; };
    auto ok = all();
    CHECK (parseCcMapDump (ok));
    auto missing = ok; missing.pop_back();
    CHECK (! parseCcMapDump (missing));
    auto dup = ok; dup[3] = dup[2];
    CHECK (! parseCcMapDump (dup));
    auto nib = ok; nib[1][6] = 0x10;
    CHECK (! parseCcMapDump (nib));
    auto hdr = ok; hdr[0][2] = 0x2D;
    CHECK (! parseCcMapDump (hdr));
    auto shortf = ok; shortf[0].pop_back();
    CHECK (! parseCcMapDump (shortf));
}

TEST_CASE ("midiout: scaling inverts the firmware v*15/127 for every nibble", "[midiout]")
{
    for (int n = 0; n <= 15; ++n)
    {
        int v = ccFromRange (n, 15);
        CHECK (v >= 0);
        CHECK (v <= 127);
        CHECK (fwNibble (v) == n);
    }
    CHECK (ccFromRange (15, 15) == 127);
    CHECK (ccFromRange (0, 15) == 0);

    // ADSR, resonance and volume through the encoder
    for (int n = 0; n <= 15; ++n)
    {
        capture.clear();
        MidiOutEncoder enc (grab());
        Patch p;
        p.attack = n; p.decay = n; p.sustain = n; p.release = n; p.resonance = n; p.volume = n;
        enc.patch (0, p);
        int seen = 0;
        for (auto& b : capture)
            if (b.size() == 3 && b[0] == 0xB0)
                for (int fn : { ccfn::ATT, ccfn::DEC, ccfn::SUS, ccfn::REL, ccfn::RES, ccfn::VOL })
                    if (b[1] == enc.ccMap()[fn])
                    {
                        CHECK (fwNibble (b[2]) == n);
                        ++seen;
                    }
        CHECK (seen >= 1);
    }
}

TEST_CASE ("midiout: PWM and cutoff scale within one step of intent", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    Patch p;
    p.pulseWidth = 2048;
    p.cutoff = 2047;
    enc.patch (0, p);
    int pwm = -1, fc = -1;
    for (auto& b : capture)
    {
        if (b[1] == 1) pwm = b[2];
        if (b[1] == 74) fc = b[2];
    }
    REQUIRE (pwm >= 0);
    REQUIRE (fc >= 0);
    CHECK (std::abs (pwm * 4095 / 127 - 2048) <= 4095 / 127);
    CHECK (fc == 127);
    CHECK (fc * 2047 / 127 == 2047);
}

TEST_CASE ("midiout: patch sends only changed CCs, skips unassigned", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    Patch p;
    enc.patch (0, p);
    size_t first = capture.size();
    CHECK (first > 8);
    enc.patch (0, p);
    CHECK (capture.size() == first);   // nothing changed

    capture.clear();
    p.cutoff = 1000;
    enc.patch (0, p);
    REQUIRE (capture.size() == 1);
    CHECK (capture[0][0] == 0xB0);
    CHECK (capture[0][1] == 74);

    capture.clear();
    enc.patch (1, p);   // other channel has its own cache
    CHECK (capture.size() == first);
    CHECK (capture[0][0] == 0xB1);

    auto m = CcMap::defaults();
    m.cc[ccfn::FFC] = kCcUnassigned;
    capture.clear();
    MidiOutEncoder enc2 (grab(), m);
    enc2.patch (0, Patch {});
    for (auto& b : capture)
        CHECK (b[1] != 74);
    CHECK (capture.size() == first - 1);
}

TEST_CASE ("midiout: waveform and filter routing bits", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    Patch p;
    p.waveform = "saw";
    p.filterMode = "lp";
    p.filterVoices = true;
    enc.patch (0, p);
    auto val = [&] (int cc) { for (auto& b : capture) if (b[1] == cc) return (int) b[2]; return -1; };
    CHECK (val (22) == 127);   // SAWT
    CHECK (val (21) == 0);     // PULS
    CHECK (val (80) == 127);   // LPF
    CHECK (val (81) == 0);     // BPF
    CHECK (val (16) == 127);   // FLT1
    capture.clear();
    p.filterMode = "off";
    enc.patch (0, p);
    CHECK (val (16) == 0);     // no mode: routing off
}

TEST_CASE ("midiout: note channel is sid + 1", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.noteOn (0, 60, 100);
    enc.noteOn (3, 64, 90);
    enc.noteOn (20, 65, 80);   // capped at channel 16
    enc.noteOff (3, 64);
    REQUIRE (capture.size() == 4);
    CHECK (capture[0] == Bytes { 0x90, 60, 100 });
    CHECK (capture[1] == Bytes { 0x93, 64, 90 });
    CHECK (capture[2][0] == 0x9F);
    CHECK (capture[3] == Bytes { 0x83, 64, 0 });
}

TEST_CASE ("midiout: pitch bend and all notes off", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.pitchBend (0, 0.0);
    enc.pitchBend (0, 0.0);   // unchanged
    enc.pitchBend (1, 2.0);
    enc.pitchBend (1, -2.0);
    REQUIRE (capture.size() == 3);
    CHECK (capture[0] == Bytes { 0xE0, 0x00, 0x40 });
    CHECK (capture[1] == Bytes { 0xE1, 0x7F, 0x7F });
    CHECK (capture[2] == Bytes { 0xE1, 0x00, 0x00 });
    capture.clear();
    enc.allNotesOff();
    CHECK (capture == std::vector<Bytes> { { 0xB0, 123, 0 } });
}

TEST_CASE ("midiout: engine hooks fire for a poly chord", "[midiout]")
{
    DryRunTransport t;
    std::vector<SidState> states;
    for (int i = 0; i < 3; ++i)
        states.emplace_back ((uint16_t) (0xD400 + 0x20 * i));
    Flusher fl (t, std::move (states));
    EngineConfig c;
    c.muteAfterRelease = false;
    Engine e (fl, c);
    double now = 0;
    e.now = [&] { return now; };
    e.initChip();

    struct Ev { int sid, voice, note, vel; bool on; };
    std::vector<Ev> ev;
    e.onNote = [&] (int s, int v, int n, int vel, bool on) { ev.push_back ({ s, v, n, vel, on }); };
    for (int n : { 60, 64, 67 })
        e.handle (MidiEvent::noteOn (0, n, 90));
    REQUIRE (ev.size() == 3);
    for (auto& x : ev)
    {
        CHECK (x.on);
        CHECK (x.vel == 90);
    }
    CHECK (ev[0].note == 60);
    CHECK (ev[2].note == 67);
    e.handle (MidiEvent::noteOff (0, 64));
    REQUIRE (ev.size() == 4);
    CHECK (! ev[3].on);
    CHECK (ev[3].note == 64);
    CHECK (ev[3].sid == ev[1].sid);

    // end to end through an encoder: note-on lands on channel sid + 1
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.attach (e);
    e.handle (MidiEvent::noteOn (0, 72, 100));
    REQUIRE (! capture.empty());
    auto& last = capture.back();
    CHECK ((last[0] & 0xF0) == 0x90);
    CHECK (last[1] == 72);
    CHECK (last[2] == 100);
}

TEST_CASE ("midiout: engine patch and bend hooks", "[midiout]")
{
    DryRunTransport t;
    std::vector<SidState> states;
    states.emplace_back ((uint16_t) 0xD400);
    Flusher fl (t, std::move (states));
    Engine e (fl, EngineConfig {});
    e.initChip();
    int patches = 0;
    double bend = 99;
    e.onPatch = [&] (int, const Patch&) { ++patches; };
    e.onBend = [&] (int, double st) { bend = st; };
    PatchUpdate u;
    u.cutoff = 500;
    e.applyPatch (e.parts[0], u);
    CHECK (patches == 1);
    e.handle (MidiEvent::bend (0, 0));
    CHECK (bend == 0.0);
}

namespace {
struct Rig
{
    DryRunTransport t;
    std::unique_ptr<Flusher> fl;
    std::unique_ptr<Engine> e;
    Rig()
    {
        std::vector<SidState> states;
        states.emplace_back ((uint16_t) 0xD400);
        states.emplace_back ((uint16_t) 0xD420);
        fl = std::make_unique<Flusher> (t, std::move (states));
        e = std::make_unique<Engine> (*fl, EngineConfig {});
        e->initChip();
        capture.clear();
    }
};
}

TEST_CASE ("midiout: raw bend bytes and cache", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.setSidCount (2);
    enc.rawBend (0, 100);   // off: silent
    CHECK (capture.empty());
    enc.setBendByBoard (true);
    enc.rawBend (0, 0);
    REQUIRE (capture.size() == 2);   // every SID channel
    CHECK (capture[0] == Bytes { 0xE0, 0x00, 0x40 });
    CHECK (capture[1] == Bytes { 0xE1, 0x00, 0x40 });
    capture.clear();
    enc.rawBend (0, 0);
    CHECK (capture.empty());   // change only
    enc.rawBend (3, -8192);
    REQUIRE (capture.size() == 2);
    CHECK (capture[0] == Bytes { 0xE0, 0x00, 0x00 });
    capture.clear();
    enc.rawBend (0, 8191);
    CHECK (capture[0] == Bytes { 0xE0, 0x7F, 0x7F });
    enc.rawBend (0, 1000000);   // clamped, cached
    CHECK (capture.size() == 2);
    enc.allNotesOff();   // forgets bend state
    capture.clear();
    enc.rawBend (0, 8191);
    CHECK (capture.size() == 2);
}

TEST_CASE ("midiout: raw bend on arp channel", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.setSidCount (3);
    enc.setBendByBoard (true);
    enc.setArpByBoard (true);
    capture.clear();
    enc.rawBend (4, 512);
    REQUIRE (capture.size() == 1);
    CHECK (capture[0] == Bytes { 0xE4, 0x00, 0x44 });
}

TEST_CASE ("midiout: bendByBoard ignores semitone bend", "[midiout]")
{
    Rig r;
    MidiOutEncoder enc (grab());
    enc.attach (*r.e);
    enc.setBendByBoard (true);
    r.e->handle (MidiEvent::bend (0, 2048));
    REQUIRE (! capture.empty());
    for (auto& b : capture)
        CHECK (b.size() == 3);
    CHECK ((capture[0][0] & 0xF0) == 0xE0);
    CHECK (capture[0][1] == 0x00);
    CHECK (capture[0][2] == 0x50);   // 0x2800
    CHECK (capture.size() == 2);     // two SIDs in parts, one raw message each
    enc.setBendByBoard (false);
    capture.clear();
    r.e->handle (MidiEvent::bend (0, 4096));
    REQUIRE (! capture.empty());   // semitone path back
}

TEST_CASE ("midiout: raw notes on input channel, onNote ignored", "[midiout]")
{
    Rig r;
    MidiOutEncoder enc (grab());
    enc.attach (*r.e);
    r.e->handle (MidiEvent::noteOn (0, 60, 100));
    REQUIRE (! capture.empty());
    CHECK (capture.back() == Bytes { 0x90, 60, 100 });   // normal path
    enc.setArpByBoard (true);
    REQUIRE (capture.back() == Bytes { 0xB0, 123, 0 });   // all notes off first
    capture.clear();
    r.e->handle (MidiEvent::noteOn (0, 64, 90));
    REQUIRE (capture.size() == 1);
    CHECK (capture[0] == Bytes { 0x90, 64, 90 });   // omni -> channel 1, no per-SID copy
    r.e->handle (MidiEvent::noteOff (0, 64));
    REQUIRE (capture.size() == 2);
    CHECK (capture[1] == Bytes { 0x80, 64, 0 });

    enc.rawNote (5, 70, 0, true);   // velocity clamped
    CHECK (capture.back() == Bytes { 0x95, 70, 1 });
}

TEST_CASE ("midiout: arpByBoard switch sends all notes off, once", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.setArpByBoard (false);
    CHECK (capture.empty());
    enc.setArpByBoard (true);
    REQUIRE (capture.size() == 1);
    CHECK (capture[0] == Bytes { 0xB0, 123, 0 });
    enc.setArpByBoard (true);
    CHECK (capture.size() == 1);
    enc.setArpByBoard (false);
    REQUIRE (capture.size() == 2);
    CHECK (capture[1] == Bytes { 0xB0, 123, 0 });
    capture.clear();
    enc.rawNote (0, 60, 100, true);   // off again: silent
    CHECK (capture.empty());
}

TEST_CASE ("midiout: arp CC values", "[midiout]")
{
    const std::pair<const char*, int> modes[] = { { "up", 10 }, { "down", 32 }, { "up-down", 53 }, { "random", 74 }, { "as played", 96 } };
    const std::pair<const char*, int> rates[] = { { "1/4", 9 }, { "1/8", 28 }, { "1/8T", 46 }, { "1/16", 64 }, { "1/16T", 82 }, { "1/32", 100 } };
    const int oct[] = { 21, 64, 106, 127 };
    for (auto& [m, mv] : modes)
    {
        capture.clear();
        MidiOutEncoder enc (grab());
        enc.setArp (true, "1/8", m, 1);
        REQUIRE (capture.size() == 4);
        CHECK (capture[0] == Bytes { 0xB0, 113, (uint8_t) mv });
    }
    for (auto& [r, rv] : rates)
    {
        capture.clear();
        MidiOutEncoder enc (grab());
        enc.setArp (true, r, "up", 1);
        CHECK (capture[1] == Bytes { 0xB0, 114, (uint8_t) rv });
    }
    for (int n = 1; n <= 4; ++n)
    {
        capture.clear();
        MidiOutEncoder enc (grab());
        enc.setArp (true, "1/8", "up", n);
        CHECK (capture[2] == Bytes { 0xB0, 115, (uint8_t) oct[n - 1] });
        CHECK (capture[3] == Bytes { 0xB0, 112, 127 });
    }
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.setArp (true, "1/8", "up", 9);   // octaves clamp
    CHECK (capture[2][2] == 127);
}

TEST_CASE ("midiout: arp enable and disable sequences", "[midiout]")
{
    capture.clear();
    MidiOutEncoder enc (grab());
    enc.setArpChannel (3);
    enc.setArp (true, "1/16", "down", 2);
    REQUIRE (capture.size() == 4);
    CHECK (capture[0] == Bytes { 0xB2, 113, 32 });
    CHECK (capture[1] == Bytes { 0xB2, 114, 64 });
    CHECK (capture[2] == Bytes { 0xB2, 115, 64 });
    CHECK (capture[3] == Bytes { 0xB2, 112, 127 });
    capture.clear();
    enc.setArp (true, "1/16", "down", 2);
    CHECK (capture.empty());   // change only
    enc.setArp (true, "1/32", "down", 2);
    REQUIRE (capture.size() == 1);
    CHECK (capture[0] == Bytes { 0xB2, 114, 100 });
    capture.clear();
    enc.setArp (false, "1/32", "down", 2);
    REQUIRE (capture.size() == 2);
    CHECK (capture[0] == Bytes { 0xB2, 112, 0 });
    CHECK (capture[1] == Bytes { 0xB2, 123, 0 });
    capture.clear();
    enc.setArp (true, "1/32", "down", 2);   // re-enable resends ARPE only
    REQUIRE (capture.size() == 1);
    CHECK (capture[0] == Bytes { 0xB2, 112, 127 });
}

TEST_CASE ("midiout: arp skips unassigned CCs and follows remap", "[midiout]")
{
    auto m = CcMap::defaults();
    m.cc[ccfn::ARPR] = kCcUnassigned;
    m.cc[ccfn::ARPE] = 90;
    capture.clear();
    MidiOutEncoder enc (grab(), m);
    enc.setArp (true, "1/8", "up", 1);
    REQUIRE (capture.size() == 3);
    CHECK (capture[0] == Bytes { 0xB0, 113, 10 });
    CHECK (capture[1] == Bytes { 0xB0, 115, 21 });
    CHECK (capture[2] == Bytes { 0xB0, 90, 127 });
    capture.clear();
    enc.setArp (true, "bogus", "bogus", 1);   // unknown names skipped
    CHECK (capture.empty());
}

TEST_CASE ("midiout: raw hooks fire with input channel and stay silent when unset", "[midiout]")
{
    Rig r;
    std::vector<std::array<int, 4>> notes;
    std::vector<std::array<int, 2>> bends;
    r.e->handle (MidiEvent::noteOn (0, 60, 100));   // unset: no effect, no crash
    r.e->handle (MidiEvent::bend (0, 5));
    r.e->onRawNote = [&] (int ch, int n, int v, bool on) { notes.push_back ({ ch, n, v, on ? 1 : 0 }); };
    r.e->onRawBend = [&] (int ch, int v) { bends.push_back ({ ch, v }); };
    r.e->handle (MidiEvent::noteOn (0, 61, 90));
    r.e->handle (MidiEvent::noteOff (0, 61));
    r.e->handle (MidiEvent::bend (0, -8192));
    REQUIRE (notes.size() == 2);
    CHECK (notes[0] == std::array<int, 4> { 0, 61, 90, 1 });
    CHECK (notes[1][3] == 0);
    REQUIRE (bends.size() == 1);
    CHECK (bends[0] == std::array<int, 2> { 0, -8192 });
    // default encoder flags: nothing changes
    MidiOutEncoder enc (grab());
    CHECK (! enc.arpByBoard());
    CHECK (! enc.bendByBoard());
}

TEST_CASE ("midiout: clock bytes and no pulses before start", "[midiout]")
{
    MidiClockGen g;
    CHECK (g.due (10.0) == 0);
    CHECK (g.start (1.0) == 0xFA);
    CHECK (g.running());
    CHECK (g.stop() == 0xFC);
    CHECK (g.due (100.0) == 0);
    CHECK (g.resume (2.0) == 0xFB);
    CHECK (MidiClockGen::pulses (3) == Bytes { 0xF8, 0xF8, 0xF8 });
}

TEST_CASE ("midiout: clock pulse counts, no drift", "[midiout]")
{
    for (double bpm : { 120.0, 90.0 })
    {
        MidiClockGen g;
        g.setBpm (bpm);
        g.start (5.0);
        long long total = 0;
        for (int i = 1; i <= 6000; ++i)   // 10 ms polls over 60 s
        {
            total += g.due (5.0 + i * 0.01);
            if (i == 100)
                CHECK (total == (long long) (24 * bpm / 60.0));   // first second
        }
        CHECK (total == (long long) (24 * bpm));   // exactly 24 per beat, 60 s
    }
}

TEST_CASE ("midiout: clock jittery polls keep the count", "[midiout]")
{
    MidiClockGen g;
    g.start (0.0);
    long long total = 0;
    double t = 0;
    unsigned x = 12345;
    while (t < 60.0)
    {
        x = x * 1103515245u + 12345u;
        t += 0.001 + (x >> 16) % 40 / 1000.0;
        total += g.due (t);
    }
    total += g.due (60.0);
    CHECK (total == 2880);
}

TEST_CASE ("midiout: clock bpm change keeps phase", "[midiout]")
{
    MidiClockGen g;
    g.start (0.0);
    CHECK (g.due (1.0) == 48);   // 120 bpm
    g.setBpm (60.0);
    // next pulse of the old tempo at 1.0208333 stays, then 24 per second
    CHECK (g.due (1.02) == 0);
    CHECK (g.due (1.0209) == 1);
    CHECK (g.due (2.0209) == 24);
    g.setBpm (240.0);
    int n = g.due (3.0209);   // next 60 bpm pulse at 2.0625, then 96 per second
    CHECK (n == 93);
    CHECK (g.due (3.0209) == 0);
}
