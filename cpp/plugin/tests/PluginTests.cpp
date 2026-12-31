// SIDwire plugin, headless: the real processor against a fake C64U on localhost.
// Checks host-parameter -> SID, MIDI -> SID, MIDI -> parameter write-back, programs,
// the shared instance lock and state round trips.
#include "FakeC64U.h"
#include "LocalNetwork.h"
#include "SetupPage.h"
#include "Migration.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "SidRestore.h"

#include <catch2/catch_session.hpp>
#include <numeric>
#include <set>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using msid::test::FakeC64U;
using Catch::Matchers::ContainsSubstring;

namespace {

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

/// Pump messages until cond() or timeout.
template <typename F>
bool waitFor (F cond, int timeoutMs = 3000)
{
    for (int t = 0; t < timeoutMs; t += 10)
    {
        if (cond())
            return true;
        pump (10);
    }
    return cond();
}

int cutoffAt (FakeC64U& f, int base = 0xD400) { return (f.at (base + 0x15) & 7) | (f.at (base + 0x16) << 3); }

struct Rig
{
    FakeC64U fake;
    SidBridgeProcessor proc;

    /// controlsPort "-" = none, so a test never opens a real controller's port.
    explicit Rig (const juce::String& layout = "poly", const juce::String& profile = "generic",
                  const juce::String& presetsFile = {}, const juce::String& controlsPort = "-")
    {
        BridgeSettings s;
        s.host = "127.0.0.1:" + juce::String (fake.port);
        s.transport = "http";   // the fake only speaks HTTP
        s.layout = layout;
        s.profile = profile;
        s.presetsFile = presetsFile;
        s.encoderPort = controlsPort;
        proc.bridge().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
        REQUIRE (waitFor ([&] { return fake.at (0xD418) == 0x1F && fake.at (0xD438) == 0x1F; }));
    }

    void midi (const juce::MidiMessage& m)
    {
        juce::AudioBuffer<float> buf (2, 64);
        juce::MidiBuffer mb;
        mb.addEvent (m, 0);
        proc.processBlock (buf, mb);
        CHECK (buf.getMagnitude (0, 64) == 0.0f);   // the plugin itself is silent
    }

    float plain (const char* id)
    {
        auto* p = proc.apvts.getParameter (id);
        return p->convertFrom0to1 (p->getValue());
    }
    void setPlain (const char* id, float v)
    {
        auto* p = proc.apvts.getParameter (id);
        p->setValueNotifyingHost (p->convertTo0to1 (v));
    }
};

/// A component anywhere in the window by its component ID.
juce::Component* findById (juce::Component& root, const juce::String& id)
{
    if (root.getComponentID() == id)
        return &root;
    for (auto* c : root.getChildren())
        if (auto* f = findById (*c, id))
            return f;
    return nullptr;
}

/// A temporary user profiles folder for one test.
struct UserProfiles
{
    juce::File dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                         .getChildFile ("msid-profiles-" + juce::String (juce::Random::getSystemRandom().nextInt64()));
    UserProfiles() { dir.createDirectory(); Profiles::setUserDirForTests (dir); }
    ~UserProfiles() { Profiles::setUserDirForTests ({}); dir.deleteRecursively(); }
    void write (const juce::String& file, const juce::String& text) { dir.getChildFile (file).replaceWithText (text); }
};

} // namespace

TEST_CASE ("plugin connects and writes the init patch to both SIDs", "[plugin]")
{
    Rig r;
    CHECK (r.fake.at (0xD404) == 0x40);       // pulse, gate off
    CHECK (cutoffAt (r.fake) == 2047);
    CHECK (waitFor ([&] { return r.proc.bridge().status().voices.size() == 6; }));
}

TEST_CASE ("host parameter moves reach the SID", "[plugin]")
{
    Rig r;
    r.setPlain ("cutoff", 100.0f);
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 100 && cutoffAt (r.fake, 0xD420) == 100; }));
    r.setPlain ("waveform", 1.0f);            // saw
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x20; }));
    r.setPlain ("filter_mode", 0.0f);         // off -> voices un-routed
    CHECK (waitFor ([&] { return (r.fake.at (0xD417) & 7) == 0 && (r.fake.at (0xD418) & 0x70) == 0; }));
}

TEST_CASE ("velocity parameters: sustain by default, volume, amount", "[plugin]")
{
    Rig r;
    CHECK (r.plain ("velocity") == 1.0f);           // sustain
    CHECK (r.plain ("velocity_amount") == 100.0f);
    r.midi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 64));
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x41 && r.fake.at (0xD406) == 0x54; }));   // sustain 10*64/127 -> 5
    r.setPlain ("velocity", 2.0f);                  // volume: sustain back to the patch's
    CHECK (waitFor ([&] { return r.fake.at (0xD406) == 0xA4; }));
    r.midi (juce::MidiMessage::noteOff (1, 60));    // volume is set by a note played from silence
    r.midi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 32));
    CHECK (waitFor ([&] { return (r.fake.at (0xD418) & 0x0F) == 4 && (r.fake.at (0xD438) & 0x0F) == 4; }));   // 15*32/127
    CHECK (r.fake.at (0xD40D) == 0xA4);
    pump (100);                                     // past the chord window
    r.midi (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 127));   // over a held note: no change
    pump (100);
    CHECK ((r.fake.at (0xD418) & 0x0F) == 4);
    r.setPlain ("velocity_amount", 0.0f);           // amount 0: every note at full level
    CHECK (waitFor ([&] { return (r.fake.at (0xD418) & 0x0F) == 15; }));
    r.midi (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 1));
    pump (100);
    CHECK ((r.fake.at (0xD418) & 0x0F) == 15);
}

TEST_CASE ("pad on channel 10 steps the filter mode and shows it in the parameter", "[plugin]")
{
    Rig r ("poly", "oxygen-49-mkv");
    auto modeIs = [&] (const char* m) {
        auto want = std::find (msid::filterModeNames().begin(), msid::filterModeNames().end(), m) - msid::filterModeNames().begin();
        return std::lround (r.plain ("filter_mode")) == want;
    };
    REQUIRE (modeIs ("lp"));
    r.midi (juce::MidiMessage::noteOn (10, 40, (juce::uint8) 100));
    CHECK (waitFor ([&] { return (r.fake.at (0xD418) & 0x70) == 0x20 && (r.fake.at (0xD438) & 0x70) == 0x20; }));   // BP
    CHECK (waitFor ([&] { return modeIs ("bp"); }));
    r.midi (juce::MidiMessage::noteOff (10, 40));
    r.midi (juce::MidiMessage::noteOn (10, 40, (juce::uint8) 100));
    CHECK (waitFor ([&] { return (r.fake.at (0xD418) & 0x70) == 0x40 && modeIs ("hp"); }));
    pump (100);
    CHECK ((r.fake.at (0xD404) & 1) == 0);    // pads never gate a voice
}

TEST_CASE ("MIDI notes, CCs and bend play the SID; CCs write back to parameters", "[plugin]")
{
    Rig r;
    r.midi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x41; }));
    CHECK ((r.fake.at (0xD400) | r.fake.at (0xD401) << 8) == msid::noteToSid (60));
    r.midi (juce::MidiMessage::controllerEvent (1, 74, 0));
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 0; }));
    CHECK (waitFor ([&] { return r.plain ("cutoff") == 0.0f; }));      // write-back to the host
    pump (200);
    CHECK (cutoffAt (r.fake) == 0);                                    // ...and no echo fight
    r.midi (juce::MidiMessage::pitchWheel (1, 16383));
    CHECK (waitFor ([&] { return (r.fake.at (0xD400) | r.fake.at (0xD401) << 8) == msid::noteToSid (60, 2.0); }));
    r.midi (juce::MidiMessage::noteOff (1, 60));
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x40; }));
}

TEST_CASE ("a fast CC sweep is not dragged back by parameter write-backs", "[plugin]")
{
    Rig r;
    for (int v = 127; v >= 0; --v)
    {
        r.midi (juce::MidiMessage::controllerEvent (1, 74, v));
        pump (2);   // let write-backs land mid-sweep, like a real host would
    }
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 0 && r.plain ("cutoff") == 0.0f; }));
    pump (300);
    CHECK (cutoffAt (r.fake) == 0);
}

TEST_CASE ("host programs select presets and update parameters", "[plugin]")
{
    Rig r;
    REQUIRE (r.proc.getNumPrograms() >= 8);
    CHECK (r.proc.getProgramName (1) == "Saw Bass");
    r.proc.setCurrentProgram (1);
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x20 && cutoffAt (r.fake) == 600; }));
    CHECK (waitFor ([&] { return r.plain ("cutoff") == 600.0f && r.plain ("waveform") == 1.0f; }));
    CHECK (waitFor ([&] { return r.proc.bridge().status().presetName == "Saw Bass"; }));
    r.midi (juce::MidiMessage::programChange (1, 7));   // Organ via MIDI
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x50; }));
}

TEST_CASE ("split layout routes channels to SIDs", "[plugin]")
{
    Rig r ("split");
    r.midi (juce::MidiMessage::noteOn (2, 64, (juce::uint8) 100));
    CHECK (waitFor ([&] { return r.fake.at (0xD424) == 0x41; }));
    CHECK (r.fake.at (0xD404) == 0x40);
}

TEST_CASE ("a second bridge on the same C64U is locked out", "[plugin]")
{
    Rig r;
    SidBridgeProcessor second;
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (r.fake.port);
    s.transport = "http";
    second.bridge().setSettings (s);
    CHECK (waitFor ([&] { return second.bridge().status().state == BridgeStatus::State::lockedOut; }));
    CHECK_THAT (second.bridge().status().message.toStdString(), ContainsSubstring ("Another bridge"));
}

TEST_CASE ("state round trip keeps settings and parameters", "[plugin]")
{
    juce::MemoryBlock blob;
    {
        Rig r;
        r.setPlain ("resonance", 9.0f);
        auto s = r.proc.bridge().getSettings();
        s.notePort = "Some Port";
        r.proc.bridge().setSettings (s);
        r.proc.getStateInformation (blob);
    }
    SidBridgeProcessor p;
    p.setStateInformation (blob.getData(), (int) blob.getSize());
    auto s = p.bridge().getSettings();
    CHECK (s.host.startsWith ("127.0.0.1:"));
    CHECK (s.notePort == "Some Port");
    auto* res = p.apvts.getParameter ("resonance");
    CHECK (res->convertFrom0to1 (res->getValue()) == 9.0f);
}

TEST_CASE ("unreachable C64U shows retrying, not a hang", "[plugin]")
{
    SidBridgeProcessor p;
    BridgeSettings s;
    s.host = "127.0.0.1:1";   // refused
    p.bridge().setSettings (s);
    CHECK (waitFor ([&] { return p.bridge().status().state == BridgeStatus::State::retrying; }, 5000));
    juce::AudioBuffer<float> buf (2, 64);
    juce::MidiBuffer mb;
    mb.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    p.processBlock (buf, mb);   // must not block
}

// Not run by default: renders the editor to MSID_SNAPSHOT (PNG), connected to a fake C64U
// with a chord held, for docs.   sidbridge-tests "[.snapshot]"
TEST_CASE ("DMA is the default and falls back to HTTP when the service is off", "[plugin]")
{
    FakeC64U fake;   // HTTP only: its port doesn't speak the DMA protocol
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    CHECK (s.transport == "dma");
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 5000));
    CHECK_THAT (proc.bridge().status().message.toStdString(), ContainsSubstring ("via HTTP (DMA service not reachable)"));
    CHECK (waitFor ([&] { return fake.at (0xD418) == 0x1F; }));
}

TEST_CASE ("setup: more settings opens by itself when a USBSID-Pico is attached", "[plugin]")
{
    const auto real = SetupPage::usbsidAttached;
    for (bool attached : { false, true })
    {
        SetupPage::usbsidAttached = [attached] { return attached; };
        SidBridgeProcessor proc;
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        auto* via = findById (*ed, "via");
        REQUIRE (via != nullptr);
        pump (500);
        CHECK (via->isVisible() == attached);
    }
    SetupPage::usbsidAttached = real;
}

TEST_CASE ("setup: USB mode has no Find, and the board serials do not take over the C64U address", "[plugin]")
{
    const auto real = SetupPage::usbsidAttached;
    SetupPage::usbsidAttached = [] { return false; };
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "192.168.1.64";
    s.transport = "usbsid";
    s.enabled = false;
    proc.bridge().setSettings (s);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* find = findById (*ed, "find");
    auto* host = dynamic_cast<juce::TextEditor*> (findById (*ed, "host"));
    REQUIRE (find != nullptr);
    REQUIRE (host != nullptr);
    dynamic_cast<SidBridgeEditor*> (ed.get())->showTab (SidBridgeEditor::Tab::setup);
    pump (500);
    CHECK_FALSE (find->isVisible());
    CHECK (host->getText().isEmpty());
    s.transport = "http";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return find->isVisible(); }));
    CHECK (host->getText() == "192.168.1.64");
    SetupPage::usbsidAttached = real;
}

TEST_CASE ("settings: transport midi and midiOutPort round trip and take part in ==", "[plugin]")
{
    BridgeSettings s;
    CHECK (s.midiOutPort.isEmpty());
    s.transport = "midi";
    s.midiOutPort = "USBSID-Pico MIDI 1";
    const auto back = BridgeSettings::fromValueTree (s.toValueTree());
    CHECK (back.transport == "midi");
    CHECK (back.midiOutPort == "USBSID-Pico MIDI 1");
    CHECK (back == s);
    auto other = back;
    other.midiOutPort = "Other port";
    CHECK_FALSE (other == back);
    CHECK (BridgeSettings::fromValueTree (juce::ValueTree()).midiOutPort.isEmpty());
}

TEST_CASE ("settings: arpBy and bendBy default to sidwire, round trip and take part in ==", "[plugin]")
{
    BridgeSettings s;
    CHECK (s.arpBy == "sidwire");
    CHECK (s.bendBy == "sidwire");
    s.arpBy = "board";
    s.bendBy = "board";
    const auto back = BridgeSettings::fromValueTree (s.toValueTree());
    CHECK (back.arpBy == "board");
    CHECK (back.bendBy == "board");
    CHECK (back == s);
    auto other = back;
    other.arpBy = "sidwire";
    CHECK_FALSE (other == back);
    other = back;
    other.bendBy = "sidwire";
    CHECK_FALSE (other == back);
    const auto old = BridgeSettings::fromValueTree (juce::ValueTree ("Bridge"));   // saved before the switches existed
    CHECK (old.arpBy == "sidwire");
    CHECK (old.bendBy == "sidwire");
}

// The live port path (open, CC map read, notes out) needs a real or virtual MIDI device: not covered here.
TEST_CASE ("midi transport: no port chosen, or a port that does not exist, does not connect", "[plugin]")
{
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.transport = "midi";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return proc.bridge().status().message == "Choose a MIDI output port"; }, 5000));
    s.midiOutPort = "SIDwire test port that does not exist";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return proc.bridge().status().message.startsWith ("MIDI: no MIDI output named"); }, 5000));
    CHECK (proc.bridge().status().state == BridgeStatus::State::idle);
}

TEST_CASE ("setup: MIDI mode shows the port box instead of the address and Find", "[plugin]")
{
    const auto real = SetupPage::usbsidAttached;
    SetupPage::usbsidAttached = [] { return false; };
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "192.168.1.64";
    s.transport = "midi";
    s.enabled = false;
    proc.bridge().setSettings (s);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* find = findById (*ed, "find");
    auto* host = findById (*ed, "host");
    auto* midiOut = findById (*ed, "midiOut");
    REQUIRE (find != nullptr);
    REQUIRE (host != nullptr);
    REQUIRE (midiOut != nullptr);
    dynamic_cast<SidBridgeEditor*> (ed.get())->showTab (SidBridgeEditor::Tab::setup);
    pump (500);
    CHECK (midiOut->isVisible());
    CHECK_FALSE (host->isVisible());
    CHECK_FALSE (find->isVisible());
    s.transport = "http";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return find->isVisible() && host->isVisible() && ! midiOut->isVisible(); }));
    SetupPage::usbsidAttached = real;
}

