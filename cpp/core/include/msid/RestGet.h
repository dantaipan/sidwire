// Small blocking GETs against the C64U's REST API (no JUCE in the core): device info, configs.
#pragma once

#include <string>

namespace msid {

/// GET path from host:port, with X-Password when set, 2 s timeouts. Returns the HTTP status
/// (0 = no answer) and fills body.
int httpGet (const std::string& host, int port, const std::string& password, const std::string& path,
             std::string& body);

/// The string value of "key" in a flat JSON body ("" if absent). Enough for the C64U's replies.
std::string jsonString (const std::string& body, const std::string& key);

} // namespace msid
