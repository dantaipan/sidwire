// Ports of the Flusher parts of tests/test_transport.py and test_phase5.py
#include "msid/Flusher.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <thread>

using namespace msid;
using namespace std::chrono_literals;

TEST_CASE ("knob sweep coalesces into one write", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, { SidState() });
    {
        auto e = fl.edit();
        for (int fc = 0; fc < 2048; fc += 7)
            fl.states[0].setCutoff (fc);
    }
    CHECK (fl.flush() == 1);
    auto w = t.take();
    REQUIRE (w.size() == 1);
    CHECK (w[0] == Write { 0xD415, { 2044 & 7, 2044 >> 3 } });
    CHECK (fl.flush() == 0);
}

TEST_CASE ("retrigger inside one window is not lost", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, { SidState() });
    {
        auto e = fl.edit();
        fl.states[0].setWaveform (0, TRI);
    }
    fl.gate (0, 0, true);
    fl.flush();
    t.take();
    fl.gate (0, 0, false);
    fl.gate (0, 0, true);
    fl.flush();
    auto w = t.take();
    REQUIRE (w.size() == 2);
    CHECK (w[0] == Write { 0xD404, { 0x10 } });
    CHECK (w[1] == Write { 0xD404, { 0x11 } });
}

TEST_CASE ("background thread sends", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, { SidState() });
    fl.start();
    {
        auto e = fl.edit();
        fl.states[0].setVolume (9);
    }
    for (int i = 0; i < 200 && fl.writesSent == 0; ++i)
        std::this_thread::sleep_for (5ms);
    fl.stop();
    auto w = t.take();
    REQUIRE (w.size() == 1);
    CHECK (w[0] == Write { 0xD418, { 0x09 } });
}

namespace {
struct Flaky : Transport
{
    std::atomic<bool> down { false };
    DryRunTransport inner;
    void write (uint16_t a, const std::vector<uint8_t>& d) override
    {
        if (down)
            throw TransportError ("unreachable");
        inner.write (a, d);
    }
};
} // namespace

TEST_CASE ("reconnect resyncs every register", "[flusher]")
{
    Flaky t;
    Flusher fl (t, { SidState() });
    fl.backoffMin = fl.backoffMax = 0.02;
    std::atomic<bool> reconnected { false };
    fl.onReconnect = [&] { reconnected = true; };
    fl.start();
    t.down = true;
    {
        auto e = fl.edit();
        fl.states[0].setVolume (9);
    }
    for (int i = 0; i < 200 && fl.connected; ++i)
        std::this_thread::sleep_for (5ms);
    REQUIRE_FALSE (fl.connected);
    {
        auto e = fl.edit();
        fl.states[0].setCutoff (100);
    }
    t.down = false;
    for (int i = 0; i < 200 && ! reconnected; ++i)
        std::this_thread::sleep_for (5ms);
    fl.stop (false);
    REQUIRE (reconnected);
    bool full = false;
    for (auto& w : t.inner.take())
        if (w.address == 0xD400 && w.data.size() == 25)
        {
            full = true;
            CHECK (w.data[0x18] == 9);
            CHECK ((w.data[0x16] << 3 | w.data[0x15]) == 100);
        }
    CHECK (full);
}