TEST_CASE ("setup: the Arpeggio and Pitch bend switches show in MIDI mode only", "[plugin]")
{
    const auto real = SetupPage::usbsidAttached;
    SetupPage::usbsidAttached = [] { return false; };
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "192.168.1.64";
    s.transport = "midi";
    s.enabled = false;
    proc.bridge().setSettings (s);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* more = dynamic_cast<juce::Button*> (findById (*ed, "more"));
    auto* arp = findById (*ed, "arpBy");
    auto* bend = findById (*ed, "bendBy");
    REQUIRE (more != nullptr);
    REQUIRE (arp != nullptr);
    REQUIRE (bend != nullptr);
    dynamic_cast<SidBridgeEditor*> (ed.get())->showTab (SidBridgeEditor::Tab::setup);
    pump (500);
    more->triggerClick();   // under More settings
    CHECK (waitFor ([&] { return arp->isVisible() && bend->isVisible(); }));
    s.transport = "http";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return ! arp->isVisible() && ! bend->isVisible(); }));
    s.transport = "midi";
    s.arpBy = "board";
    s.bendBy = "board";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return arp->isVisible() && bend->isVisible(); }));
    SetupPage::usbsidAttached = real;
}

TEST_CASE ("setup: the knobs switch offers every SID", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.bases = "D400,D420,D440,D460";
    s.encoderPort = "-";
    proc.bridge().setSettings (s);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* many = dynamic_cast<juce::ComboBox*> (findById (*ed, "targetMany"));
    REQUIRE (many != nullptr);
    dynamic_cast<SidBridgeEditor*> (ed.get())->showTab (SidBridgeEditor::Tab::setup);   // only the shown tab refreshes
    CHECK (waitFor ([&] { return many->getNumItems() == 5 && many->isVisible(); }, 4000));   // All + 4 SIDs
}

TEST_CASE ("editor lists MIDI inputs, including ones that appear after it opened", "[plugin]")
{
    SidBridgeProcessor proc;
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* box = dynamic_cast<juce::ComboBox*> (findById (*ed, "notePort"));
    REQUIRE (box != nullptr);
    auto lists = [box] (const juce::String& name) {
        for (int i = 0; i < box->getNumItems(); ++i)
            if (box->getItemText (i) == name)
                return true;
        return false;
    };
    for (auto& d : juce::MidiInput::getAvailableDevices())   // everything present now is listed
        CHECK (lists (d.name));
   #if JUCE_WINDOWS
    SKIP ("Windows has no virtual MIDI ports to test with");
   #endif
    auto port = juce::MidiOutput::createNewDevice ("MSID Editor Port Test");   // a new MIDI source
    if (port == nullptr)
        SKIP ("this machine cannot create virtual MIDI ports");
    CHECK (waitFor ([&] { return lists ("MSID Editor Port Test"); }, 4000));
}

// The C64U's audio stream: a 1 kHz sine at 47983 Hz, 192 frames per packet, real-time paced.
struct FakeAudioStream
{
    explicit FakeAudioStream (int udpPort)
        : sender ([this, udpPort] {
              auto sock = msid::net::open (SOCK_DGRAM);
              sockaddr_in to {};
              msid::net::resolve ("127.0.0.1", udpPort, to);
              uint16_t seq = 0;
              long long frame = 0;
              auto t0 = std::chrono::steady_clock::now();
              while (sending)
              {
                  uint8_t pkt[2 + 192 * 4];
                  pkt[0] = (uint8_t) (seq & 0xFF); pkt[1] = (uint8_t) (seq >> 8); ++seq;
                  for (int i = 0; i < 192; ++i, ++frame)
                  {
                      auto v = (int16_t) (16000 * std::sin (2 * juce::MathConstants<double>::pi * 1000.0 * (double) frame / 47983.0));
                      for (int c = 0; c < 2; ++c) { pkt[2 + i * 4 + c * 2] = (uint8_t) (v & 0xFF); pkt[3 + i * 4 + c * 2] = (uint8_t) ((uint16_t) v >> 8); }
                  }
                  msid::net::sendTo (sock, pkt, sizeof pkt, to);
                  std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) frame * 1e6 / 47983.0)));
              }
              msid::net::close (sock);
          })
    {
    }
    ~FakeAudioStream() { stop(); }
    void stop()
    {
        sending = false;
        if (sender.joinable())
            sender.join();
    }
    std::atomic<bool> sending { true };
    std::thread sender;
};

/// The UDP port the plugin asked the fake C64U to stream to (0 until it has).
static int streamPortRequested (FakeC64U& fake)
{
    std::lock_guard g (fake.m);
    int port = 0;
    for (auto& r : fake.requests)
        if (auto q = r.find ("audio:start?ip=127.0.0.1:"); q != std::string::npos)
            port = std::stoi (r.substr (q + 25));
    return port;
}

TEST_CASE ("C64 audio: the C64U's stream plays out of the plugin", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    const double hostRate = 48000.0;
    const int block = 480;
    proc.prepareToPlay (hostRate, block);
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.hearC64 = true;
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));

    int udpPort = 0;   // from the request the plugin sent to the "C64U"
    REQUIRE (waitFor ([&] { return (udpPort = streamPortRequested (fake)) > 0; }));

    FakeAudioStream stream (udpPort);

    // the "audio device": process blocks in real time, keep the last second
    std::vector<float> outL;
    auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < (int) (2.5 * hostRate / block); ++b)
    {
        juce::AudioBuffer<float> buf (2, block);
        juce::MidiBuffer mb;
        proc.processBlock (buf, mb);
        if (b * block > 1.5 * hostRate)
            outL.insert (outL.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
        std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((b + 1) * block * 1e6 / hostRate)));
        if (b % 20 == 0)
            pump (1);
    }
    stream.stop();

    double rms = 0;
    int crossings = 0;
    for (size_t i = 1; i < outL.size(); ++i)
    {
        rms += outL[i] * outL[i];
        if (outL[i - 1] < 0 && outL[i] >= 0)
            ++crossings;
    }
    rms = std::sqrt (rms / (double) outL.size());
    double freq = crossings / ((double) outL.size() / hostRate);
    INFO ("rms " << rms << " freq " << freq << " underruns " << proc.bridge().audioStream().stats().underruns);
    CHECK (rms > 0.3);                          // 16000/32768 sine: 0.345
    CHECK (std::abs (freq - 1000.0) < 10.0);    // resampled to the host rate at the right pitch
    CHECK (proc.bridge().audioStream().stats().lost == 0);
    CHECK (waitFor ([&] { return ! proc.bridge().status().audio.contains ("ms buffer"); }));   // stream stopped: no longer "receiving"

    // stream gone -> silence (no stale loop)
    for (int b = 0; b < 30; ++b)
    {
        juce::AudioBuffer<float> buf (2, block);
        juce::MidiBuffer mb;
        proc.processBlock (buf, mb);
        if (b > 10)
            CHECK (buf.getMagnitude (0, block) == 0.0f);
    }

    s.hearC64 = false;   // switching it off tells the C64U to stop streaming
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] {
        std::lock_guard g (fake.m);
        for (auto& r : fake.requests)
            if (r.find ("audio:stop") != std::string::npos)
                return true;
        return false;
    }));
}

// The app starting with "Stream C64U audio" already on: it connects (and the stream arrives)
// before the audio device starts, which may also prepare more than once.
TEST_CASE ("C64 audio: plays when on at launch before the audio device starts", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.hearC64 = true;
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
    int udpPort = 0;
    REQUIRE (waitFor ([&] { return (udpPort = streamPortRequested (fake)) > 0; }));
    FakeAudioStream stream (udpPort);
    pump (1200);   // packets pile up with nothing reading them

    const double hostRate = 48000.0;
    const int block = 512;
    proc.prepareToPlay (hostRate, block);
    proc.prepareToPlay (hostRate, block);
    std::vector<float> outL;
    auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < (int) (2.0 * hostRate / block); ++b)
    {
        juce::AudioBuffer<float> buf (2, block);
        juce::MidiBuffer mb;
        proc.processBlock (buf, mb);
        if (b * block > 1.0 * hostRate)
            outL.insert (outL.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
        std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((b + 1) * block * 1e6 / hostRate)));
        if (b % 20 == 0)
            pump (1);
    }
    stream.stop();
    double rms = 0;
    for (auto v : outL) rms += v * v;
    rms = std::sqrt (rms / (double) outL.size());
    auto st = proc.bridge().audioStream().stats();
    INFO ("rms " << rms << " packets " << st.packets << " underruns " << st.underruns << " buffer " << st.bufferMs);
    CHECK (rms > 0.3);
}

// macOS can refuse a just-launched app's first local-network connections for a moment: a stream
// that would not start is tried again, rather than staying off until the switch is toggled.
TEST_CASE ("C64 audio: a stream that will not start is retried", "[plugin]")
{
    FakeC64U fake;
    fake.refuseAudioStarts = 2;
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.hearC64 = true;
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
    CHECK (waitFor ([&] { return proc.bridge().status().audio.contains ("not started"); }));
    CHECK (waitFor ([&] { return proc.bridge().audioStream().isActive(); }, 8000));   // 1 s, then 2 s
    int starts = 0;
    {
        std::lock_guard g (fake.m);
        for (auto& r : fake.requests)
            starts += r.find ("audio:start") != std::string::npos;
    }
    CHECK (starts == 3);
}

// Not run by default: the real C64U (MSID_HW_HOST) through the plugin with "C64 audio" on.
// Plays A4 / C5 and checks the plugin's own output: pitch, dropouts, buffer level.
TEST_CASE ("hardware: C64 audio through the plugin", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    SidBridgeProcessor proc;
    const double hostRate = 48000.0;
    const int block = 512;
    proc.prepareToPlay (hostRate, block);
    BridgeSettings s;
    s.host = hwHost;
    s.hearC64 = true;
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));

    auto t0 = std::chrono::steady_clock::now();
    std::vector<float> outL;
    std::vector<std::pair<int, int>> notes { { 69, 440 }, { 72, 523 } };   // MIDI note, Hz
    std::vector<double> measured;
    int b = 0;
    auto runFor = [&] (double seconds, bool keep) {
        int n = (int) (seconds * hostRate / block);
        for (int i = 0; i < n; ++i, ++b)
        {
            juce::AudioBuffer<float> buf (2, block);
            juce::MidiBuffer mb;
            proc.processBlock (buf, mb);
            if (keep)
                outL.insert (outL.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
            std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / hostRate)));
            if (i % 20 == 0)
                pump (1);
        }
    };
    runFor (1.5, false);   // stream starts, buffer primes
    for (auto [note, hz] : notes)
    {
        juce::MidiBuffer mb;
        mb.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
        juce::AudioBuffer<float> buf (2, block);
        proc.processBlock (buf, mb);
        ++b;
        runFor (0.5, false);
        outL.clear();
        runFor (1.0, true);
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, note), 0);
        proc.processBlock (buf, off);
        ++b;
        // fundamental by autocorrelation over 300-700 Hz
        double best = 0; int bestLag = 0;
        for (int lag = (int) (hostRate / 700); lag <= (int) (hostRate / 300); ++lag)
        {
            double acc = 0;
            for (size_t i = 0; i + (size_t) lag < outL.size(); i += 2)
                acc += outL[i] * outL[i + (size_t) lag];
            if (acc > best) { best = acc; bestLag = lag; }
        }
        double rms = 0;
        for (auto v : outL) rms += v * v;
        rms = std::sqrt (rms / (double) outL.size());
        double f = bestLag ? hostRate / bestLag : 0;
        measured.push_back (f);
        std::printf ("note %d: plugin output %.1f Hz (expect ~%d), rms %.3f\n", note, f, hz, rms);
        CHECK (rms > 0.01);
        CHECK (std::abs (f - hz) / hz < 0.02);
        runFor (0.6, false);
    }
    runFor (6.0, false);   // a longer stretch to watch for dropouts
    auto st = proc.bridge().audioStream().stats();
    std::printf ("stream: %llu packets, %llu lost, %llu underruns, buffer %.1f ms, ratio %.5f; status: %s\n",
                 (unsigned long long) st.packets, (unsigned long long) st.lost, (unsigned long long) st.underruns,
                 st.bufferMs, st.ratio, proc.bridge().status().message.toRawUTF8());
    std::printf ("%s\n", proc.bridge().status().audio.toRawUTF8());
    std::printf ("SIDs: %s\n", proc.bridge().status().sids.toRawUTF8());
    CHECK (st.underruns <= 1);   // the first prime may count one
}

// Not run by default: how long Stream C64U audio takes on a real audio device. It opens the
// device the way the standalone app does (MSID_HW_AUDIO unset: no saved setup, JUCE's default;
// "first run": then the app's first-run pick),
// or a given type (MSID_HW_AUDIO="Windows Audio (Low Latency Mode)", "ASIO", ...), device
// (MSID_HW_AUDIO_DEVICE) and buffer (MSID_HW_AUDIO_BUFFER), then plays notes on the real C64U
// (MSID_HW_HOST). An outside recording of the C64U's analog out next to the interface's
// loopback of what this plays gives the delay; the test prints what the device reports.
TEST_CASE ("hardware: Stream C64U audio's delay on a real audio device", "[.hardware]")
{
    auto env = [] (const char* n) { return juce::SystemStats::getEnvironmentVariable (n, {}); };
    auto hwHost = env ("MSID_HW_HOST");
    REQUIRE (hwHost.isNotEmpty());

    juce::AudioDeviceManager dm;
    juce::String err;
    if (auto type = env ("MSID_HW_AUDIO"); type.isEmpty() || type == "first run")
    {
        err = dm.initialise (0, 2, nullptr, true);   // StandalonePluginHolder with no saved state
        if (type == "first run")   // and then what the app's first run does on Windows
            std::printf ("first run: %s\n", audioout::pickAsio (dm) ? "switched to ASIO" : "stays");
    }
    else
    {
        juce::String device = env ("MSID_HW_AUDIO_DEVICE");
        for (auto* t : dm.getAvailableDeviceTypes())
            if (t->getTypeName() == type && device.isEmpty())
            {
                t->scanForDevices();
                device = t->getDeviceNames (false)[juce::jmax (0, t->getDefaultDeviceIndex (false))];
            }
        juce::XmlElement saved ("DEVICESETUP");   // as the app saves a chosen setup
        saved.setAttribute ("deviceType", type);
        saved.setAttribute ("audioOutputDeviceName", device);
        saved.setAttribute ("audioInputDeviceName", "");
        saved.setAttribute ("audioDeviceRate", 48000.0);
        if (auto b = env ("MSID_HW_AUDIO_BUFFER").getIntValue(); b > 0)
            saved.setAttribute ("audioDeviceBufferSize", b);
        err = dm.initialise (0, 2, &saved, false);
    }
    for (auto* t : dm.getAvailableDeviceTypes())
        std::printf ("device type available: %s\n", t->getTypeName().toRawUTF8());
    REQUIRE (err.isEmpty());
    auto* dev = dm.getCurrentAudioDevice();
    REQUIRE (dev != nullptr);
    std::printf ("device: %s / %s, %.0f Hz, %d samples (%.1f ms), reported output latency %d samples (%.1f ms)\n",
                 dm.getCurrentAudioDeviceType().toRawUTF8(), dev->getName().toRawUTF8(),
                 dev->getCurrentSampleRate(), dev->getCurrentBufferSizeSamples(),
                 1000.0 * dev->getCurrentBufferSizeSamples() / dev->getCurrentSampleRate(),
                 dev->getOutputLatencyInSamples(), 1000.0 * dev->getOutputLatencyInSamples() / dev->getCurrentSampleRate());
    {
        juce::String sizes;
        for (auto b : dev->getAvailableBufferSizes())
            sizes << b << " ";
        std::printf ("buffer sizes offered: %s(default %d)\n", sizes.toRawUTF8(), dev->getDefaultBufferSize());
    }

    SidBridgeProcessor proc;
    juce::AudioProcessorPlayer player;
    player.setProcessor (&proc);
    dm.addAudioCallback (&player);
    BridgeSettings s;
    s.host = hwHost;
    s.hearC64 = true;
    s.encoderPort = "-";
    s.notePort = "-";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
    pump (2500);   // the stream starts and its buffer settles

    const int notes = env ("MSID_HW_NOTES").getIntValue() > 0 ? env ("MSID_HW_NOTES").getIntValue() : 30;
    for (int i = 0; i < notes; ++i)
    {
        int note = 57 + (i * 5) % 17;
        proc.bridge().pushUiMidi (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100));
        pump (250);
        proc.bridge().pushUiMidi (juce::MidiMessage::noteOff (1, note));
        pump (350);
    }
    pump (500);
    auto st = proc.bridge().audioStream().stats();
    std::printf ("stream: %llu packets, %llu lost, %llu underruns, buffer %.1f ms, ratio %.5f\n",
                 (unsigned long long) st.packets, (unsigned long long) st.lost, (unsigned long long) st.underruns,
                 st.bufferMs, st.ratio);
    dm.removeAudioCallback (&player);
    player.setProcessor (nullptr);
    CHECK (st.packets > 0);
}

