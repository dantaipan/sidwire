#include "msid/UsbSidTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>

using namespace msid;

namespace {
struct Log
{
    std::vector<std::array<int, 3>> writes;
    int flushes = 0, closes = 0;
    bool lost = false;
};

class FakeBackend : public UsbSidBackend
{
public:
    FakeBackend (Log& l, std::vector<UsbSidSlot> s) : log (l), s_ (std::move (s)) {}
    std::vector<UsbSidBoard> boards() override { return { { 0, "SN0", 2, -1, 13 }, { 1, "SN1", 1, -1, 13 } }; }
    std::vector<UsbSidSlot> slots() override { return s_; }
    void writeRing (int l, uint8_t r, uint8_t v) override { log.writes.push_back ({ l, r, v }); }
    void flushAll() override { ++log.flushes; }
    bool anyBoardLost() override { return log.lost; }
    void close() override { ++log.closes; }
    Log& log;
    std::vector<UsbSidSlot> s_;
};

std::vector<UsbSidSlot> threeSids() { return { { 0, 0, 3, }, { 0, 1, 2 }, { 1, 0, 3 } }; }
} // namespace

TEST_CASE ("synthBases step by 0x20")
{
    REQUIRE (UsbSidTransport::synthBases (3) == std::vector<uint16_t> { 0xD400, 0xD420, 0xD440 });
}

TEST_CASE ("four SIDs on one board use their own register blocks")
{
    Log log;
    UsbSidTransport t (std::make_unique<FakeBackend> (log, std::vector<UsbSidSlot> { { 0, 0, 2 }, { 0, 1, 2 }, { 0, 2, 2 }, { 0, 3, 2 } }));
    for (auto base : UsbSidTransport::synthBases (t.sidCount()))
        t.write (static_cast<uint16_t> (base + 4), { 0x41 });
    REQUIRE (log.writes == std::vector<std::array<int, 3>> { { 0, 0x04, 0x41 }, { 1, 0x24, 0x41 }, { 2, 0x44, 0x41 }, { 3, 0x64, 0x41 } });
}

TEST_CASE ("write maps address to logical SID and register")
{
    Log log;
    UsbSidTransport t (std::make_unique<FakeBackend> (log, threeSids()));
    t.write (0xD424, { 0x41, 0x10 });
    t.write (0xD440 + 0x18, { 0x0F });
    REQUIRE (log.writes == std::vector<std::array<int, 3>> { { 1, 0x24, 0x41 }, { 1, 0x25, 0x10 }, { 2, 0x18, 0x0F } });
    REQUIRE (t.sidCount() == 3);
    REQUIRE (t.describe().find ("8580") != std::string::npos);
}

TEST_CASE ("bad addresses throw")
{
    Log log;
    UsbSidTransport t (std::make_unique<FakeBackend> (log, threeSids()));
    REQUIRE_THROWS_AS (t.write (0xD3FF, { 0 }), TransportError);
    REQUIRE_THROWS_AS (t.write (0xD460, { 0 }), TransportError);
    REQUIRE_THROWS_AS (t.write (0xD41F, { 0, 0 }), TransportError);
    REQUIRE (log.writes.empty());
}

TEST_CASE ("flush hooks: flushAll after a flush, a lost board fails the next one")
{
    Log log;
    UsbSidTransport t (std::make_unique<FakeBackend> (log, threeSids()));
    t.beginFlush();
    t.endFlush();
    REQUIRE (log.flushes == 1);
    log.lost = true;
    REQUIRE_THROWS_AS (t.beginFlush(), TransportError);
}

TEST_CASE ("no SIDs throws, close is idempotent")
{
    Log log;
    REQUIRE_THROWS_AS (UsbSidTransport (std::make_unique<FakeBackend> (log, std::vector<UsbSidSlot> {})), TransportError);
    REQUIRE (log.closes == 1);
    Log log2;
    UsbSidTransport t (std::make_unique<FakeBackend> (log2, threeSids()));
    t.close();
    t.close();
    REQUIRE (log2.closes == 1);
}

TEST_CASE ("open: a missing library or no board throws TransportError, never anything else")
{
    // USBSID_LIB may name a real driver library (CI): it loads, then finds no board
    try { UsbSidTransport::open(); }
    catch (const TransportError&) {}
    REQUIRE_NOTHROW (UsbSidTransport::enumerate());
}

TEST_CASE ("the library named by USBSID_LIB loads and binds")
{
    if (const char* lib = std::getenv ("USBSID_LIB"); lib != nullptr && *lib != '\0')
        REQUIRE (UsbSidTransport::driverAvailable());
}

TEST_CASE ("Flusher drives the transport")
{
    Log log;
    UsbSidTransport t (std::make_unique<FakeBackend> (log, threeSids()));
    std::vector<SidState> states;
    for (auto b : UsbSidTransport::synthBases (t.sidCount()))
        states.emplace_back (b);
    Flusher fl (t, states);
    {
        auto e = fl.edit();
        fl.states[1].setCutoff (100);
    }
    REQUIRE (fl.flush() > 0);
    REQUIRE (log.flushes == 1);
    REQUIRE (! log.writes.empty());
    REQUIRE (log.writes.front()[0] == 1);
}
