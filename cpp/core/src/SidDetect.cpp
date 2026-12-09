#include "msid/SidDetect.h"
#include "msid/RestGet.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace msid {

namespace {

/// "$D420" -> 0xD420; 0 for "Unmapped" and anything else.
uint16_t addressOf (const std::string& v)
{
    if (v.size() < 2 || v[0] != '$')
        return 0;
    return (uint16_t) std::strtol (v.c_str() + 1, nullptr, 16);
}

} // namespace

std::vector<FoundSid> parseSidMapping (const std::string& addressing, const std::string& sockets)
{
    std::vector<FoundSid> found;
    auto add = [&] (uint16_t base, const std::string& source) {
        if (base == 0)
            return;
        auto it = std::find_if (found.begin(), found.end(), [base] (const FoundSid& f) { return f.base == base; });
        if (it == found.end())
            found.push_back ({ base, { source } });
        else
            it->sources.push_back (source);
    };
    // an empty socket reports "None": it counts only when nothing else is mapped (the C64U
    // sometimes misses a real chip, which is then still played when it is the only SID)
    std::vector<std::pair<uint16_t, std::string>> undetected;
    for (int n = 1; n <= 2; ++n)
    {
        auto num = std::to_string (n);
        if (jsonString (sockets, "SID Socket " + num) == "Enabled")
        {
            auto chip = jsonString (sockets, "SID Detected Socket " + num);
            auto base = addressOf (jsonString (addressing, "SID Socket " + num + " Address"));
            if (chip == "None")
                undetected.push_back ({ base, "socket " + num + " (none detected)" });
            else
                add (base, "socket " + num + " (" + (chip.empty() ? "?" : chip) + ")");
        }
        add (addressOf (jsonString (addressing, "UltiSID " + num + " Address")), "UltiSID " + num);
    }
    if (found.empty())
        for (auto& [base, source] : undetected)
            add (base, source);
    std::sort (found.begin(), found.end(), [] (const FoundSid& a, const FoundSid& b) { return a.base < b.base; });
    return found;
}

bool detectSids (const std::string& host, int port, const std::string& password,
                 std::vector<FoundSid>& out, std::string& error)
{
    std::string addressing, sockets;
    const std::pair<const char*, std::string*> gets[] { { "/v1/configs/SID%20Addressing", &addressing },
                                                        { "/v1/configs/SID%20Sockets%20Configuration", &sockets } };
    for (auto [path, body] : gets)
    {
        int status = httpGet (host, port, password, path, *body);
        if (status == 0)
        {
            error = "C64U not reachable";
            return false;
        }
        if (status == 403)
        {
            error = "the network password is wrong";
            return false;
        }
        if (status != 200)
        {
            error = "C64U answered HTTP " + std::to_string (status);
            return false;
        }
    }
    if (addressing.find ("\"SID Socket 1 Address\"") == std::string::npos)
    {
        error = "this C64U doesn't report its SID mapping";
        return false;
    }
    out = parseSidMapping (addressing, sockets);
    return true;
}

std::string describeSids (const std::vector<FoundSid>& sids)
{
    std::string s;
    for (auto& f : sids)
    {
        char addr[8];
        std::snprintf (addr, sizeof addr, "$%04X", f.base);
        s += (s.empty() ? "" : ", ") + std::string (addr);
        for (size_t i = 0; i < f.sources.size(); ++i)
            s += (i == 0 ? " " : " + ") + f.sources[i];
    }
    return s;
}

} // namespace msid