namespace {

/// An audio output that opens (or refuses, like an ASIO driver whose hardware isn't there)
/// without any hardware: no callbacks run.
struct FakeOutput final : juce::AudioIODevice
{
    FakeOutput (const juce::String& deviceName, const juce::String& type, bool canOpen, std::vector<int>& openedBuffers)
        : AudioIODevice (deviceName, type), opens (canOpen), buffers (openedBuffers) {}
    juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 128, 256, 480 }; }
    int getDefaultBufferSize() override { return 480; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger& outs, double, int buffer) override
    {
        if (! opens)
            return "no hardware";
        isOpen_ = true;
        size = buffer > 0 ? buffer : getDefaultBufferSize();
        buffers.push_back (size);
        active = outs;
        return {};
    }
    void close() override { isOpen_ = false; }
    bool isOpen() override { return isOpen_; }
    void start (juce::AudioIODeviceCallback* cb) override { if (cb != nullptr) cb->audioDeviceAboutToStart (this); playing = true; }
    void stop() override { playing = false; }
    bool isPlaying() override { return playing; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return size; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { return active; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return size; }
    int getInputLatencyInSamples() override { return 0; }

    bool opens, isOpen_ = false, playing = false;
    int size = 0;
    juce::BigInteger active;
    std::vector<int>& buffers;
};

/// A device type with fixed outputs; `broken` ones fail to open.
struct FakeType final : juce::AudioIODeviceType
{
    FakeType (const juce::String& name, juce::StringArray outs, juce::StringArray failing, std::vector<int>& openedBuffers)
        : AudioIODeviceType (name), outputs (std::move (outs)), broken (std::move (failing)), buffers (openedBuffers) {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool wantInputs) const override { return wantInputs ? juce::StringArray() : outputs; }
    int getDefaultDeviceIndex (bool) const override { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override { return asInput || d == nullptr ? -1 : outputs.indexOf (d->getName()); }
    bool hasSeparateInputsAndOutputs() const override { return getTypeName() != "ASIO"; }
    juce::AudioIODevice* createDevice (const juce::String& out, const juce::String&) override
    {
        if (! outputs.contains (out))
            return nullptr;
        return new FakeOutput (out, getTypeName(), ! broken.contains (out), buffers);
    }
    juce::StringArray outputs, broken;
    std::vector<int>& buffers;
};

/// A device manager with the test PC's outputs, as fakes: Windows Audio and its ASIO drivers.
struct FakeWindowsAudio
{
    std::vector<int> buffers;   // each open's buffer size
    juce::AudioDeviceManager dm;
    explicit FakeWindowsAudio (juce::StringArray windowsAudio = { "Speakers (2- Focusrite USB Audio)",
                                                                  "LG ULTRAFINE (NVIDIA High Definition Audio)" })
    {
        dm.addAudioDeviceType (std::make_unique<FakeType> ("Windows Audio", windowsAudio, juce::StringArray(), buffers));
        dm.addAudioDeviceType (std::make_unique<FakeType> (
            "ASIO", juce::StringArray { "Ableton Move", "Focusrite Thunderbolt ASIO", "Focusrite USB ASIO", "Realtek ASIO" },
            juce::StringArray { "Ableton Move", "Focusrite Thunderbolt ASIO" }, buffers));   // no such hardware here
        REQUIRE (dm.initialise (0, 2, nullptr, true).isEmpty());   // JUCE's default, as on a first run
    }
    juce::String type() { return dm.getCurrentAudioDeviceType(); }
    juce::String output() { return dm.getAudioDeviceSetup().outputDeviceName; }
};

/// The menu as it reads: section headings in brackets, the ticked item starred.
juce::StringArray menuLines (juce::ComboBox& box)
{
    juce::StringArray lines;
    for (juce::PopupMenu::MenuItemIterator it (*box.getRootMenu()); it.next();)
    {
        auto& item = it.getItem();
        lines.add (item.isSectionHeader ? "[" + item.text + "]"
                                        : item.text + (item.itemID == box.getSelectedId() ? " *" : ""));
    }
    return lines;
}

struct StandaloneDeviceManager
{
    explicit StandaloneDeviceManager (juce::AudioDeviceManager& dm) { standalone::deviceManager() = &dm; }
    ~StandaloneDeviceManager() { standalone::deviceManager() = nullptr; }
};

} // namespace

TEST_CASE ("audio output: the first run on Windows picks the default output's own ASIO driver", "[plugin]")
{
    using audioout::asioDriversFor;
    const juce::StringArray drivers { "Ableton Move", "Ableton Push", "Focusrite Thunderbolt ASIO", "Focusrite USB ASIO",
                                      "Realtek ASIO", "Valeton USB Audio Device", "ASIO4ALL v2" };
    CHECK (asioDriversFor ("Speakers (2- Focusrite USB Audio)", drivers)
           == juce::StringArray { "Focusrite USB ASIO", "Focusrite Thunderbolt ASIO" });
    CHECK (asioDriversFor ("Speakers (Valeton USB Audio Device)", drivers) == juce::StringArray { "Valeton USB Audio Device" });
    CHECK (asioDriversFor ("Realtek Digital Output (Realtek(R) Audio)", drivers).isEmpty());   // never Realtek's driver
    CHECK (asioDriversFor ("LG ULTRAFINE (NVIDIA High Definition Audio)", drivers).isEmpty());  // a monitor: no driver of its own
    CHECK (asioDriversFor ("Speakers (USB Audio Device)", drivers).isEmpty());                 // only generic words in common

    SECTION ("the Focusrite: its USB driver opens at 128 samples, after the Thunderbolt one fails")
    {
        FakeWindowsAudio w;
        CHECK (w.type() == "Windows Audio");
        CHECK (audioout::pickAsio (w.dm));
        CHECK (w.type() == "ASIO");
        CHECK (w.output() == "Focusrite USB ASIO");
        REQUIRE (w.dm.getCurrentAudioDevice() != nullptr);
        CHECK (w.dm.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == 128);
        CHECK_FALSE (audioout::pickAsio (w.dm));   // already on ASIO: nothing to do
    }
    SECTION ("a default output with no ASIO driver of its own stays on Windows Audio")
    {
        FakeWindowsAudio w ({ "LG ULTRAFINE (NVIDIA High Definition Audio)", "Speakers (2- Focusrite USB Audio)" });
        CHECK_FALSE (audioout::pickAsio (w.dm));
        CHECK (w.type() == "Windows Audio");
        CHECK (w.output() == "LG ULTRAFINE (NVIDIA High Definition Audio)");
    }
}

TEST_CASE ("audio output: Setup lists Windows Audio and ASIO outputs and switches between them", "[plugin]")
{
    FakeWindowsAudio w;
    StandaloneDeviceManager hook (w.dm);
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* box = dynamic_cast<juce::ComboBox*> (findById (*ed, "audioOutput"));
    REQUIRE (box != nullptr);
    CHECK (box->isVisible());
    CHECK (menuLines (*box) == juce::StringArray { "[Windows Audio]", "Speakers (2- Focusrite USB Audio) *",
                                                   "LG ULTRAFINE (NVIDIA High Definition Audio)", "[ASIO]", "Ableton Move",
                                                   "Focusrite Thunderbolt ASIO", "Focusrite USB ASIO", "Realtek ASIO" });
    auto choose = [&] (const juce::String& device) {
        for (int i = 0; i < box->getNumItems(); ++i)
            if (box->getItemText (i) == device)
                box->setSelectedId (box->getItemId (i), juce::sendNotificationSync);
    };
    auto* label = dynamic_cast<juce::Label*> (findById (*ed, "audioOutputLabel"));
    REQUIRE (label != nullptr);
    auto labelText = [&] { return label->getText(); };

    choose ("Focusrite USB ASIO");
    CHECK (w.type() == "ASIO");
    CHECK (w.output() == "Focusrite USB ASIO");
    CHECK (w.buffers.back() == 128);
    CHECK (box->getText() == "Focusrite USB ASIO");

    choose ("Focusrite Thunderbolt ASIO");   // no such hardware: the Focusrite USB stays, and Setup says why
    CHECK (w.output() == "Focusrite USB ASIO");
    CHECK (box->getText() == "Focusrite USB ASIO");
    CHECK (labelText() == "Focusrite Thunderbolt ASIO didn't open: no hardware");

    choose ("LG ULTRAFINE (NVIDIA High Definition Audio)");   // back to Windows Audio, at its own buffer
    CHECK (w.type() == "Windows Audio");
    CHECK (w.output() == "LG ULTRAFINE (NVIDIA High Definition Audio)");
    CHECK (w.buffers.back() == 480);
    CHECK (labelText() == "Audio output (for Stream C64U audio)");
}

TEST_CASE ("audio output: with only the system's own outputs the menu has no headings", "[plugin]")
{
    std::vector<int> buffers;
    juce::AudioDeviceManager dm;
    dm.addAudioDeviceType (std::make_unique<FakeType> ("CoreAudio", juce::StringArray { "MacBook Pro Speakers", "Scarlett 2i2 4th Gen" },
                                                       juce::StringArray(), buffers));
    REQUIRE (dm.initialise (0, 2, nullptr, true).isEmpty());
    StandaloneDeviceManager hook (dm);
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* box = dynamic_cast<juce::ComboBox*> (findById (*ed, "audioOutput"));
    REQUIRE (box != nullptr);
    CHECK (menuLines (*box) == juce::StringArray { "MacBook Pro Speakers *", "Scarlett 2i2 4th Gen" });
    CHECK (audioout::choices ({ { "CoreAudio", { "A" } } }, "CoreAudio") == std::vector<audioout::Choice> { { "CoreAudio", "A" } });
    CHECK_FALSE (audioout::pickAsio (dm));
}

TEST_CASE ("keyboard: clicked notes play the SIDs and it shows what every input holds", "[plugin]")
{
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    auto& keys = editor->playPage().keyboardState();
    auto sounds = [&] (int pitch) {
        for (auto& v : r.proc.bridge().status().voices)
            if (v.pitch == pitch)
                return true;
        return false;
    };
    auto held = [&] (int note) { return r.proc.bridge().status().held[(size_t) note]; };

    keys.noteOn (1, 60, 100.0f / 127.0f);   // a click (or a typed key: the same path)
    CHECK (waitFor ([&] { return (r.fake.at (0xD404) & 1) == 1 && held (60) && sounds (60); }));
    keys.noteOff (1, 60, 0.0f);
    CHECK (waitFor ([&] { return (r.fake.at (0xD404) & 1) == 0 && ! held (60) && ! sounds (60); }));

    r.midi (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100));   // the DAW / a MIDI keyboard
    CHECK (waitFor ([&] { return held (64); }));
    r.midi (juce::MidiMessage::noteOff (1, 64));
    CHECK (waitFor ([&] { return ! held (64); }));

    r.setPlain ("voice_mode", 3.0f);   // Octave: the note an octave up sounds, but no key holds it
    pump (100);                         // the bridge takes the new mode in before the note
    keys.noteOn (1, 48, 0.8f);
    CHECK (waitFor ([&] { return held (48) && sounds (48) && sounds (60) && ! held (60); }));

    ed.reset();   // closing the window (or a theme change rebuilding it) lets go of clicked keys
    CHECK (waitFor ([&] { return ! held (48) && ! sounds (48); }));
}

TEST_CASE ("typing keys: the Logic / Ableton layout", "[plugin]")
{
    using E = TypingKeys::Event;
    using T = E::Type;
    std::set<int> down;
    auto isDown = [&] (int k) { return down.count (k) > 0; };
    using Events = std::vector<E>;

    SECTION ("notes, and octave changes while keys are held")
    {
        TypingKeys t;
        down = { 'a' };
        CHECK (t.update (isDown, false) == Events { { T::noteOn, 60, 100 } });
        CHECK (t.update (isDown, false).empty());   // still held: nothing new
        down.insert ('w');
        CHECK (t.update (isDown, false) == Events { { T::noteOn, 61, 100 } });
        down = { 'w' };
        CHECK (t.update (isDown, false) == Events { { T::noteOff, 60, 0 } });
        down = { 'w', 'x' };                        // octave up while W is held
        CHECK (t.update (isDown, false).empty());
        CHECK (t.base() == 72);
        down = { 'x' };
        CHECK (t.update (isDown, false) == Events { { T::noteOff, 61, 0 } });   // the note W started
        down = { 'x', 'k' };
        CHECK (t.update (isDown, false) == Events { { T::noteOn, 84, 100 } });
        down = { '\'' };                            // the top key: F, 17 semitones up
        CHECK (t.update (isDown, false) == Events { { T::noteOff, 84, 0 }, { T::noteOn, 89, 100 } });
        down = {};
        t.update (isDown, false);
        for (int i = 0; i < 4; ++i) { down = { 'x' }; t.update (isDown, false); down = {}; t.update (isDown, false); }
        CHECK (t.base() == TypingKeys::kHighestBase);   // each press is one octave, up to C6
        for (int i = 0; i < 8; ++i) { down = { 'z' }; t.update (isDown, false); down = {}; t.update (isDown, false); }
        CHECK (t.base() == TypingKeys::kLowestBase);
    }

    SECTION ("velocity steps, the pedal, and command keys")
    {
        TypingKeys t;
        auto tap = [&] (int k) { down = { k }; t.update (isDown, false); down = {}; t.update (isDown, false); };
        tap ('c');
        CHECK (t.velocity() == 80);
        tap ('v'); tap ('v'); tap ('v');
        CHECK (t.velocity() == 127);
        for (int i = 0; i < 9; ++i) tap ('c');
        CHECK (t.velocity() == 1);

        down = { juce::KeyPress::tabKey };
        CHECK (t.update (isDown, false) == Events { { T::sustain, 0, 127 } });
        down = {};
        CHECK (t.update (isDown, false) == Events { { T::sustain, 0, 0 } });

        down = { 's' };
        CHECK (t.update (isDown, true).empty());     // Cmd+S saves, it doesn't play
        CHECK (t.update (isDown, false) == Events { { T::noteOn, 62, 1 } });
        down = { 's', juce::KeyPress::tabKey };
        t.update (isDown, false);
        CHECK (t.anyDown());
        CHECK (t.releaseAll() == Events { { T::noteOff, 62, 0 }, { T::sustain, 0, 0 } });
        CHECK (! t.anyDown());

        CHECK (TypingKeys::handles (juce::KeyPress ('a')));
        CHECK (TypingKeys::handles (juce::KeyPress (';')));
        CHECK (TypingKeys::handles (juce::KeyPress ('z')));
        CHECK (TypingKeys::handles (juce::KeyPress (juce::KeyPress::tabKey)));
        CHECK (! TypingKeys::handles (juce::KeyPress ('q')));
        CHECK (! TypingKeys::handles (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)));
    }
}

TEST_CASE ("local network: when macOS blocks the app Setup says so and how to fix it", "[plugin]")
{
    localnet::deniedOverride() = [] (const juce::String&) { return true; };
    SidBridgeProcessor proc;
    BridgeSettings s;
    s.host = "127.0.0.1:1";   // nothing answers: the same "can't reach" a blocked app gets
    s.transport = "http";
    s.encoderPort = "-";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().lanBlocked; }, 5000));
    CHECK_THAT (proc.bridge().status().message.toStdString(), ContainsSubstring ("Privacy & Security > Local Network"));

    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    editor->showTab (SidBridgeEditor::Tab::setup);
    auto* button = findById (*ed, "openLanSettings");
    REQUIRE (button != nullptr);
    CHECK (waitFor ([&] { return button->isVisible(); }));

    // Find coming up empty says why
    BridgeController::findOverride = [] (const msid::FindOptions&) { return std::vector<msid::FoundDevice> {}; };
    proc.bridge().startFind();
    CHECK (waitFor ([&] { auto f = proc.bridge().findState(); return f.finished && f.lanBlocked; }));

    // allowed again (the user turned it on): the hint goes within a check or two
    localnet::deniedOverride() = [] (const juce::String&) { return false; };
    CHECK (waitFor ([&] { return ! proc.bridge().status().lanBlocked; }, 8000));
    CHECK (waitFor ([&] { return ! button->isVisible(); }));
    BridgeController::findOverride = nullptr;
    localnet::deniedOverride() = nullptr;
}

