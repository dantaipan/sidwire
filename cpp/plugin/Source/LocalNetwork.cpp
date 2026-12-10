#include "LocalNetwork.h"

#if JUCE_MAC
 #include <Network/Network.h>
 #include <dispatch/dispatch.h>
#endif

namespace localnet {

std::function<bool (const juce::String&)>& deniedOverride()
{
    static std::function<bool (const juce::String&)> f;
    return f;
}

bool denied (const juce::String& host, int port)
{
    if (deniedOverride())
        return deniedOverride() (host);
   #if JUCE_MAC
    if (host.isEmpty())
        return false;
    if (__builtin_available (macOS 14.0, *))
    {
        // Network.framework puts a connection the policy refuses into "waiting", with a path
        // that says why. Everything runs on q, so after 'answered' the handler never touches
        // the connection again (the connection keeps itself alive until it reports cancelled).
        auto endpoint = nw_endpoint_create_host (host.toRawUTF8(), juce::String (port).toRawUTF8());
        auto params = nw_parameters_create_secure_tcp (NW_PARAMETERS_DISABLE_PROTOCOL, NW_PARAMETERS_DEFAULT_CONFIGURATION);
        auto conn = nw_connection_create (endpoint, params);
        auto q = dispatch_queue_create ("sidwire.localnet", DISPATCH_QUEUE_SERIAL);
        auto done = dispatch_semaphore_create (0);
        __block bool answered = false, result = false;
        nw_connection_set_queue (conn, q);
        nw_connection_set_state_changed_handler (conn, ^(nw_connection_state_t state, nw_error_t) {
            if (answered)
                return;
            if (state == nw_connection_state_waiting || state == nw_connection_state_failed
                || state == nw_connection_state_ready)
            {
               #pragma clang diagnostic push
               #pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"   // checked just before
                if (nw_path_t path = nw_connection_copy_current_path (conn); path != nullptr)
                {
                    result = nw_path_get_unsatisfied_reason (path) == nw_path_unsatisfied_reason_local_network_denied;
                    nw_release (path);
                }
               #pragma clang diagnostic pop
                answered = true;
                dispatch_semaphore_signal (done);
            }
        });
        nw_connection_start (conn);
        dispatch_semaphore_wait (done, dispatch_time (DISPATCH_TIME_NOW, (int64_t) 1500 * (int64_t) NSEC_PER_MSEC));
        dispatch_sync (q, ^{
            answered = true;
            nw_connection_cancel (conn);
        });
        bool r = result;
        nw_release (conn);
        nw_release (params);
        nw_release (endpoint);
        dispatch_release (done);
        dispatch_release (q);
        return r;
    }
   #else
    juce::ignoreUnused (host, port);
   #endif
    return false;
}

juce::String appName()
{
    auto app = juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    auto name = app.getFileNameWithoutExtension();
    return name.isNotEmpty() ? name : juce::String ("SIDwire");
}

juce::String headline()
{
    auto app = appName();
    return "macOS is blocking " + app + (app != "SIDwire" ? " (and SIDwire in it)" : "") + " from your local network";
}

juce::String whatToDo()
{
    return "Turn " + appName() + " on in System Settings > Privacy & Security > Local Network.";
}

juce::String hint()
{
    return headline() + ". " + whatToDo();
}

void openSettings()
{
    juce::URL ("x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork").launchInDefaultBrowser();
}

juce::String someLanAddress()
{
    for (auto& a : juce::IPAddress::getAllAddresses (false))
    {
        auto s = a.toString();
        bool lan = s.startsWith ("10.") || s.startsWith ("192.168.")
                || (s.startsWith ("172.") && s.fromFirstOccurrenceOf ("172.", false, false).getIntValue() >= 16
                    && s.fromFirstOccurrenceOf ("172.", false, false).getIntValue() <= 31);
        if (lan)
            return s.upToLastOccurrenceOf (".", true, false) + "1";
    }
    return {};
}

} // namespace localnet
