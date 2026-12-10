// macOS Local Network privacy. An app the user hasn't allowed (or whose permission a macOS
// upgrade reset) gets "No route to host" for every address on the LAN, which looks exactly
// like a C64U that is switched off. This asks the system whether that is the reason, so Setup
// can say what to do instead.
#pragma once

#include <juce_core/juce_core.h>
#include <functional>

namespace localnet {

/// True when macOS refuses this app connections to host (on port) because of Local Network
/// privacy. False when it allows them, can't tell (before macOS 14), or not on macOS.
/// Takes up to about a second: call it off the message thread.
bool denied (const juce::String& host, int port = 80);

/// The app the user has to allow: SIDwire itself, or the DAW the plug-in runs in.
juce::String appName();

/// "macOS is blocking SIDwire from your local network" (in a DAW: "blocking Live (and SIDwire in it)")
juce::String headline();
/// "Turn SIDwire on in System Settings > Privacy & Security > Local Network."
juce::String whatToDo();
/// Both, as one message.
juce::String hint();

/// Opens System Settings at Privacy & Security (Local Network, where macOS supports the link).
void openSettings();

/// A LAN address to check when there is no C64U address yet: this Mac's subnet, ".1".
juce::String someLanAddress();

/// Tests: replaces the system check.
std::function<bool (const juce::String& host)>& deniedOverride();

} // namespace localnet