TEST_CASE ("local network: the macOS check answers, and allows this Mac itself", "[plugin]")
{
    auto t0 = juce::Time::getMillisecondCounterHiRes();
    CHECK_FALSE (localnet::denied ("127.0.0.1", 1));
    CHECK (juce::Time::getMillisecondCounterHiRes() - t0 < 2000.0);
    CHECK (localnet::headline().startsWith ("macOS is blocking "));
}

// Not run by default: the MIDI inputs as JUCE names them (for profiles' port names).
//   sidbridge-tests "[.ports]"
TEST_CASE ("MIDI inputs as JUCE names them", "[.ports]")
{
    for (auto& d : juce::MidiInput::getAvailableDevices())
        std::printf ("MIDI input: \"%s\"  (%s)\n", d.name.toRawUTF8(), d.identifier.toRawUTF8());
    SUCCEED();
}

TEST_CASE ("editor snapshot", "[.snapshot]")
{
    Rig r ("poly", "oxygen-49-mkv");
    r.proc.setCurrentProgram (4);
    // the README shot: the arpeggiator running over a held chord
    r.setPlain ("voice_mode", 6.0f);
    r.setPlain ("arp_octaves", 2.0f);
    r.setPlain ("arp_gate", 100.0f);
    pump (100);
    for (int n : { 48, 52, 55 })
        r.midi (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100));
    REQUIRE (waitFor ([&] { return r.proc.bridge().status().presetName == "Resonant Sweep"; }));
    r.proc.bridge().setStandalone (true);   // as the app looks: the typing letters on the keys
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    auto shoot = [&] (const juce::String& path) {
        pump (400);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File out (path);
        out.deleteFile();
        juce::FileOutputStream os (out);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
    };
    auto base = juce::SystemStats::getEnvironmentVariable ("MSID_SNAPSHOT", "/tmp/sidwire.png");
    editor->showTab (SidBridgeEditor::Tab::play);
    shoot (base);
    r.setPlain ("voice_mode", 5.0f);   // chord: the added notes light up in a lighter shade
    pump (100);
    for (int n : { 48, 52, 55 })
        r.midi (juce::MidiMessage::noteOff (1, n));
    pump (100);
    for (int n : { 48, 52 })
        r.midi (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100));
    shoot (base.replace (".png", "-chord.png"));
    r.setPlain ("voice_mode", 0.0f);
    editor->showTab (SidBridgeEditor::Tab::setup);
    shoot (base.replace (".png", "-setup.png"));
    editor->showAbout();
    shoot (base.replace (".png", "-about.png"));
    updates::UpdateChecker::fetchOverride = [] (juce::String&) {
        updates::Release rel;
        rel.version = "v0.2.0";
        rel.pageUrl = rel.downloadUrl = "https://github.com/dantaipan/sidwire/releases/tag/v0.2.0";
        rel.notes = "Faster knobs and a new pad action.\n\n## New\n\n- **MIDI learn** for pads.\n- Bigger envelope drawing.";
        return std::optional<updates::Release> (rel);
    };
    editor->checkForUpdates();
    REQUIRE (waitFor ([&] { return editor->isUpdateShowing(); }));
    shoot (base.replace (".png", "-update.png"));
    updates::UpdateChecker::fetchOverride = nullptr;
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    // never the user's real update preferences
    auto prefs = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("msid-test.updates");
    prefs.deleteFile();
    updates::UpdateChecker::prefsFileOverride = prefs;
    // nor the old SID Bridge bundles that may be installed on this Mac
    auto noBundles = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("msid-test-no-bundles");
    noBundles.deleteRecursively();
    migration::bundleRootOverride() = noBundles;
    // nor the user's chosen theme
    auto theme = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("msid-test.theme");
    theme.deleteFile();
    ui::themeFileOverride() = theme;
    // nor the C64U settings SIDwire has to put back
    auto restore = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("msid-test.c64u-restore");
    restore.deleteFile();
    sidrestore::fileOverride() = restore;
    return Catch::Session().run (argc, argv);
}

// ---------------------------------------------------------------- profiles / presets file

TEST_CASE ("profiles: built-ins, the user's own files, overrides and invalid files", "[plugin]")
{
    UserProfiles up;
    auto ids = [] {
        juce::StringArray out;
        for (auto& e : Profiles::list())
            out.add (e.id + "=" + e.origin.fromLastOccurrenceOf (juce::File::getSeparatorString(), false, false)
                     + (e.error.isEmpty() ? "" : "!"));
        return out;
    };
    auto l = ids();
    CHECK (l[0] == "generic=built-in");
    CHECK (l.contains ("oxygen-49-mkv=built-in"));
    up.write ("mine.toml", "name = \"Mine\"\n");
    up.write ("oxygen-49-mkv.toml", "name = \"My Oxygen\"\n");
    up.write ("broken.toml", "name = \"x\"\n[[control]]\ncc = 999\nparam = \"cutoff\"\n");
    up.write ("notes.txt", "not a profile");
    l = ids();
    CHECK (l.contains ("mine=mine.toml"));
    CHECK (l.contains ("oxygen-49-mkv=oxygen-49-mkv.toml"));   // the user's copy replaces the built-in
    CHECK (l.contains ("broken=broken.toml!"));
    CHECK (l.size() == 4);
    juce::String err;
    CHECK (Profiles::load ("mine", err).name == "Mine");
    CHECK (err.isEmpty());
    CHECK (Profiles::load ("broken", err) == msid::genericProfile());
    CHECK (err.contains ("0-127"));
    CHECK (Profiles::load ("gone", err) == msid::genericProfile());
    CHECK (err.contains ("not found"));
    auto dir = Profiles::prepareUserDir();
    CHECK (dir.getChildFile ("README.txt").existsAsFile());
    CHECK (dir.getChildFile ("generic.toml.example").loadFileAsString().contains ("[[control]]"));
}

TEST_CASE ("profiles: a user profile maps the controller in the plugin", "[plugin]")
{
    UserProfiles up;
    up.write ("mine.toml", "name = \"Mine\"\n[[control]]\ncc = 20\nparam = \"cutoff\"\n"
                           "[[control]]\ncc = 21\naction = \"waveform_next\"\n");
    Rig r ("poly", "mine");
    CHECK (r.proc.bridge().status().profileName == "Mine");
    r.midi (juce::MidiMessage::controllerEvent (1, 20, 0));
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 0 && r.plain ("cutoff") == 0.0f; }));
    r.midi (juce::MidiMessage::controllerEvent (1, 74, 127));          // not in this profile
    pump (150);
    CHECK (cutoffAt (r.fake) == 0);
    r.midi (juce::MidiMessage::controllerEvent (1, 21, 127));          // pulse -> noise
    CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x80 && r.plain ("waveform") == 3.0f; }));
}

TEST_CASE ("profiles: a broken profile falls back to generic and says why", "[plugin]")
{
    UserProfiles up;
    up.write ("broken.toml", "name = \"x\"\n[[control]]\ncc = 999\nparam = \"cutoff\"\n");
    Rig r ("poly", "broken");
    CHECK (waitFor ([&] { return r.proc.bridge().status().notice.contains ("0-127"); }));
    CHECK (r.proc.bridge().status().notice.contains ("generic"));
    r.midi (juce::MidiMessage::controllerEvent (1, 74, 0));            // generic: CC74 = cutoff
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 0; }));
}

TEST_CASE ("profiles: the controls port comes from the profile when set to auto", "[plugin]")
{
    UserProfiles up;
   #if JUCE_WINDOWS
    SKIP ("Windows has no virtual MIDI ports to test with");
   #endif
    auto out = juce::MidiOutput::createNewDevice ("MSID Auto Controls");
    if (out == nullptr)
        SKIP ("this machine cannot create virtual MIDI ports");
    pump (300);
    up.write ("knobs.toml", "name = \"Knobs\"\n[ports]\ncontrols = \"MSID Auto Controls\"\n"
                            "[[control]]\nport = \"controls\"\ncc = 16\nmode = \"relative-signed\"\nsteps = 16\nparam = \"resonance\"\n");
    Rig r ("poly", "knobs", {}, {});   // controls port empty = auto (the profile's)
    for (int i = 0; i < 4; ++i)
        out->sendMessageNow (juce::MidiMessage::controllerEvent (1, 16, 1));   // +4/16 of the range
    CHECK (waitFor ([&] { return (r.fake.at (0xD417) >> 4) == 4; }));
}

TEST_CASE ("presets file: loads, shows as host programs, and a bad file keeps the built-ins", "[plugin]")
{
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("msid-presets-test.toml");
    file.replaceWithText ("[[preset]]\nname = \"Only Saw\"\nwaveform = \"saw\"\n\n[[preset]]\nname = \"Only Tri\"\nwaveform = \"tri\"\n");
    {
        Rig r ("poly", "generic", file.getFullPathName());
        CHECK (r.proc.bridge().presets().size() == 2);
        CHECK (r.proc.getNumPrograms() == 2);
        CHECK (r.proc.getProgramName (1) == "Only Tri");
        r.proc.setCurrentProgram (1);
        CHECK (waitFor ([&] { return r.fake.at (0xD404) == 0x10; }));
        CHECK (r.proc.bridge().status().notice.isEmpty());

        auto s = r.proc.bridge().getSettings();
        s.presetsFile = file.getFullPathName() + ".missing";
        r.proc.bridge().setSettings (s);
        CHECK (r.proc.bridge().presets().size() == SidBridgeProcessor::builtinPresets().size());
        CHECK (waitFor ([&] { return r.proc.bridge().status().notice.contains ("not found"); }));
    }
    file.replaceWithText ("[[preset]]\nname = \"Bad\"\nwaveform = \"square\"\n");
    Rig r ("poly", "generic", file.getFullPathName());
    CHECK (r.proc.bridge().presets().size() == SidBridgeProcessor::builtinPresets().size());
    CHECK (waitFor ([&] { return r.proc.bridge().status().notice.contains ("unknown waveform"); }));
    file.deleteFile();
}

TEST_CASE ("settings saved before profiles existed keep the old (Oxygen) behaviour", "[plugin]")
{
    juce::ValueTree old ("Bridge");
    old.setProperty ("host", "192.168.1.64", nullptr);
    old.setProperty ("encoderPort", "Oxygen 49 MKV Mackie/HUI", nullptr);
    CHECK (BridgeSettings::fromValueTree (old).profile == "oxygen-49-mkv");
    CHECK (BridgeSettings::fromValueTree (juce::ValueTree()).profile == "generic");   // new install
    auto now = BridgeSettings {}.toValueTree();
    CHECK (BridgeSettings::fromValueTree (now).profile == "generic");
}

TEST_CASE ("profile and presets file survive a state round trip; editor shows the profile", "[plugin]")
{
    juce::MemoryBlock blob;
    {
        Rig r ("poly", "oxygen-49-mkv");
        auto s = r.proc.bridge().getSettings();
        s.presetsFile = "/tmp/some-presets.toml";
        r.proc.bridge().setSettings (s);
        r.proc.getStateInformation (blob);
    }
    SidBridgeProcessor p;
    p.setStateInformation (blob.getData(), (int) blob.getSize());
    CHECK (p.bridge().getSettings().profile == "oxygen-49-mkv");
    CHECK (p.bridge().getSettings().presetsFile == "/tmp/some-presets.toml");
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
    auto* box = dynamic_cast<juce::ComboBox*> (findById (*ed, "profile"));
    REQUIRE (box != nullptr);
    CHECK (box->getText() == "M-Audio Oxygen 49 MKV (DAW mode)");
}

// ---------------------------------------------------------------- the new window: tabs, Find, learn

TEST_CASE ("window opens on Setup until it has connected once, then on Play", "[plugin]")
{
    {
        SidBridgeProcessor fresh;
        std::unique_ptr<juce::AudioProcessorEditor> ed (fresh.createEditor());
        CHECK (dynamic_cast<SidBridgeEditor*> (ed.get())->currentTab() == SidBridgeEditor::Tab::setup);
    }
    Rig r;   // connects
    CHECK (waitFor ([&] { return r.proc.bridge().getSettings().setupDone; }));
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    CHECK (editor->currentTab() == SidBridgeEditor::Tab::play);
    // the status pill and "Start playing" switch tabs
    dynamic_cast<juce::Button*> (findById (*ed, "status"))->triggerClick();
    pump (50);
    CHECK (editor->currentTab() == SidBridgeEditor::Tab::setup);
    pump (200);
    auto* start = findById (*ed, "startPlaying");
    REQUIRE (start != nullptr);
    CHECK (waitFor ([&] { return start->isVisible(); }));
    dynamic_cast<juce::Button*> (start)->triggerClick();
    pump (50);
    CHECK (editor->currentTab() == SidBridgeEditor::Tab::play);
    // saved state from before setupDone existed counts as set up when it has an address
    juce::ValueTree old ("Bridge");
    old.setProperty ("host", "192.168.1.64", nullptr);
    CHECK (BridgeSettings::fromValueTree (old).setupDone);
    CHECK_FALSE (BridgeSettings::fromValueTree (juce::ValueTree()).setupDone);
}

TEST_CASE ("Find: first run searches by itself and uses the only C64U found", "[plugin]")
{
    FakeC64U fake;
    BridgeController::findOverride = [&fake] (const msid::FindOptions&) {
        msid::FoundDevice d;
        d.ip = "127.0.0.1:" + std::to_string (fake.port);   // host:port is accepted as an address
        d.hostname = "C64-Ultimate-FAKE";
        d.product = "C64 Ultimate";
        return std::vector<msid::FoundDevice> { d };
    };
    {
        SidBridgeProcessor proc;
        auto s = proc.bridge().getSettings();
        s.transport = "http";
        proc.bridge().setSettings (s);
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());   // opens on Setup, searches
        CHECK (waitFor ([&] { return proc.bridge().getSettings().host == "127.0.0.1:" + juce::String (fake.port); }));
        CHECK (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
        CHECK (findById (*ed, "found:127.0.0.1:" + juce::String (fake.port)) != nullptr);
    }
    BridgeController::findOverride = nullptr;
}

TEST_CASE ("MIDI learn: a knob, absolute and relative, saved to the user's copy", "[plugin]")
{
    UserProfiles up;
    Rig r ("poly", "oxygen-49-mkv");
    r.proc.bridge().startLearn ("param:cutoff");
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnTarget == "param:cutoff"; }));
    for (int v : { 10, 11, 12, 14 })   // an ordinary knob: only changes
        r.midi (juce::MidiMessage::controllerEvent (1, 30, v));
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnMessage.contains ("Cutoff is now on CC30"); }));
    CHECK (r.proc.bridge().getSettings().profile == "oxygen-49-mkv-mine");
    auto saved = up.dir.getChildFile ("oxygen-49-mkv-mine.toml");
    REQUIRE (saved.existsAsFile());
    auto p = msid::loadProfile (saved.getFullPathName().toStdString());
    CHECK (p.name == "M-Audio Oxygen 49 MKV (DAW mode) (mine)");
    int cutoffControls = 0;
    for (auto& c : p.controls)
        if (c.param == "cutoff")
        {
            ++cutoffControls;
            CHECK (c.number == 30);
            CHECK (c.mode == "absolute");
        }
    CHECK (cutoffControls == 1);           // CC74 and Mackie knob 1 no longer do cutoff
    pump (100);
    CHECK (cutoffAt (r.fake) == 2047);     // learning didn't move it
    r.midi (juce::MidiMessage::controllerEvent (1, 30, 0));
    CHECK (waitFor ([&] { return cutoffAt (r.fake) == 0; }));   // works at once, no reconnect

    r.proc.bridge().startLearn ("param:resonance");   // an endless knob: repeats its step value
    pump (100);
    for (int i = 0; i < 4; ++i)
        r.midi (juce::MidiMessage::controllerEvent (1, 31, 1));
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnMessage.contains ("Resonance"); }));
    p = msid::loadProfile (saved.getFullPathName().toStdString());
    bool relative = false;
    for (auto& c : p.controls)
        relative |= c.param == "resonance" && c.number == 31 && c.mode == "relative-signed";
    CHECK (relative);

    r.proc.bridge().forget ("param:cutoff");
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnMessage.contains ("no longer"); }));
    p = msid::loadProfile (saved.getFullPathName().toStdString());
    for (auto& c : p.controls)
        CHECK (c.param != "cutoff");
}

