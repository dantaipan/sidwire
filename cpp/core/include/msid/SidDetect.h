// SidDetect: which SIDs the C64U answers with, and where. Its "SID Addressing" and "SID Sockets
// Configuration" settings map the two sockets (real chips) and the two UltiSIDs (the FPGA's
// emulated SIDs) to addresses; several can share one address (they then play together).
// The same rules as bridge.py's detect_sids.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace msid {

struct FoundSid
{
    uint16_t base = 0;
    std::vector<std::string> sources;   // "socket 1 (6581)", "UltiSID 2"
    bool operator== (const FoundSid&) const = default;
};

/// From the two config replies: a socket counts when it is enabled and mapped, an UltiSID when
/// mapped; a socket that reports no chip ("None") only when nothing else is. Sorted by address;
/// sources at one address share one entry.
std::vector<FoundSid> parseSidMapping (const std::string& addressingBody, const std::string& socketsBody);

/// Asks the C64U (two GETs). False with error set when it can't be read; true otherwise, even
/// when nothing is mapped (out is then empty).
bool detectSids (const std::string& host, int port, const std::string& password,
                 std::vector<FoundSid>& out, std::string& error);

/// "$D400 socket 1 (6581), $D420 UltiSID 1"
std::string describeSids (const std::vector<FoundSid>&);

} // namespace msid