namespace {
// what the C64U's memory holds after the writes
void land (std::map<int, uint8_t>& mem, const std::vector<Write>& ws)
{
    for (auto& w : ws)
        for (size_t i = 0; i < w.data.size(); ++i)
            mem[w.address + (int) i] = w.data[i];
}

std::vector<SidState> eightSids (int n = 8)
{
    std::vector<SidState> s;
    for (int i = 0; i < n; ++i)
        s.emplace_back ((uint16_t) (0xD400 + 0x20 * i));
    return s;
}

// flushes until the $18 smoothing has nothing left; returns each write's landing
std::vector<std::vector<Write>> drain (Flusher& fl, DryRunTransport& t, std::map<int, uint8_t>& mem)
{
    std::vector<std::vector<Write>> steps;
    for (int i = 0; i < 1000; ++i)
    {
        fl.flush();
        auto w = t.take();
        land (mem, w);
        if (! w.empty())
            steps.push_back (w);
        if (! fl.smoothing())
            break;
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
    return steps;
}

uint8_t modeVol (const std::map<int, uint8_t>& mem, int base)
{
    auto it = mem.find (base + MODE_VOL);
    return it == mem.end() ? 0 : it->second;
}
} // namespace

TEST_CASE ("merged span: one write per batch, the same registers as one write per SID", "[flusher]")
{
    DryRunTransport perSid, merged;
    Flusher a (perSid, eightSids()), b (merged, eightSids());
    REQUIRE (b.setMergeSpan (true));
    b.setSoftModeVol (true);
    std::map<int, uint8_t> memA, memB;
    uint32_t rng = 12345;
    auto rnd = [&] (int n) { rng = rng * 1103515245u + 12345u; return (int) ((rng >> 16) % (uint32_t) n); };
    for (int round = 0; round < 300; ++round)
    {
        int edits = 1 + rnd (6);
        std::vector<std::function<void (Flusher&)>> ops;
        for (int k = 0; k < edits; ++k)
        {
            int sid = rnd (8), voice = rnd (3), kind = rnd (6), v = rnd (4096);
            ops.push_back ([=] (Flusher& f) {
                auto& st = f.states[(size_t) sid];
                switch (kind)
                {
                    case 0: st.setFreq (voice, v * 13); break;
                    case 1: st.setCutoff (v / 2); break;
                    case 2: st.setAdsr (voice, v & 15, (v >> 4) & 15, (v >> 8) & 15, v & 15); break;
                    case 3: st.setPulseWidth (voice, v); break;
                    case 4: st.setVolume (v & 15); break;
                    default: st.setGate (voice, v & 1); break;
                }
            });
        }
        for (auto* f : { &a, &b })
        {
            {
                auto e = f->edit();
                for (auto& op : ops)
                    op (*f);
            }
            f->flush();
        }
        land (memA, perSid.take());
        auto wb = merged.take();
        CHECK (wb.size() <= 2);
        land (memB, wb);
        for (auto& [addr, val] : memA)
            if ((addr & 0x1F) != MODE_VOL)   // $18 may land a few writes later (smoothing)
                REQUIRE (memB[addr] == val);
    }
    drain (b, merged, memB);
    for (auto& [addr, val] : memA)
        REQUIRE (memB[addr] == val);
}

TEST_CASE ("merged span: a gate waiting for its rates still comes second", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids());
    REQUIRE (fl.setMergeSpan (true));
    {
        auto e = fl.edit();
        fl.states[2].setFreq (0, 0x1234);
        fl.states[5].setAdsr (1, 3, 4, 5, 6);   // rates change ...
        fl.states[5].setGate (1, true);         // ... under a new note
    }
    fl.flush();
    auto w = t.take();
    REQUIRE (w.size() == 2);
    // first: from SID 3's frequency to SID 6's attack/decay, the gate still off
    CHECK (w[0].address == 0xD440);
    CHECK (w[0].data.size() == 0xA0 + 7 + 6 - 0x40);
    CHECK ((w[0].data[0xA0 + 7 + 4 - 0x40] & GATE) == 0);
    CHECK ((w[0].data[0] | w[0].data[1] << 8) == 0x1234);
    CHECK (w[0].data[0xA0 + 7 + 5 - 0x40] == 0x34);
    // then the gate, and the release after it (before a gate-on it would bring the ADSR delay)
    CHECK (w[1] == Write { 0xD4A0 + 7 + 4, { GATE, 0x34, 0x56 } });
}

TEST_CASE ("merged span: only for SIDs next to each other", "[flusher]")
{
    DryRunTransport t;
    Flusher gap (t, { SidState (0xD400), SidState (0xD440) });
    CHECK_FALSE (gap.setMergeSpan (true));
    CHECK_FALSE (gap.mergeSpan());
    Flusher two (t, { SidState (0xD420), SidState (0xD400) });
    CHECK (two.setMergeSpan (true));
}