TEST_CASE ("MIDI learn: a pad action, and cancel", "[plugin]")
{
    UserProfiles up;
    Rig r;
    r.proc.bridge().startLearn ("action:preset_next");
    pump (100);
    r.midi (juce::MidiMessage::noteOn (10, 44, (juce::uint8) 100));
    r.midi (juce::MidiMessage::noteOff (10, 44));
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnMessage.contains ("Next preset is now on Note 44 ch10"); }));
    CHECK (r.proc.bridge().getSettings().profile == "generic-mine");
    pump (100);
    CHECK ((r.fake.at (0xD404) & 1) == 0);   // the pad press didn't play a note
    r.midi (juce::MidiMessage::noteOn (10, 44, (juce::uint8) 100));
    CHECK (waitFor ([&] { return r.proc.bridge().status().presetName == "Square Lead"; }));
    r.proc.bridge().startLearn ("param:volume");
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnTarget.isNotEmpty(); }));
    r.proc.bridge().cancelLearn();
    CHECK (waitFor ([&] { return r.proc.bridge().status().learnTarget.isEmpty(); }));
}

TEST_CASE ("header: Silence stops notes", "[plugin]")
{
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    r.midi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    CHECK (waitFor ([&] { return (r.fake.at (0xD404) & 1) == 1; }));
    dynamic_cast<juce::Button*> (findById (*ed, "silence"))->triggerClick();
    CHECK (waitFor ([&] { return (r.fake.at (0xD404) & 1) == 0 && (r.fake.at (0xD418) & 0x0F) == 0; }));
}

TEST_CASE ("standalone: an empty notes port opens the profile's notes port by itself", "[plugin]")
{
    UserProfiles up;
   #if JUCE_WINDOWS
    SKIP ("Windows has no virtual MIDI ports to test with");
   #endif
    auto keys = juce::MidiOutput::createNewDevice ("MSID Standalone Keys");
    if (keys == nullptr)
        SKIP ("this machine cannot create virtual MIDI ports");
    pump (300);
    up.write ("keys.toml", "name = \"Keys\"\n[ports]\nnotes = \"MSID Standalone Keys\"\n");
    FakeC64U fake;
    SidBridgeProcessor proc;
    proc.bridge().setStandalone (true);
    BridgeSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.profile = "keys";
    s.encoderPort = "-";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
    CHECK (waitFor ([&] { return proc.bridge().openNotesPort() == "MSID Standalone Keys"; }));
    keys->sendMessageNow (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    CHECK (waitFor ([&] { return (fake.at (0xD404) & 1) == 1; }));
    // a plugin (not standalone) leaves an empty notes port to the host
    SidBridgeProcessor plugin;
    CHECK_FALSE (plugin.bridge().isStandalone());
}

TEST_CASE ("About: the title and the Setup footnote open it, Close shuts it", "[plugin]")
{
    SidBridgeProcessor proc;
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    CHECK_FALSE (editor->isAboutShowing());
    dynamic_cast<juce::Button*> (findById (*ed, "title"))->triggerClick();
    pump (50);
    CHECK (editor->isAboutShowing());
    dynamic_cast<juce::Button*> (findById (*ed, "aboutClose"))->triggerClick();
    pump (50);
    CHECK_FALSE (editor->isAboutShowing());
    editor->showTab (SidBridgeEditor::Tab::setup);
    dynamic_cast<juce::Button*> (findById (*ed, "footnote"))->triggerClick();
    pump (50);
    CHECK (editor->isAboutShowing());
    CHECK (AboutPanel::version().isNotEmpty());
}

// ---------------------------------------------------------------- updates (as in RoughTrack)

namespace {
const char* const kLatestReleaseJson = R"({
  "html_url": "https://github.com/dantaipan/sidwire/releases/tag/v0.2.0",
  "tag_name": "v0.2.0",
  "draft": false,
  "prerelease": false,
  "assets": [
    { "name": "SIDwire-0.2.0-Setup.exe", "browser_download_url": "https://example.com/SIDwire-0.2.0-Setup.exe" },
    { "name": "SIDwire-0.2.0.zip", "browser_download_url": "https://example.com/SIDwire-0.2.0.zip" },
    { "name": "SIDwire-0.2.0.dmg", "browser_download_url": "https://example.com/SIDwire-0.2.0.dmg" }
  ],
  "body": "Faster knobs.\n\n## Download\n\n**[SIDwire-0.2.0.dmg](https://example.com/x.dmg)**: open it.\n\n## New\n\n![Shot](https://example.com/a.png)\n\n- **MIDI learn** for [pads](https://example.com).\n- Snap to `bars`.\n\nSHA-256 of the disk image: `8e87`"
})";
}

TEST_CASE ("updates: versions compare by number, not as text", "[updates]")
{
    using updates::isNewerVersion;
    CHECK (isNewerVersion ("v0.10.0", "0.9.0"));
    CHECK (isNewerVersion ("0.9.1", "0.9.0"));
    CHECK (isNewerVersion ("v1.0", "0.9.9"));
    CHECK_FALSE (isNewerVersion ("v0.9.0", "0.9.0"));
    CHECK_FALSE (isNewerVersion ("0.9", "0.9.0"));
    CHECK_FALSE (isNewerVersion ("v0.8.1", "0.9.0"));
}

TEST_CASE ("updates: GitHub's answer gives the version, notes and download for this computer", "[updates]")
{
    auto release = updates::parseLatestRelease (juce::JSON::parse (kLatestReleaseJson), updates::Platform::mac);
    REQUIRE (release.has_value());
    CHECK (release->version == "v0.2.0");
    CHECK (release->downloadUrl == "https://example.com/SIDwire-0.2.0.dmg");   // the disk image before the zip, never the installer
    CHECK (updates::parseLatestRelease (juce::JSON::parse (kLatestReleaseJson), updates::Platform::windows)->downloadUrl
           == "https://example.com/SIDwire-0.2.0-Setup.exe");
    auto json = juce::JSON::parse (kLatestReleaseJson);
    json.getDynamicObject()->setProperty ("assets", juce::Array<juce::var>());
    CHECK (updates::parseLatestRelease (json)->downloadUrl == release->pageUrl);
    CHECK_FALSE (updates::parseLatestRelease (juce::JSON::parse (R"({ "message": "Not Found" })")).has_value());
    CHECK_FALSE (updates::parseLatestRelease ({}).has_value());
    auto pre = juce::JSON::parse (kLatestReleaseJson);
    pre.getDynamicObject()->setProperty ("prerelease", true);
    CHECK_FALSE (updates::parseLatestRelease (pre).has_value());
}

TEST_CASE ("updates: skipped versions, daily checks, readable notes", "[updates]")
{
    updates::Release r;
    r.version = "v0.10.0";
    CHECK (updates::shouldOffer (r, "0.9.0", {}, false));
    CHECK_FALSE (updates::shouldOffer (r, "0.9.0", "v0.10.0", false));
    CHECK (updates::shouldOffer (r, "0.9.0", "v0.10.0", true));
    r.version = "v0.9.0";
    CHECK_FALSE (updates::shouldOffer (r, "0.9.0", {}, true));

    constexpr juce::int64 hour = 60 * 60 * 1000;
    const juce::int64 now = 1'800'000'000'000;
    CHECK (updates::isAutomaticCheckDue ({}, "0.1.0", now));
    CHECK_FALSE (updates::isAutomaticCheckDue (updates::lastCheckRecord ("0.1.0", now - hour), "0.1.0", now));
    CHECK (updates::isAutomaticCheckDue (updates::lastCheckRecord ("0.1.0", now - 24 * hour), "0.1.0", now));
    CHECK (updates::isAutomaticCheckDue (updates::lastCheckRecord ("0.2.0", now - hour), "0.1.0", now));
    CHECK (updates::isAutomaticCheckDue (updates::lastCheckRecord ("0.1.0", now + hour), "0.1.0", now));

    auto release = updates::parseLatestRelease (juce::JSON::parse (kLatestReleaseJson));
    auto text = updates::runsToText (updates::notesToRuns (release->notes));
    CHECK (text == juce::String::fromUTF8 ("Faster knobs.\n\nNew\n\xe2\x80\xa2 MIDI learn for pads.\n\xe2\x80\xa2 Snap to bars."));
}

TEST_CASE ("updates: a newer release shows over the window; Skip hides it from automatic checks", "[updates]")
{
    updates::UpdateChecker::fetchOverride = [] (juce::String&) {
        return updates::parseLatestRelease (juce::JSON::parse (kLatestReleaseJson));
    };
    SidBridgeProcessor proc;
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    juce::SharedResourcePointer<updates::UpdateChecker> checker;
    checker->skip ({});
    editor->checkForUpdates();
    CHECK (waitFor ([&] { return editor->isUpdateShowing(); }));
    CHECK (editor->updateHeadline() == "SIDwire 0.2.0 is available");
    dynamic_cast<juce::Button*> (findById (*ed, "updateSkip"))->triggerClick();
    pump (50);
    CHECK_FALSE (editor->isUpdateShowing());
    CHECK (checker->skippedVersion() == "v0.2.0");
    checker->check (false);   // automatic: the skipped version stays quiet
    pump (500);
    CHECK_FALSE (editor->isUpdateShowing());
    editor->checkForUpdates(); // asked for: shown anyway
    CHECK (waitFor ([&] { return editor->isUpdateShowing(); }));

    // nothing newer / no release yet: a manual check says so
    updates::UpdateChecker::fetchOverride = [] (juce::String& error) {
        error = "No SIDwire release has been published yet.";
        return std::optional<updates::Release> {};
    };
    dynamic_cast<juce::Button*> (findById (*ed, "updateLater"))->triggerClick();
    pump (50);
    editor->checkForUpdates();
    CHECK (waitFor ([&] { return editor->isUpdateShowing() && editor->updateHeadline() == "Couldn't check for updates"; }));
    updates::UpdateChecker::fetchOverride = nullptr;
}

// ---------------------------------------------------------------- voice modes / arpeggiator

namespace {
int freqAt (FakeC64U& f, int voiceBase) { return f.at (voiceBase) | f.at (voiceBase + 1) << 8; }
int gatesOn (FakeC64U& f)
{
    int n = 0;
    for (int base : { 0xD400, 0xD420 })
        for (int v = 0; v < 3; ++v)
            n += f.at (base + 7 * v + 4) & 1;
    return n;
}
} // namespace

TEST_CASE ("voice modes: chord stacks three voices per note", "[plugin]")
{
    Rig r;
    r.setPlain ("voice_mode", 5.0f);   // chord
    pump (100);
    r.midi (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100));
    CHECK (waitFor ([&] { return gatesOn (r.fake) == 3; }));
    std::set<int> f;
    for (int v = 0; v < 3; ++v)
        f.insert (freqAt (r.fake, 0xD400 + 7 * v));
    CHECK (f == std::set<int> { msid::noteToSid (48), msid::noteToSid (55), msid::noteToSid (60) });
    r.midi (juce::MidiMessage::noteOff (1, 48));
    CHECK (waitFor ([&] { return gatesOn (r.fake) == 0; }));
}

TEST_CASE ("arpeggiator: steps in time at the tempo, and follows MIDI clock", "[plugin]")
{
    Rig r;
    r.setPlain ("voice_mode", 6.0f);   // arp
    r.setPlain ("arp_bpm", 240.0f);    // 1/16 at 240 BPM = 62.5 ms a step
    r.setPlain ("arp_gate", 100.0f);
    pump (100);
    r.midi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    r.midi (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100));
    std::set<int> heard;
    for (int i = 0; i < 40; ++i)   // ~400 ms: several steps
    {
        pump (10);
        heard.insert (freqAt (r.fake, 0xD400));
    }
    CHECK (heard.count (msid::noteToSid (60)) == 1);
    CHECK (heard.count (msid::noteToSid (67)) == 1);
    CHECK (r.proc.bridge().tempoInUse() == 240.0);

    // host tempo wins over the parameter
    r.proc.bridge().setHostBpm (90.0);
    CHECK (waitFor ([&] { return r.proc.bridge().tempoInUse() == 90.0; }));
    r.proc.bridge().setHostBpm (0.0);

    // MIDI clock from the host: Start goes back to the first note, then 6 pulses per 1/16 step
    // (checking the note itself: "it changed" fails whenever 60 was playing when Start came)
    r.midi (juce::MidiMessage::midiStart());
    for (int step : { 60, 67, 60 })
    {
        for (int i = 0; i < 6; ++i)
            r.midi (juce::MidiMessage::midiClock());
        pump (60);
        CHECK (freqAt (r.fake, 0xD400) == msid::noteToSid (step));
    }
    r.midi (juce::MidiMessage::noteOff (1, 60));
    r.midi (juce::MidiMessage::noteOff (1, 67));
    CHECK (waitFor ([&] { return gatesOn (r.fake) == 0; }));
}

TEST_CASE ("voice modes: a pad's next-voice-mode shows in the parameter", "[plugin]")
{
    UserProfiles up;
    up.write ("vm.toml", "name = \"VM\"\n[[control]]\ncc = 85\naction = \"voice_mode_next\"\n");
    Rig r ("poly", "vm");
    r.midi (juce::MidiMessage::controllerEvent (1, 85, 127));
    CHECK (waitFor ([&] { return r.plain ("voice_mode") == 1.0f; }));   // mono
    r.midi (juce::MidiMessage::controllerEvent (1, 85, 127));
    CHECK (waitFor ([&] { return r.plain ("voice_mode") == 2.0f; }));   // unison
}

TEST_CASE ("rename: SID Bridge's settings, profiles and update choices carry over to SIDwire once", "[plugin]")
{
    auto dir = juce::File::createTempFile ("support");
    dir.createDirectory();
    migration::supportDirOverride() = dir;
    dir.getChildFile ("SID Bridge.settings").replaceWithText ("old settings");
    dir.getChildFile ("SID Bridge.updates").replaceWithText ("old updates");
    dir.getChildFile ("SID Bridge/Profiles").createDirectory();
    dir.getChildFile ("SID Bridge/Profiles/oxygen-mine.toml").replaceWithText ("name = \"Mine\"\n");

    for (auto* suffix : { ".settings", ".updates", "/Profiles" })
        migration::migrate ("SIDwire", suffix);
    CHECK (dir.getChildFile ("SIDwire.settings").loadFileAsString() == "old settings");
    CHECK (dir.getChildFile ("SIDwire.updates").loadFileAsString() == "old updates");
    CHECK (dir.getChildFile ("SIDwire/Profiles/oxygen-mine.toml").loadFileAsString().trim() == "name = \"Mine\"");
    CHECK (dir.getChildFile ("SID Bridge.settings").existsAsFile());   // left for 0.1.x

    // only once: SIDwire's own files are never overwritten
    dir.getChildFile ("SIDwire.settings").replaceWithText ("new settings");
    migration::migrate ("SIDwire", ".settings");
    CHECK (dir.getChildFile ("SIDwire.settings").loadFileAsString() == "new settings");

    // nothing to copy: nothing made
    dir.getChildFile ("SID Bridge.settings").deleteFile();
    dir.getChildFile ("SIDwire.settings").deleteFile();
    migration::migrate ("SIDwire", ".settings");
    CHECK (! dir.getChildFile ("SIDwire.settings").exists());

    migration::supportDirOverride() = juce::File();
    dir.deleteRecursively();
}

TEST_CASE ("rename: Setup points out an old SID Bridge plug-in that is still installed", "[plugin]")
{
    auto root = migration::bundleRootOverride();
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    dynamic_cast<SidBridgeEditor*> (ed.get())->showTab (SidBridgeEditor::Tab::setup);
    auto* notice = findById (*ed, "oldInstall");
    REQUIRE (notice != nullptr);
    CHECK_FALSE (notice->isVisible());

    auto old = root.getChildFile ("Library/Audio/Plug-Ins/VST3/SID Bridge.vst3");
    old.createDirectory();
    REQUIRE (waitFor ([&] { return notice->isVisible(); }, 5000));
    CHECK (migration::oldBundles().size() == 1);
    old.deleteRecursively();
    REQUIRE (waitFor ([&] { return ! notice->isVisible(); }, 5000));
    root.deleteRecursively();
}

