#include "msid/SidDetect.h"
#include "FakeC64U.h"

#include <catch2/catch_test_macros.hpp>

using msid::FoundSid;
using msid::test::FakeC64U;

namespace {

// As a C64U answers (firmware 1.2.1), with the socket / UltiSID addresses and states given.
std::string addressing (const char* s1, const char* s2, const char* u1, const char* u2)
{
    return std::string ("{ \n  \"SID Addressing\" : { \n  \"SID Socket 1 Address\" : \"") + s1
         + "\",\n  \"SID Socket 2 Address\" : \"" + s2
         + "\",\n  \"Ext DualSID Range Split\" : \"Off\",\n  \"UltiSID 1 Address\" : \"" + u1
         + "\",\n  \"UltiSID 2 Address\" : \"" + u2
         + "\",\n  \"UltiSID Range Split\" : \"Off\",\n  \"Paddle Override\" : \"Enabled\",\n"
           "  \"Auto Address Mirroring\" : \"Enabled\"\n},\n  \"errors\" : [  ]\n}";
}

std::string sockets (const char* on1, const char* on2, const char* chip1 = "6581", const char* chip2 = "6581")
{
    return std::string ("{ \n  \"SID Sockets Configuration\" : { \n  \"SID Socket 1\" : \"") + on1
         + "\",\n  \"SID Socket 2\" : \"" + on2 + "\",\n  \"SID Detected Socket 1\" : \"" + chip1
         + "\",\n  \"SID Detected Socket 2\" : \"" + chip2
         + "\",\n  \"SID Socket 1 1K Ohm Resistor\" : \"On\"\n},\n  \"errors\" : [  ]\n}";
}

} // namespace

TEST_CASE ("SID mapping: two real chips at D400 and D420 (the usual C64U)")
{
    auto found = msid::parseSidMapping (addressing ("$D400", "$D420", "Unmapped", "Unmapped"), sockets ("Enabled", "Enabled"));
    CHECK (found == std::vector<FoundSid> { { 0xD400, { "socket 1 (6581)" } }, { 0xD420, { "socket 2 (6581)" } } });
    CHECK (msid::describeSids (found) == "$D400 socket 1 (6581), $D420 socket 2 (6581)");
}

TEST_CASE ("SID mapping: one chip, disabled sockets, UltiSIDs, shared addresses, nothing")
{
    // one socket fitted and mapped
    CHECK (msid::parseSidMapping (addressing ("$D400", "Unmapped", "Unmapped", "Unmapped"), sockets ("Enabled", "Enabled", "8580", "6581"))
           == std::vector<FoundSid> { { 0xD400, { "socket 1 (8580)" } } });
    // a disabled socket doesn't count, even when mapped
    CHECK (msid::parseSidMapping (addressing ("$D400", "$D420", "Unmapped", "Unmapped"), sockets ("Enabled", "Disabled"))
           == std::vector<FoundSid> { { 0xD400, { "socket 1 (6581)" } } });
    // UltiSIDs only, listed by address
    CHECK (msid::parseSidMapping (addressing ("Unmapped", "Unmapped", "$D500", "$D400"), sockets ("Enabled", "Enabled"))
           == std::vector<FoundSid> { { 0xD400, { "UltiSID 2" } }, { 0xD500, { "UltiSID 1" } } });
    // a real chip and an UltiSID at one address: one SID, played by both
    auto layered = msid::parseSidMapping (addressing ("$D400", "$D420", "$D400", "Unmapped"), sockets ("Enabled", "Enabled"));
    CHECK (layered == std::vector<FoundSid> { { 0xD400, { "socket 1 (6581)", "UltiSID 1" } }, { 0xD420, { "socket 2 (6581)" } } });
    CHECK (msid::describeSids (layered) == "$D400 socket 1 (6581) + UltiSID 1, $D420 socket 2 (6581)");
    // emulated only: empty sockets (still enabled and mapped) don't add SIDs nobody hears
    CHECK (msid::parseSidMapping (addressing ("$D400", "$D500", "$D420", "$D440"), sockets ("Enabled", "Enabled", "None", "None"))
           == std::vector<FoundSid> { { 0xD420, { "UltiSID 1" } }, { 0xD440, { "UltiSID 2" } } });
    // ... but a socket the C64U didn't recognise is still played when it is the only SID
    CHECK (msid::parseSidMapping (addressing ("$D400", "Unmapped", "Unmapped", "Unmapped"), sockets ("Enabled", "Enabled", "None", "None"))
           == std::vector<FoundSid> { { 0xD400, { "socket 1 (none detected)" } } });
    // nothing mapped
    CHECK (msid::parseSidMapping (addressing ("Unmapped", "Unmapped", "Unmapped", "Unmapped"), sockets ("Enabled", "Enabled")).empty());
}

TEST_CASE ("SID mapping: asked of a C64U over HTTP")
{
    FakeC64U fake;
    fake.configs["SID%20Addressing"] = addressing ("$D400", "Unmapped", "$D420", "Unmapped");
    fake.configs["SID%20Sockets%20Configuration"] = sockets ("Enabled", "Disabled");
    std::vector<FoundSid> found;
    std::string error;
    REQUIRE (msid::detectSids ("127.0.0.1", fake.port, "", found, error));
    CHECK (found == std::vector<FoundSid> { { 0xD400, { "socket 1 (6581)" } }, { 0xD420, { "UltiSID 1" } } });

    FakeC64U old;   // answers, but without the SID settings
    old.configs.clear();
    CHECK_FALSE (msid::detectSids ("127.0.0.1", old.port, "", found, error));
    CHECK (error == "this C64U doesn't report its SID mapping");

    FakeC64U locked (0, 403);
    CHECK_FALSE (msid::detectSids ("127.0.0.1", locked.port, "", found, error));
    CHECK (error == "the network password is wrong");

    CHECK_FALSE (msid::detectSids ("127.0.0.1", 1, "", found, error));   // nothing listening
    CHECK (error == "C64U not reachable");
}