TEST_CASE ("merged span: silent SIDs' volume moves a step at a time", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (10));
    REQUIRE (fl.setMergeSpan (true));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        for (auto& st : fl.states)
        {
            st.setFilterMode (LP);
            st.setVolume (15);
        }
    }
    auto steps = drain (fl, t, mem);
    std::map<int, uint8_t> before;
    int writes = 0;
    for (auto& w : steps)
    {
        auto after = before;
        land (after, w);
        int moved = 0;
        for (int i = 0; i < 10; ++i)
        {
            int base = 0xD400 + 0x20 * i;
            uint8_t a = modeVol (before, base), b = modeVol (after, base);
            moved += std::abs ((b & 0x0F) - (a & 0x0F));
            if ((a & 0xF0) != (b & 0xF0))
                CHECK (((a | b) & 0x0F) == 0);   // the mode only switches at volume 0
        }
        CHECK (moved <= Flusher::kSoftStepsPerWrite);
        before = after;
        ++writes;
    }
    for (int i = 0; i < 10; ++i)
        CHECK (modeVol (mem, 0xD400 + 0x20 * i) == (LP | 15));
    CHECK (writes >= 150 / Flusher::kSoftStepsPerWrite);
}

TEST_CASE ("merged span: a silent SID changes its filter mode at volume 0", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (3));
    REQUIRE (fl.setMergeSpan (true));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        fl.states[1].setFilterMode (LP);
        fl.states[1].setVolume (12);
    }
    drain (fl, t, mem);
    REQUIRE (modeVol (mem, 0xD420) == (LP | 12));
    {
        auto e = fl.edit();
        fl.states[1].setFilterMode (HP);
    }
    std::vector<uint8_t> seen;
    for (auto& w : drain (fl, t, mem))
    {
        std::map<int, uint8_t> m;
        land (m, w);
        if (m.count (0xD420 + MODE_VOL))
            seen.push_back (m[0xD420 + MODE_VOL]);
    }
    // down to 0 in LP, HP at 0, back up to 12
    REQUIRE (seen.size() == 12 + 1 + 12);
    CHECK (seen[11] == LP);
    CHECK (seen[12] == HP);
    CHECK (seen.back() == (HP | 12));
}

TEST_CASE ("merged span: sounding SIDs take a new volume at once, one SID at a time", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (10));
    REQUIRE (fl.setMergeSpan (true));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        for (auto& st : fl.states)
        {
            st.setVolume (15);
            st.setFreq (0, 0x1000);
            st.setGate (0, true);
        }
    }
    drain (fl, t, mem);
    {
        auto e = fl.edit();
        for (auto& st : fl.states)
            st.setVolume (3);
    }
    auto steps = drain (fl, t, mem);
    std::map<int, uint8_t> before = mem;
    for (int i = 0; i < 10; ++i)
        before[0xD400 + 0x20 * i + MODE_VOL] = 15;
    for (auto& w : steps)
    {
        auto after = before;
        land (after, w);
        int jumped = 0;
        for (int i = 0; i < 10; ++i)
        {
            int base = 0xD400 + 0x20 * i;
            if (modeVol (before, base) != modeVol (after, base))
            {
                ++jumped;
                CHECK (modeVol (after, base) == 3);   // straight to it, no ramp
            }
        }
        CHECK (jumped <= 1);
        before = after;
    }
    for (int i = 0; i < 10; ++i)
        CHECK (modeVol (mem, 0xD400 + 0x20 * i) == 3);
}

TEST_CASE ("soft mode/volume off (as bridge.py): a volume change lands on every SID in one flush", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (2));
    {
        auto e = fl.edit();
        fl.states[0].setVolume (15);
        fl.states[1].setVolume (15);
    }
    fl.flush();
    std::map<int, uint8_t> mem;
    land (mem, t.take());
    CHECK (modeVol (mem, 0xD400) == 15);
    CHECK (modeVol (mem, 0xD420) == 15);
    CHECK_FALSE (fl.smoothing());
}