// Every colour theme, for comparing them: Play (arpeggiator over a held chord) and Setup.
//   MSID_THEMES=/some/dir sidbridge-tests "[.themes]"   ->  <dir>/<theme>-play.png, -setup.png
TEST_CASE ("theme snapshots", "[.themes]")
{
    Rig r ("poly", "oxygen-49-mkv");
    r.proc.setCurrentProgram (4);
    r.setPlain ("voice_mode", 6.0f);
    r.setPlain ("arp_octaves", 2.0f);
    r.setPlain ("arp_gate", 100.0f);
    pump (100);
    for (int n : { 48, 52, 55 })
        r.midi (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100));
    REQUIRE (waitFor ([&] { return r.proc.bridge().status().presetName == "Resonant Sweep"; }));
    juce::File dir (juce::SystemStats::getEnvironmentVariable ("MSID_THEMES", "/tmp/sidwire-themes"));
    dir.createDirectory();
    for (auto& theme : ui::palettes())
    {
        ui::chooseTheme (theme.name);   // the editor loads the saved theme
        std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
        auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
        REQUIRE (editor != nullptr);
        auto shoot = [&] (const juce::String& name) {
            pump (400);
            auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
            auto out = dir.getChildFile (theme.name.toLowerCase() + "-" + name + ".png");
            out.deleteFile();
            juce::FileOutputStream os (out);
            REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
        };
        editor->showTab (SidBridgeEditor::Tab::play);
        shoot ("play");
        editor->showTab (SidBridgeEditor::Tab::setup);
        shoot ("setup");
        editor->showAbout();
        shoot ("about");
    }
    ui::themeFile().deleteFile();
    ui::setPalette (ui::palettes().front().name);
}

TEST_CASE ("Setup's theme menu switches, saves and rebuilds the window in the new colours", "[plugin]")
{
    ui::themeFile().deleteFile();
    SidBridgeProcessor proc;
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    CHECK (ui::palette().name == ui::palettes().front().name);   // nothing saved: the default
    editor->showTab (SidBridgeEditor::Tab::setup);
    auto* box = dynamic_cast<juce::ComboBox*> (findById (*ed, "theme"));
    REQUIRE (box != nullptr);
    CHECK (box->getText() == ui::palettes().front().name);
    CHECK (box->getNumItems() == (int) ui::palettes().size());

    int paper = 0;
    for (int i = 0; i < box->getNumItems(); ++i)
        if (box->getItemText (i) == "Paper")
            paper = box->getItemId (i);
    REQUIRE (paper > 0);
    box->setSelectedId (paper);   // as if picked from the menu
    pump (200);

    CHECK (ui::palette().name == "Paper");
    CHECK (ui::themeFile().loadFileAsString().trim() == "Paper");
    CHECK (editor->currentTab() == SidBridgeEditor::Tab::setup);   // stays where the user was
    // rebuilt: a colour the status pill takes when it is made now comes from Paper
    auto* pill = dynamic_cast<juce::TextButton*> (findById (*ed, "status"));
    REQUIRE (pill != nullptr);
    CHECK (pill->findColour (juce::TextButton::buttonColourId) == ui::colours::panel);
    auto* rebuilt = dynamic_cast<juce::ComboBox*> (findById (*ed, "theme"));
    REQUIRE (rebuilt != nullptr);
    CHECK (rebuilt->getText() == "Paper");

    // a window opened later (or by another copy of SIDwire) starts in the saved theme
    ed.reset();
    ui::setPalette (ui::palettes().front().name);
    ed.reset (proc.createEditor());
    CHECK (ui::palette().name == "Paper");

    ed.reset();
    ui::themeFile().deleteFile();
    ui::setPalette (ui::palettes().front().name);
}

// The header's "Stream C64U audio" switch: in themes whose border or switchOn is the header's own
// colour (C64, VIC Screen, VIC Paper) its track vanished, leaving a bare knob on the band.
TEST_CASE ("the Stream C64U audio switch shows its track on the header in every theme", "[plugin]")
{
    auto apart = [] (juce::Colour a, juce::Colour b) {
        return std::abs ((int) a.getRed() - (int) b.getRed()) + std::abs ((int) a.getGreen() - (int) b.getGreen())
             + std::abs ((int) a.getBlue() - (int) b.getBlue());
    };
    SidBridgeProcessor proc;
    for (auto& theme : ui::palettes())
    {
        INFO (theme.name);
        ui::chooseTheme (theme.name);
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        auto* stream = dynamic_cast<juce::ToggleButton*> (findById (*ed, "stream"));
        REQUIRE (stream != nullptr);
        for (bool on : { false, true })
        {
            INFO ((on ? "on" : "off"));
            stream->setToggleState (on, juce::dontSendNotification);
            auto img = stream->createComponentSnapshot (stream->getLocalBounds(), true, 1.0f);
            // a point on the track the knob never covers: the gap between knob and edge, mid-height
            auto track = img.getPixelAt (on ? 3 : 30, img.getHeight() / 2);
            CHECK (apart (track, theme.headerBg) >= 60);
        }
    }
    ui::themeFile().deleteFile();
    ui::setPalette (ui::palettes().front().name);
}

// ---------------------------------------------------------------- SID addresses

namespace {

std::string oneSocketAt (const char* addr)
{
    return std::string ("{ \"SID Addressing\" : { \"SID Socket 1 Address\" : \"") + addr
         + "\", \"SID Socket 2 Address\" : \"Unmapped\", \"UltiSID 1 Address\" : \"Unmapped\", "
           "\"UltiSID 2 Address\" : \"Unmapped\" }, \"errors\" : [  ] }";
}

/// A processor connected to fake with these bases / layout.
void connectTo (SidBridgeProcessor& proc, FakeC64U& fake, const juce::String& bases = "auto", const juce::String& layout = "poly",
                const juce::String& voices = "mapped")
{
    BridgeSettings s;
    s.voices = voices;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.encoderPort = "-";
    s.bases = bases;
    s.layout = layout;
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }));
    REQUIRE (waitFor ([&] { return proc.bridge().status().sidAddresses.isNotEmpty(); }));
}

bool wroteBetween (FakeC64U& fake, int lo, int hi)
{
    std::lock_guard g (fake.m);
    for (auto& r : fake.requests)
        if (auto q = r.find ("address="); q != std::string::npos && r.find ("writemem") != std::string::npos)
            if (int a = std::stoi (r.substr (q + 8, 4), nullptr, 16); a >= lo && a <= hi)
                return true;
    return false;
}

} // namespace

TEST_CASE ("SID addresses: auto plays exactly the SIDs the C64U has mapped (here one)", "[plugin]")
{
    FakeC64U fake;
    fake.configs["SID%20Addressing"] = oneSocketAt ("$D400");
    SidBridgeProcessor proc;
    connectTo (proc, fake);
    auto st = proc.bridge().status();
    CHECK (st.sids == "Found: $D400 socket 1 (6581)");
    CHECK (st.sidAddresses == "$D400");
    CHECK_FALSE (st.sidsProblem);
    CHECK (waitFor ([&] { return proc.bridge().status().voices.size() == 3; }));   // one SID: 3 voices

    for (int n : { 48, 52, 55, 60, 64, 67 })   // six notes: only three voices to play them on
    {
        juce::AudioBuffer<float> buf (2, 64);
        juce::MidiBuffer mb;
        mb.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
        proc.processBlock (buf, mb);
    }
    CHECK (waitFor ([&] { return (fake.at (0xD404) & 1) && (fake.at (0xD40B) & 1) && (fake.at (0xD412) & 1); }));
    pump (100);
    CHECK_FALSE (wroteBetween (fake, 0xD420, 0xD43F));   // nothing for a second SID that isn't there
}

TEST_CASE ("SID addresses: a mapping that can't be read falls back to D400,D420 and says so", "[plugin]")
{
    FakeC64U fake;
    fake.configs.clear();   // answers, but not the SID settings
    SidBridgeProcessor proc;
    connectTo (proc, fake);
    auto st = proc.bridge().status();
    CHECK (st.sidAddresses == "$D400, $D420");
    CHECK (st.sids == "Couldn't read the C64U's SID mapping (this C64U doesn't report its SID mapping): using $D400, $D420");
    CHECK (st.sidsProblem);
}

TEST_CASE ("SID addresses: typed lists are kept and checked; the old default becomes auto", "[plugin]")
{
    auto saved = [] (const char* bases) {
        auto t = BridgeSettings {}.toValueTree();
        t.setProperty ("bases", bases, nullptr);
        return BridgeSettings::fromValueTree (t).bases;
    };
    CHECK (BridgeSettings {}.bases == "auto");
    CHECK (saved ("D400,D420") == "auto");   // the old default, nearly always untouched
    CHECK (saved ("$D400, $D420") == "auto");
    CHECK (saved ("D400") == "D400");
    CHECK (saved ("D400,D420,D440") == "D400,D420,D440");

    {
        FakeC64U fake;   // two SIDs mapped, at D400 and D420
        SidBridgeProcessor proc;
        connectTo (proc, fake, "D400,D440");
        auto st = proc.bridge().status();
        CHECK (st.sidAddresses == "$D400, $D440");
        CHECK (st.sids == "Using $D400, $D440; the C64U has $D400 socket 1 (6581), $D420 socket 2 (6581); nothing is mapped at $D440");
        CHECK (st.sidsProblem);
    }
    {
        FakeC64U fake;
        fake.configs["SID%20Addressing"] = oneSocketAt ("$D400");
        SidBridgeProcessor proc;
        connectTo (proc, fake, "auto", "split");
        auto st = proc.bridge().status();
        CHECK (st.sids == "Found: $D400 socket 1 (6581); split needs two SIDs: playing poly");
        CHECK (st.sidsProblem);
    }
}

// ---------------------------------------------------------------- Voices 24 / 30

namespace {

std::string addressingOf (FakeC64U& fake, const char* item) { return fake.config ("SID%20Addressing", item); }

bool asShipped (FakeC64U& fake)   // the fake's own SID addressing: sockets at D400 / D420, no UltiSIDs
{
    return addressingOf (fake, "SID Socket 1 Address") == "$D400" && addressingOf (fake, "SID Socket 2 Address") == "$D420"
        && addressingOf (fake, "UltiSID 1 Address") == "Unmapped" && addressingOf (fake, "UltiSID 2 Address") == "Unmapped"
        && addressingOf (fake, "UltiSID Range Split") == "Off";
}

juce::String keyOf (FakeC64U& fake) { return "127.0.0.1:" + juce::String (fake.port); }

} // namespace

TEST_CASE ("Voices 24: the C64U plays 8 UltiSIDs while connected, and is put back afterwards", "[plugin]")
{
    CHECK (BridgeSettings {}.voices == "mapped");   // never without asking
    FakeC64U fake;
    {
        SidBridgeProcessor proc;
        connectTo (proc, fake, "auto", "poly", "24");
        auto st = proc.bridge().status();
        CHECK (st.sidAddresses == "$D400, $D420, $D440, $D460, $D480, $D4A0, $D4C0, $D4E0");
        CHECK_THAT (st.sids.toStdString(), ContainsSubstring ("24 voices: $D400 UltiSID 1.1, $D420 UltiSID 1.2, $D440 UltiSID 1.3"));
        CHECK_FALSE (st.sidsProblem);
        CHECK (waitFor ([&] { return proc.bridge().status().voices.size() == 24; }));
        CHECK (addressingOf (fake, "SID Socket 1 Address") == "Unmapped");
        CHECK (addressingOf (fake, "UltiSID Range Split") == "1/4 (A5,A6)");
        // what to put back is on file before anything changed
        CHECK (sidrestore::load (keyOf (fake)) == msid::ConfigItems { { "SID Socket 1 Address", "$D400" }, { "SID Socket 2 Address", "$D420" },
                                                                     { "UltiSID 1 Address", "Unmapped" }, { "UltiSID 2 Address", "Unmapped" },
                                                                     { "UltiSID Range Split", "Off" } });
        // 24 notes: every voice of the last SID part plays
        for (int n = 40; n < 64; ++n)
        {
            juce::AudioBuffer<float> buf (2, 64);
            juce::MidiBuffer mb;
            mb.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
            proc.processBlock (buf, mb);
        }
        CHECK (waitFor ([&] { return (fake.at (0xD4E4) & 1) && (fake.at (0xD4EB) & 1) && (fake.at (0xD4F2) & 1); }));

        auto s = proc.bridge().getSettings();   // Disconnect
        s.enabled = false;
        proc.bridge().setSettings (s);
        CHECK (waitFor ([&] { return asShipped (fake); }));
        CHECK (waitFor ([&] { return sidrestore::load (keyOf (fake)).empty(); }));   // cleared after the C64U took the put-back
    }
    {
        SidBridgeProcessor proc;   // and on quit
        connectTo (proc, fake, "auto", "poly", "24");
        CHECK (addressingOf (fake, "UltiSID Range Split") == "1/4 (A5,A6)");
    }
    CHECK (asShipped (fake));
    CHECK (sidrestore::load (keyOf (fake)).empty());
}

TEST_CASE ("Voices 30: the sockets and 8 UltiSIDs; back to the C64U's mapping puts it back", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "split", "30");
    auto st = proc.bridge().status();
    CHECK (st.sidAddresses == "$D440, $D460, $D480, $D4A0, $D4C0, $D4E0, $D500, $D520, $D540, $D560");
    CHECK_THAT (st.sids.toStdString(), ContainsSubstring ("30 voices: $D440 socket 1 (6581), $D460 socket 2 (6581), $D480 UltiSID 1.1"));
    CHECK (waitFor ([&] { return proc.bridge().status().voices.size() == 30; }));
    // split: one SID per channel, channel 10 plays the last one
    juce::AudioBuffer<float> buf (2, 64);
    juce::MidiBuffer mb;
    mb.addEvent (juce::MidiMessage::noteOn (10, 60, (juce::uint8) 100), 0);
    proc.processBlock (buf, mb);
    CHECK (waitFor ([&] { return (fake.at (0xD564) & 1) != 0; }));

    auto s = proc.bridge().getSettings();
    s.voices = "mapped";
    proc.bridge().setSettings (s);
    CHECK (waitFor ([&] { return proc.bridge().status().sidAddresses == "$D400, $D420"; }));
    CHECK (asShipped (fake));
}

TEST_CASE ("Voices: what a killed SIDwire changed is put back on the next connect", "[plugin]")
{
    FakeC64U fake;
    std::string body, error;
    REQUIRE (msid::getSidAddressing ("127.0.0.1", fake.port, "", body, error));
    auto settings = msid::multiSidSettings (msid::MultiSid::ultiSids);
    sidrestore::save (keyOf (fake), msid::configValues (body, settings));
    REQUIRE (msid::putSidAddressing ("127.0.0.1", fake.port, "", settings, error));   // ... and then it was killed
    {
        SidBridgeProcessor proc;   // now on the C64U's own mapping
        connectTo (proc, fake);
        CHECK (asShipped (fake));
        CHECK (proc.bridge().status().sidAddresses == "$D400, $D420");
        CHECK (sidrestore::load (keyOf (fake)).empty());
    }
    // killed again, and the next run wants 24 voices: it keeps the original values to put back
    sidrestore::save (keyOf (fake), msid::configValues (body, settings));
    REQUIRE (msid::putSidAddressing ("127.0.0.1", fake.port, "", settings, error));
    {
        SidBridgeProcessor proc;
        connectTo (proc, fake, "auto", "poly", "24");
        CHECK (proc.bridge().status().sidAddresses.startsWith ("$D400, $D420, $D440"));
    }
    CHECK (asShipped (fake));
}

TEST_CASE ("Voices: a value the C64U refuses puts everything back and plays its own mapping", "[plugin]")
{
    FakeC64U fake;
    fake.refuseItem = "UltiSID Range Split";   // the last one: the others were already set
    fake.refuseValue = "1/4 (A5,A6)";
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");
    auto st = proc.bridge().status();
    CHECK (st.sidAddresses == "$D400, $D420");
    CHECK (st.sidsProblem);
    CHECK_THAT (st.sids.toStdString(), ContainsSubstring ("Couldn't set up 24 voices (the C64U refused UltiSID Range Split = 1/4 (A5,A6)"));
    CHECK (asShipped (fake));
    CHECK (sidrestore::load (keyOf (fake)).empty());

    auto saved = BridgeSettings::fromValueTree ([] { BridgeSettings b; b.voices = "30"; return b.toValueTree(); }());
    CHECK (saved.voices == "30");
}

TEST_CASE ("Voices snapshot: 30 voices in split layout", "[.snapshot]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "split", "30");
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    for (int ch = 1; ch <= 10; ++ch)
        for (int k = 0; k < (ch % 3) + 1; ++k)
        {
            juce::AudioBuffer<float> buf (2, 64);
            juce::MidiBuffer mb;
            mb.addEvent (juce::MidiMessage::noteOn (ch, 40 + ch * 3 + k * 4, (juce::uint8) 100), 0);
            proc.processBlock (buf, mb);
        }
    auto shoot = [&] (const juce::String& path) {
        pump (400);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File out (path);
        out.deleteFile();
        juce::FileOutputStream os (out);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
    };
    auto base = juce::SystemStats::getEnvironmentVariable ("MSID_SNAPSHOT", "/tmp/sidwire.png");
    editor->showTab (SidBridgeEditor::Tab::play);
    shoot (base.replace (".png", "-30.png"));
    editor->showTab (SidBridgeEditor::Tab::setup);
    if (auto* more = dynamic_cast<juce::Button*> (findById (*ed, "more")))
        more->onClick();
    shoot (base.replace (".png", "-30-setup.png"));
}

// Voices 24 and 30 on a real C64U (MSID_HW_HOST): split layout, one note per channel, each heard
// on its own through the plugin's C64U audio; afterwards the C64U's SID addressing is as before.
TEST_CASE ("hardware: Voices 24 and 30 on the C64U", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    std::string before, error;
    REQUIRE (msid::getSidAddressing (hwHost.toStdString(), 80, "", before, error));
    auto items = msid::multiSidSettings (msid::MultiSid::withSockets);
    for (auto voices : { "24", "30" })
    {
        SidBridgeProcessor proc;
        const double hostRate = 48000.0;
        const int block = 512;
        proc.prepareToPlay (hostRate, block);
        BridgeSettings s;
        s.host = hwHost;
        s.hearC64 = true;
        s.layout = "split";
        s.voices = voices;
        proc.bridge().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
        std::printf ("Voices %s: %s via %s\n", voices, proc.bridge().status().sids.toRawUTF8(), proc.bridge().status().via.toRawUTF8());
        int sids = juce::String (voices).getIntValue() / 3;
        CHECK (juce::StringArray::fromTokens (proc.bridge().status().sidAddresses, ",", "").size() == sids);

        auto t0 = std::chrono::steady_clock::now();
        int b = 0;
        std::vector<float> out;
        auto run = [&] (double seconds, const juce::MidiBuffer& mb = {}) {
            int n = (int) (seconds * hostRate / block);
            for (int i = 0; i < n; ++i, ++b)
            {
                juce::AudioBuffer<float> buf (2, block);
                juce::MidiBuffer m (i == 0 ? mb : juce::MidiBuffer());
                proc.processBlock (buf, m);
                out.insert (out.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
                std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / hostRate)));
                if (i % 20 == 0)
                    pump (1);
            }
        };
        auto hz = [] (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); };
        run (1.5);   // the stream starts
        int heard = 0;
        for (int ch = 1; ch <= sids; ++ch)
        {
            int note = 45 + 3 * ch;
            juce::MidiBuffer on, off;
            on.addEvent (juce::MidiMessage::noteOn (ch, note, (juce::uint8) 110), 0);
            off.addEvent (juce::MidiMessage::noteOff (ch, note), 0);
            run (0.4, on);
            out.clear();
            run (0.5);
            run (0.3, off);
            // periodic at the note's period, and nothing like it a semitone away
            auto corr = [&] (double f) {
                int lag = (int) std::lround (hostRate / f);
                double a = 0, z = 0;
                for (size_t i = 0; i + (size_t) lag < out.size() / 2; ++i)
                {
                    a += out[i] * out[i + (size_t) lag];
                    z += out[i] * out[i];
                }
                return z > 0 ? a / z : 0.0;
            };
            double rms = 0;
            for (size_t i = 0; i < out.size() / 2; ++i) rms += out[i] * out[i];
            rms = std::sqrt (rms / (double) (out.size() / 2));
            double at = corr (hz (note)), off1 = corr (hz (note) * std::pow (2.0, 1.0 / 12));
            bool ok = rms > 0.005 && at > 0.8 && at > off1 + 0.1;
            heard += ok;
            std::printf ("  ch%-2d SID %-2d note %d (%.1f Hz): rms %.3f, periodic %.2f (a semitone up %.2f) %s\n",
                         ch, ch, note, hz (note), rms, at, off1, ok ? "ok" : "NOT HEARD");
        }
        CHECK (heard == sids);
    }
    std::string after;
    REQUIRE (msid::getSidAddressing (hwHost.toStdString(), 80, "", after, error));
    CHECK (msid::configValues (after, items) == msid::configValues (before, items));
    std::printf ("C64U SID addressing afterwards: %s\n", after == before ? "as before" : "CHANGED");
    CHECK (sidrestore::load (hwHost).empty());
}

// How a knob sweep (cutoff, every SID) delays notes with 6 vs 30 voices on a real C64U: the onset of
// a note in the plugin's C64U audio, counted from the block that sent it, sweeping and not.
TEST_CASE ("hardware: note delay during a knob sweep, 6 vs 30 voices", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    for (auto voices : { "mapped", "30" })
        for (bool sweep : { false, true })
        {
            SidBridgeProcessor proc;
            const double hostRate = 48000.0;
            const int block = 256;
            proc.prepareToPlay (hostRate, block);
            BridgeSettings s;
            s.host = hwHost;
            s.hearC64 = true;
            s.voices = voices;
            proc.bridge().setSettings (s);
            REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
            auto* cutoff = proc.apvts.getParameter ("cutoff");
            REQUIRE (cutoff != nullptr);
            auto t0 = std::chrono::steady_clock::now();
            int b = 0;
            std::vector<float> out;
            std::vector<size_t> sentAt;
            int blocks = (int) (12.0 * hostRate / block);
            double peakRate = 0;
            for (int i = 0; i < blocks; ++i, ++b)
            {
                juce::AudioBuffer<float> buf (2, block);
                juce::MidiBuffer mb;
                int phase = i % (int) (0.6 * hostRate / block);
                if (i > (int) (2.0 * hostRate / block) && i < blocks - (int) (0.5 * hostRate / block))   // after the stream has started
                {
                    if (phase == 0)
                    {
                        mb.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 110), 0);
                        sentAt.push_back (out.size());
                    }
                    else if (phase == (int) (0.15 * hostRate / block))
                        mb.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
                    if (sweep)
                        cutoff->setValueNotifyingHost (0.5f + 0.4f * (float) std::sin (i * 0.05));
                }
                proc.processBlock (buf, mb);
                for (int k = 0; k < block; ++k)
                    out.push_back (std::abs (buf.getSample (0, k)) + std::abs (buf.getSample (1, k)));
                std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / hostRate)));
                if (i % 8 == 0)
                {
                    pump (1);
                    peakRate = std::max (peakRate, proc.bridge().status().writesPerSec);
                }
            }
            std::vector<double> delays;
            for (auto at : sentAt)
                for (size_t k = at; k < out.size() && k < at + (size_t) (0.4 * hostRate); ++k)
                    if (out[k] > 0.05)
                    {
                        delays.push_back ((double) (k - at) / hostRate * 1000.0);
                        break;
                    }
            std::sort (delays.begin(), delays.end());
            auto pct = [&] (double p) { return delays.empty() ? -1.0 : delays[(size_t) (p * (double) (delays.size() - 1))]; };
            std::printf ("voices %-6s sweep %-3s: %zu/%zu notes heard, delay median %.1f ms, max %.1f ms; writes/s up to %.0f\n",
                         voices, sweep ? "yes" : "no", delays.size(), sentAt.size(), pct (0.5), pct (1.0), peakRate);
            CHECK (delays.size() == sentAt.size());
        }
}

namespace {
void setParam (SidBridgeProcessor& proc, const juce::String& id, float plain)
{
    auto* prm = proc.apvts.getParameter (id);
    REQUIRE (prm != nullptr);
    prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

void playNote (SidBridgeProcessor& proc, int note, bool on = true)
{
    juce::AudioBuffer<float> buf (2, 64);
    juce::MidiBuffer mb;
    mb.addEvent (on ? juce::MidiMessage::noteOn (1, note, (juce::uint8) 100) : juce::MidiMessage::noteOff (1, note), 0);
    proc.processBlock (buf, mb);
}

int freqAt (FakeC64U& fake, int base, int voice) { return fake.at (base + 7 * voice) | fake.at (base + 7 * voice + 1) << 8; }
} // namespace

TEST_CASE ("Effects: the panel's parameters play the C64U's 8 SIDs as layers and echo", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsAvailable; }));
    CHECK (proc.bridge().status().effectsInfo == "8 SIDs, 24 notes");

    setParam (proc, "fx_layers", 2);
    setParam (proc, "fx_layer2_transpose", 12);
    setParam (proc, "fx_echo_repeats", 1);
    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    auto info = "Layer 1: 4 SIDs, 12 notes" + dot + "Layer 2: 3 SIDs, 9 notes" + dot + "echo: 1 SID, 3 notes each";
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsInfo == info; }));
    auto st = proc.bridge().status();
    CHECK (st.voices[0].group == "Layer 1");
    CHECK (st.voices[12].group == "Layer 2");
    CHECK (st.voices[21].group == "Echo 1");

    playNote (proc, 60);
    // layer 1 on the first SID, layer 2 an octave up on its first ($D480), and the echo later ($D4E0)
    CHECK (waitFor ([&] { return (fake.at (0xD404) & 1) && freqAt (fake, 0xD400, 0) == msid::noteToSid (60); }));
    CHECK (waitFor ([&] { return (fake.at (0xD484) & 1) && freqAt (fake, 0xD480, 0) == msid::noteToSid (72); }));
    CHECK (waitFor ([&] { return (fake.at (0xD4E4) & 1) && freqAt (fake, 0xD4E0, 0) == msid::noteToSid (60); }, 3000));
    CHECK (fake.at (0xD4F8) % 16 == 8);   // the echo's volume: half of 15
    playNote (proc, 60, false);
    CHECK (waitFor ([&] { return (fake.at (0xD4E4) & 1) == 0; }, 3000));

    // back to no effects: one part on every SID again
    setParam (proc, "fx_layers", 1);
    setParam (proc, "fx_echo_repeats", 0);
    CHECK (waitFor ([&] { return proc.bridge().status().effectsInfo == "8 SIDs, 24 notes"; }));
}

TEST_CASE ("Effects: echo off with unison on: the tiles lose their Echo headings", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsAvailable; }));
    setParam (proc, "fx_unison_voices", 3);
    setParam (proc, "fx_echo_repeats", 2);
    REQUIRE (waitFor ([&] { return proc.bridge().status().voices.back().group == "Echo 2"; }));
    setParam (proc, "fx_echo_repeats", 0);
    CHECK (waitFor ([&] {
        auto st = proc.bridge().status();
        return std::all_of (st.voices.begin(), st.voices.end(), [] (const VoiceView& v) { return v.group.isEmpty(); });
    }));
}

TEST_CASE ("Effects: a change of layers and the note after it in one block: the note plays", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsAvailable; }));
    for (int round = 0; round < 5; ++round)
    {
        setParam (proc, "fx_layers", round % 2 == 0 ? 2.0f : 1.0f);   // releases what sounds ...
        playNote (proc, 60);                                          // ... but not this
        pump (150);
        CHECK ((fake.at (0xD404) & 1) == 1);
        playNote (proc, 60, false);
        pump (50);
    }
}

TEST_CASE ("voice tiles: a new heading alone repaints them", "[plugin]")
{
    ui::VoiceStrip strip;
    strip.setVoices ({ { "SID 1 \xc2\xb7 1", "C4", true, "Echo 1" } });
    strip.setVoices ({ { "SID 1 \xc2\xb7 1", "C4", true, {} } });   // echo off: the same note, no heading
    REQUIRE (strip.shown().size() == 1);
    CHECK (strip.shown()[0].group.isEmpty());
}

TEST_CASE ("a reconnect (Voices) keeps the preset that was chosen", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake);
    proc.setCurrentProgram (3);
    REQUIRE (waitFor ([&] { return proc.bridge().status().presetName == "Soft Pad"; }));
    auto s = proc.bridge().getSettings();
    s.voices = "24";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().sidAddresses.contains ("$D4E0"); }, 5000));
    pump (200);
    CHECK (proc.bridge().status().presetName == "Soft Pad");
    // a knob turned after the preset keeps its name, as it does without a reconnect
    setParam (proc, "cutoff", 300);
    pump (200);
    s.voices = "mapped";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return ! proc.bridge().status().sidAddresses.contains ("$D4E0"); }, 5000));
    pump (200);
    CHECK (proc.bridge().status().presetName == "Soft Pad");
}

TEST_CASE ("Effects: no panel with the C64U's own two SIDs", "[plugin]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake);
    setParam (proc, "fx_layers", 3);   // kept, not used
    pump (200);
    auto st = proc.bridge().status();
    CHECK_FALSE (st.effectsAvailable);
    CHECK (st.effectsInfo.isEmpty());
    CHECK (st.voices.size() == 6);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    editor->showTab (SidBridgeEditor::Tab::play);
    pump (200);
    auto* button = findById (*ed, "effects");
    REQUIRE (button != nullptr);
    CHECK_FALSE (button->isVisible());
}

TEST_CASE ("Effects snapshot: 24 voices, two layers and an echo", "[.snapshot]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");
    proc.setCurrentProgram (4);   // the README shot: a filtered preset, so the sweep has something to open
    REQUIRE (waitFor ([&] { return proc.bridge().status().presetName == "Resonant Sweep"; }));
    setParam (proc, "fx_layers", 2);
    setParam (proc, "fx_layer2_transpose", 12);
    setParam (proc, "fx_layer2_level", 70);
    setParam (proc, "fx_echo_repeats", 1);
    setParam (proc, "fx_unison_voices", 2);
    setParam (proc, "fx_drift", 30);
    setParam (proc, "fx_filter_env", 1);
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsInfo.contains ("Layer 2"); }));
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    editor->showTab (SidBridgeEditor::Tab::play);
    for (int n : { 48, 52, 55 })
        playNote (proc, n);
    pump (300);
    auto* button = dynamic_cast<juce::Button*> (findById (*ed, "effects"));
    REQUIRE (button != nullptr);
    REQUIRE (waitFor ([&] { pump (20); return button->isVisible(); }));
    button->onClick();
    auto shoot = [&] (const juce::String& path) {
        pump (400);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File out (path);
        out.deleteFile();
        juce::FileOutputStream os (out);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
    };
    auto base = juce::SystemStats::getEnvironmentVariable ("MSID_SNAPSHOT", "/tmp/sidwire.png");
    shoot (base.replace (".png", "-effects.png"));
    button->onClick();
    shoot (base.replace (".png", "-effects-closed.png"));
}