TEST_CASE ("merged span: a silent SID changes its filter routing at volume 0", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (3));
    REQUIRE (fl.setMergeSpan (true));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        fl.states[2].setFilterMode (LP);
        fl.states[2].setVolume (6);
        for (int v = 0; v < 3; ++v)
            fl.states[2].setFilterRoute (v, true);
    }
    drain (fl, t, mem);
    REQUIRE ((mem[0xD440 + RES_FILT] & 0x07) == 0x07);
    {
        auto e = fl.edit();
        for (int v = 0; v < 3; ++v)
            fl.states[2].setFilterRoute (v, false);
        fl.states[2].setResonance (9);
    }
    for (auto& w : drain (fl, t, mem))
    {
        std::map<int, uint8_t> m;
        land (m, w);
        if (m.count (0xD440 + RES_FILT) && (m[0xD440 + RES_FILT] & 0x0F) == 0)
            CHECK ((m[0xD440 + MODE_VOL] & 0x0F) == 0);   // routed off only while silent
    }
    CHECK ((mem[0xD440 + RES_FILT] & 0x0F) == 0);
    CHECK ((mem[0xD440 + RES_FILT] >> 4) == 9);
    CHECK (modeVol (mem, 0xD440) == (LP | 6));
}

TEST_CASE ("soft mode/volume without merging: two silent SIDs step up a little at a time", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (2));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        fl.states[0].setVolume (15);
        fl.states[1].setVolume (15);
    }
    auto steps = drain (fl, t, mem);
    CHECK (steps.size() >= 30 / Flusher::kSoftStepsPerWrite);
    CHECK (modeVol (mem, 0xD400) == 15);
    CHECK (modeVol (mem, 0xD420) == 15);
}

TEST_CASE ("merged span: a sounding SID dips to volume 0 for a new filter mode, quickly", "[flusher]")
{
    DryRunTransport t;
    Flusher fl (t, eightSids (3));
    REQUIRE (fl.setMergeSpan (true));
    fl.setSoftModeVol (true);
    std::map<int, uint8_t> mem;
    {
        auto e = fl.edit();
        fl.states[0].setFilterMode (LP);
        fl.states[0].setVolume (15);
        fl.states[0].setFreq (0, 0x2000);
        fl.states[0].setGate (0, true);
        for (int v = 0; v < 3; ++v)
            fl.states[0].setFilterRoute (v, true);
    }
    drain (fl, t, mem);
    REQUIRE (modeVol (mem, 0xD400) == (LP | 15));
    {
        auto e = fl.edit();
        fl.states[0].setFilterMode (0);
        for (int v = 0; v < 3; ++v)
            fl.states[0].setFilterRoute (v, false);
    }
    std::vector<uint8_t> seen;
    uint8_t last = LP | 15;
    for (auto& w : drain (fl, t, mem))
    {
        std::map<int, uint8_t> m;
        land (m, w);
        if (! m.count (0xD400 + MODE_VOL))
            continue;
        uint8_t v = m[0xD400 + MODE_VOL];
        CHECK (std::abs ((v & 0x0F) - (last & 0x0F)) <= Flusher::kDuckStep);
        if ((v & 0xF0) != (last & 0xF0))
            CHECK (((v | last) & 0x0F) == 0);           // the mode switches at 0
        if (m.count (0xD400 + RES_FILT) && (m[0xD400 + RES_FILT] & 0x0F) == 0)
            CHECK (((v & 0x0F) == 0 || (v & 0xF0) == 0));   // unrouted only at 0 or after
        seen.push_back (v);
        last = v;
    }
    CHECK (seen.size() <= 10);   // 15 -> 0 -> 15 in steps of 4, and the switch
    CHECK (modeVol (mem, 0xD400) == 15);
    CHECK ((mem[0xD400 + RES_FILT] & 0x0F) == 0);
}