// The effects on a real C64U (Voices 24), heard in the plugin's C64U audio:
//   layers  a layer an octave up adds the 2nd harmonic a 50% pulse hasn't got
//   echo    repeats come a 1/8 apart (120 BPM: 250 ms), each quieter
//   sweep   a note starts brighter than it ends (harmonic centroid)
//   unison  3 detuned voices beat (the level wobbles), one voice doesn't
TEST_CASE ("hardware: effects on the C64U", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    SidBridgeProcessor proc;
    const double rate = 48000.0;
    const int block = 256;
    proc.prepareToPlay (rate, block);
    BridgeSettings s;
    s.host = hwHost;
    s.hearC64 = true;
    s.voices = "24";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsAvailable; }, 4000));

    auto t0 = std::chrono::steady_clock::now();
    long long b = 0;
    std::vector<float> out;
    // plays for `seconds`, the MIDI at the start; returns where the capture starts
    auto run = [&] (double seconds, std::vector<juce::MidiMessage> midi = {}) {
        size_t start = out.size();
        int n = (int) (seconds * rate / block);
        for (int i = 0; i < n; ++i, ++b)
        {
            juce::AudioBuffer<float> buf (2, block);
            juce::MidiBuffer mb;
            if (i == 0)
                for (auto& m : midi)
                    mb.addEvent (m, 0);
            proc.processBlock (buf, mb);
            for (int k = 0; k < block; ++k)
                out.push_back (buf.getSample (0, k) + buf.getSample (1, k));
            std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / rate)));
            if (i % 8 == 0)
                pump (1);
        }
        return start;
    };
    auto onset = [&] (size_t from) {
        for (size_t k = from; k < out.size(); ++k)
            if (std::abs (out[k]) > 0.02f)
                return k;
        return out.size();
    };
    auto rms = [&] (size_t a, double seconds) {
        size_t n = (size_t) (seconds * rate);
        double sum = 0;
        for (size_t k = a; k < a + n && k < out.size(); ++k)
            sum += out[k] * out[k];
        return std::sqrt (sum / (double) n);
    };
    auto mag = [&] (size_t a, double seconds, double f) {   // Goertzel, Hann window
        size_t n = (size_t) (seconds * rate);
        double w = 2 * juce::MathConstants<double>::pi * f / rate, c = 2 * std::cos (w), s1 = 0, s2 = 0;
        for (size_t k = 0; k < n && a + k < out.size(); ++k)
        {
            double hann = 0.5 - 0.5 * std::cos (2 * juce::MathConstants<double>::pi * (double) k / (double) n);
            double s0 = out[a + k] * hann + c * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        return std::sqrt (s1 * s1 + s2 * s2 - c * s1 * s2);
    };
    auto hz = [] (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); };
    auto on = [] (int n) { return juce::MidiMessage::noteOn (1, n, (juce::uint8) 110); };
    auto off = [] (int n) { return juce::MidiMessage::noteOff (1, n); };
    run (1.5);   // the stream starts

    // layers
    auto secondHarmonic = [&] {
        auto at = onset (run (1.0, { on (48) }));
        run (0.5, { off (48) });
        return mag (at + (size_t) (0.2 * rate), 0.5, hz (60)) / mag (at + (size_t) (0.2 * rate), 0.5, hz (48));
    };
    double plain = secondHarmonic();
    setParam (proc, "fx_layers", 2);
    setParam (proc, "fx_layer2_transpose", 12);
    run (0.3);
    double layered = secondHarmonic();
    std::printf ("layers: 2nd harmonic / fundamental %.3f alone, %.3f with a layer an octave up\n", plain, layered);
    CHECK (layered > plain * 4);
    setParam (proc, "fx_layers", 1);

    // echo
    setParam (proc, "fx_echo_repeats", 2);
    setParam (proc, "fx_echo_feedback", 50);
    run (0.3);
    auto e0 = onset (run (0.1, { on (60) }));
    run (1.1, { off (60) });
    double l0 = rms (e0, 0.08), l1 = rms (e0 + (size_t) (0.25 * rate), 0.08), l2 = rms (e0 + (size_t) (0.5 * rate), 0.08),
           gap = rms (e0 + (size_t) (0.17 * rate), 0.05), after = rms (e0 + (size_t) (0.85 * rate), 0.1);
    std::printf ("echo: note %.4f, gap %.4f, repeat 1 %.4f, repeat 2 %.4f, after %.4f\n", l0, gap, l1, l2, after);
    CHECK (l1 > gap * 2);
    CHECK (l2 > after * 2);
    CHECK (l1 < l0);
    CHECK (l2 < l1);
    setParam (proc, "fx_echo_repeats", 0);

    // filter sweep: a saw through a low lowpass, opened by each note
    setParam (proc, "waveform", 1.0f);      // saw
    setParam (proc, "filter_mode", 1.0f);   // lp
    setParam (proc, "cutoff", 40.0f);
    auto centroid = [&] (size_t a) {
        double num = 0, den = 0;
        for (int k = 1; k <= 24; ++k)
        {
            double m = mag (a, 0.1, hz (48) * k);
            num += k * m;
            den += m;
        }
        return num / den;
    };
    setParam (proc, "fx_filter_env", 1);
    setParam (proc, "fx_env_amount", 80);
    setParam (proc, "fx_env_decay", 500);
    run (0.3);
    auto f0 = onset (run (1.2, { on (48) }));
    run (0.5, { off (48) });
    double early = centroid (f0 + (size_t) (0.02 * rate)), late = centroid (f0 + (size_t) (0.9 * rate));
    std::printf ("sweep: harmonic centroid %.2f at the start, %.2f after 0.9 s\n", early, late);
    CHECK (early > late * 1.3);
    setParam (proc, "fx_filter_env", 0);
    setParam (proc, "waveform", 2.0f);      // pulse
    setParam (proc, "filter_mode", 0.0f);   // off

    // unison
    auto wobble = [&] {
        auto a = onset (run (1.2, { on (72) }));
        run (0.4, { off (72) });
        std::vector<double> env;
        for (double t = 0.2; t < 1.0; t += 0.01)
            env.push_back (rms (a + (size_t) (t * rate), 0.01));
        auto [lo, hi] = std::minmax_element (env.begin(), env.end());
        double mean = std::accumulate (env.begin(), env.end(), 0.0) / (double) env.size();
        return (*hi - *lo) / mean;
    };
    double one = wobble();
    setParam (proc, "fx_unison_voices", 3);
    setParam (proc, "fx_unison_spread", 30);
    run (0.3);
    double three = wobble();
    std::printf ("unison: level wobble %.2f with one voice, %.2f with three\n", one, three);
    CHECK (three > one * 3);
    setParam (proc, "fx_unison_voices", 1);
}

// The Unison voice mode with 6, 24 and 30 voices on a real C64U: one held note, then separate
// notes. Prints onset delay, level, clipping; MSID_WAV_DIR keeps the audio.
TEST_CASE ("hardware: unison voice mode with many SIDs", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    for (auto voices : { "mapped", "24", "30" })
    {
        SidBridgeProcessor proc;
        const double rate = 48000.0;
        const int block = 256;
        proc.prepareToPlay (rate, block);
        BridgeSettings s;
        s.host = hwHost;
        s.hearC64 = true;
        s.voices = voices;
        proc.bridge().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
        setParam (proc, "voice_mode", 2.0f);   // unison
        if (auto v = juce::SystemStats::getEnvironmentVariable ("MSID_VOLUME", {}); v.isNotEmpty())
            setParam (proc, "volume", v.getFloatValue());
        auto t0 = std::chrono::steady_clock::now();
        long long b = 0;
        std::vector<float> left, right;
        std::vector<size_t> sent;
        double peakRate = 0;
        auto run = [&] (double seconds, std::vector<juce::MidiMessage> midi = {}) {
            int n = (int) (seconds * rate / block);
            for (int i = 0; i < n; ++i, ++b)
            {
                juce::AudioBuffer<float> buf (2, block);
                juce::MidiBuffer mb;
                if (i == 0 && ! midi.empty())
                {
                    for (auto& m : midi)
                        mb.addEvent (m, 0);
                    if (midi.back().isNoteOn())
                        sent.push_back (left.size());
                }
                proc.processBlock (buf, mb);
                for (int k = 0; k < block; ++k)
                {
                    left.push_back (buf.getSample (0, k));
                    right.push_back (buf.getSample (1, k));
                }
                std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / rate)));
                if (i % 8 == 0)
                {
                    pump (1);
                    peakRate = std::max (peakRate, proc.bridge().status().writesPerSec);
                }
            }
        };
        run (2.0);   // the stream starts
        left.clear(); right.clear(); sent.clear();
        run (1.5, { juce::MidiMessage::noteOn (1, 48, (juce::uint8) 110) });
        run (0.6, { juce::MidiMessage::noteOff (1, 48) });
        for (int note : { 48, 52, 55, 60, 55, 52, 48, 43 })   // separate notes: each retriggers every voice
        {
            run (0.15, { juce::MidiMessage::noteOn (1, note, (juce::uint8) 110) });
            run (0.15, { juce::MidiMessage::noteOff (1, note) });
        }
        run (0.8);
        std::vector<double> delays;
        for (auto at : sent)
            for (size_t k = at; k < left.size() && k < at + (size_t) (0.3 * rate); ++k)
                if (std::abs (left[k]) + std::abs (right[k]) > 0.05)
                {
                    delays.push_back ((double) (k - at) / rate * 1000.0);
                    break;
                }
        float peak = 0;
        size_t clipped = 0;
        double sum = 0;
        for (size_t k = 0; k < left.size(); ++k)
        {
            float m = std::max (std::abs (left[k]), std::abs (right[k]));
            peak = std::max (peak, m);
            clipped += m > 0.98f;
            sum += left[k] * left[k];
        }
        std::printf ("voices %-6s %s\n  notes heard %zu/%zu, delays ms:", voices, proc.bridge().status().sids.toRawUTF8(), delays.size(), sent.size());
        for (auto d : delays)
            std::printf (" %.0f", d);
        std::printf ("\n  peak %.3f, clipped samples %zu, rms %.3f, writes/s up to %.0f, errors %d\n",
                     peak, clipped, std::sqrt (sum / (double) left.size()), peakRate, proc.bridge().status().errors);
        if (auto dir = juce::SystemStats::getEnvironmentVariable ("MSID_WAV_DIR", {}); dir.isNotEmpty())
        {
            juce::File f (dir + "/unison-" + juce::String (voices) + ".wav");
            f.deleteFile();
            juce::AudioBuffer<float> all (2, (int) left.size());
            all.copyFrom (0, 0, left.data(), (int) left.size());
            all.copyFrom (1, 0, right.data(), (int) right.size());
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
            auto w = juce::WavAudioFormat().createWriterFor (
                os, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (16));
            REQUIRE (w != nullptr);
            w->writeFromAudioSampleBuffer (all, 0, all.getNumSamples());
        }
    }
}

// Connect at 30 voices, switch to As mapped and back, quit: with the C64U's stream recorded from
// outside (listen.py), as the plugin can't hear its own connect. Prints when each step happened.
//   .venv/bin/python listen.py --seconds 14 --out x.wav & sidbridge-tests "hardware: Voices switch*"
TEST_CASE ("hardware: Voices switch, for an outside recording", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto stamp = [&] (const char* what) { std::printf ("%7.2f s  %s\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, what); };
    {
        SidBridgeProcessor proc;
        BridgeSettings s;
        s.host = hwHost;
        s.voices = "30";
        stamp ("connect at 30 voices");
        proc.bridge().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
        stamp ("connected");
        pump (2500);
        s.voices = "mapped";
        stamp ("switch to As mapped");
        proc.bridge().setSettings (s);
        pump (2500);
        s.voices = "30";
        stamp ("switch to 30 voices");
        proc.bridge().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.bridge().status().sidAddresses.contains ("$D560"); }, 8000));
        pump (2500);
        stamp ("quit");
    }
    stamp ("gone");
}

// With 30 voices a change of the filter mode / volume register ($18) on every SID at once added up
// to a full-scale thump: preset changes (LP -> HP -> off), effects changes, Silence and the first
// note after it. One SID's step peaks at about 0.28 on the C64U stream; none of these may go past
// about that, and a note after Silence must sound like the one before it.
TEST_CASE ("hardware: no thumps at 30 voices", "[.hardware]")
{
    auto hwHost = juce::SystemStats::getEnvironmentVariable ("MSID_HW_HOST", {});
    REQUIRE (hwHost.isNotEmpty());
    SidBridgeProcessor proc;
    const double rate = 48000.0;
    const int block = 256;
    proc.prepareToPlay (rate, block);
    BridgeSettings s;
    s.host = hwHost;
    s.hearC64 = true;
    s.voices = "30";
    proc.bridge().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.bridge().status().state == BridgeStatus::State::connected; }, 8000));
    REQUIRE (waitFor ([&] { return proc.bridge().status().effectsAvailable; }, 4000));
    auto t0 = std::chrono::steady_clock::now();
    long long b = 0;
    std::vector<float> out;
    auto run = [&] (double seconds, std::vector<juce::MidiMessage> midi = {}) {
        size_t start = out.size();
        int n = (int) (seconds * rate / block);
        for (int i = 0; i < n; ++i, ++b)
        {
            juce::AudioBuffer<float> buf (2, block);
            juce::MidiBuffer mb;
            if (i == 0)
                for (auto& m : midi)
                    mb.addEvent (m, 0);
            proc.processBlock (buf, mb);
            for (int k = 0; k < block; ++k)
                out.push_back (std::max (std::abs (buf.getSample (0, k)), std::abs (buf.getSample (1, k))));
            std::this_thread::sleep_until (t0 + std::chrono::microseconds ((long long) ((double) (b + 1) * block * 1e6 / rate)));
            if (i % 8 == 0)
                pump (1);
        }
        return start;
    };
    auto peak = [&] (size_t from) { return *std::max_element (out.begin() + (long) from, out.end()); };
    run (2.5);   // the stream starts, the SIDs come up
    struct Event { std::string what; float peak; bool idle; };
    std::vector<Event> events;
    auto idleEvent = [&] (const std::string& what, std::function<void()> act) {
        act();
        events.push_back ({ what, peak (run (0.8)), true });
    };
    for (int program : { 5, 6, 7, 0 })   // Pluck (LP), Noise Drum (HP), Organ (no filter), Square Lead (LP)
        idleEvent ("preset " + std::to_string (program), [&] { proc.setCurrentProgram (program); });
    idleEvent ("echo 3", [&] { setParam (proc, "fx_echo_repeats", 3); });
    idleEvent ("echo off, unison 3", [&] { setParam (proc, "fx_echo_repeats", 0); setParam (proc, "fx_unison_voices", 3); });
    auto a = run (0.6, { juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) });
    float before = peak (a);
    run (2.0, { juce::MidiMessage::noteOff (1, 60) });
    events.push_back ({ "a note", before, false });
    idleEvent ("Silence", [&] { proc.bridge().panic(); });
    auto c = run (0.6, { juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) });
    float after = peak (c);
    run (1.0, { juce::MidiMessage::noteOff (1, 60) });
    events.push_back ({ "the note after Silence", after, false });
    // under a held chord (3 SIDs sounding, unison): those SIDs take the new mode one at a time
    proc.setCurrentProgram (0);
    run (0.8);
    auto h = run (0.8, { juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), juce::MidiMessage::noteOn (1, 52, (juce::uint8) 100),
                         juce::MidiMessage::noteOn (1, 55, (juce::uint8) 100) });
    float chord = peak (h);
    proc.setCurrentProgram (7);   // Organ: no filter
    float changed = peak (run (0.8));
    run (1.0, { juce::MidiMessage::noteOff (1, 48), juce::MidiMessage::noteOff (1, 52), juce::MidiMessage::noteOff (1, 55) });
    auto o = run (0.8, { juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), juce::MidiMessage::noteOn (1, 52, (juce::uint8) 100),
                         juce::MidiMessage::noteOn (1, 55, (juce::uint8) 100) });
    float organ = peak (o);   // the chord in the new sound, played afresh
    run (1.0, { juce::MidiMessage::noteOff (1, 48), juce::MidiMessage::noteOff (1, 52), juce::MidiMessage::noteOff (1, 55) });
    events.push_back ({ "a held chord", chord, false });
    events.push_back ({ "a preset under it", changed, false });
    events.push_back ({ "that preset's chord", organ, false });
    for (auto& e : events)
        std::printf ("  %-24s peak %.3f\n", e.what.c_str(), e.peak);
    for (auto& e : events)
        if (e.idle)
        {
            INFO (e.what);
            CHECK (e.peak < 0.35f);
        }
    CHECK (after < before * 1.5f + 0.05f);
    CHECK (after > before * 0.5f);
    CHECK (changed < std::max (chord, organ) + 0.3f);
}

TEST_CASE ("Setup snapshot: More settings closed and open", "[.snapshot]")
{
    FakeC64U fake;
    SidBridgeProcessor proc;
    connectTo (proc, fake, "auto", "poly", "24");   // the README shot: Voices in use
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto* editor = dynamic_cast<SidBridgeEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    editor->showTab (SidBridgeEditor::Tab::setup);
    auto shoot = [&] (const juce::String& path) {
        pump (300);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File out (path);
        out.deleteFile();
        juce::FileOutputStream os (out);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
    };
    auto base = juce::SystemStats::getEnvironmentVariable ("MSID_SNAPSHOT", "/tmp/sidwire.png");
    shoot (base.replace (".png", "-setup-closed.png"));
    auto* more = dynamic_cast<juce::Button*> (findById (*ed, "more"));
    REQUIRE (more != nullptr);
    more->onClick();
    shoot (base.replace (".png", "-setup-open.png"));
}
