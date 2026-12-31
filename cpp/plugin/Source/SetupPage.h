// The Setup tab: 1 your C64 Ultimate (address + Find), 2 your keyboard (profile, ports),
// 3 how you play. A "Ready to play" bar with "Start playing" once connected.
#pragma once

#include "AudioOutputs.h"
#include "PluginProcessor.h"
#include "StandaloneHooks.h"
#include "Ui.h"

class SetupPage : public juce::Component
{
public:
    explicit SetupPage (SidBridgeProcessor&);
    ~SetupPage() override;

    void refresh (const BridgeStatus&);
    /// First run: search the network by itself when no address is set yet.
    void autoFindIfNeeded();
    /// Is a USBSID-Pico attached? "More settings" opens by itself on the first yes, probed once per Setup open. Tests replace it.
    static std::function<bool()> usbsidAttached;
    std::function<void()> onStartPlaying;
    std::function<void()> onAbout;

    void resized() override;
    void visibilityChanged() override;
    void paint (juce::Graphics&) override;

private:
    void showMoreState();   // the More / Fewer settings button's text and chevron
    void loadSettings();
    void pushSettings();
    void fillPortBox (juce::ComboBox&, const juce::String& noneLabel, const juce::String& current);
    juce::String portFrom (const juce::ComboBox&) const;
    void refreshPorts();
    void fillProfiles();
    juce::String selectedProfile() const;
    void startFind();
    void openForUsbsid();
    void applyMode (const juce::String& transport);   // card 1 for USBSID-Pico boards (usbsid, midi) or a C64 Ultimate
    void fillOutputBox (juce::ComboBox&, const juce::String& current);   // MIDI outputs, for transport midi
    void showFound (const BridgeController::FindState&);
    void useDevice (const msid::FoundDevice&);
    void choosePresetsFile();

    SidBridgeProcessor& proc;
    ui::Card c64 { "Your C64 Ultimate" }, keyboard { "Your keyboard" }, playing { "How you play" };

    // 1: C64 Ultimate
    juce::Label addressLabel { {}, "Address" }, passwordLabel { {}, "Network password" }, basesLabel { {}, "SID addresses" },
                viaLabel { {}, "Send via" }, videoLabel { {}, "Video" }, voicesLabel { {}, "Voices" }, findText, c64Info;
    juce::TextEditor host, password, bases;
    juce::ComboBox midiOutBox;   // instead of host in transport midi
    juce::TextButton find { "Find" }, more, connectButton;
    std::vector<std::unique_ptr<juce::TextButton>> foundButtons;
    std::vector<msid::FoundDevice> found;
    ui::Segmented via { { "DMA", "HTTP", "USB", "MIDI" } }, video { { "PAL", "NTSC" } };
    // 24 / 30: SIDwire splits the C64U's UltiSIDs into 8 SIDs while connected (BridgeSettings::voices)
    ui::Segmented voices { { "As mapped", "24 voices", "30 voices" } };
    // transport midi: who arpeggiates and who applies pitch bend (BridgeSettings::arpBy, bendBy)
    juce::Label arpByLabel { {}, "Arpeggio" }, bendByLabel { {}, "Pitch bend" };
    ui::Segmented arpBy { { "SIDwire", "USBSID-Pico" } }, bendBy { { "SIDwire", "USBSID-Pico" } };
    bool showMore = false, findWasRunning = false, autoUse = false;
    bool usbsidSeen = false;
    bool usbMode = false;    // transport usbsid
    bool midiMode = false;   // transport midi
    bool usbsidProbed = false;   // probe runs once each time Setup opens

    // 2: keyboard
    juce::Label profileLabel { {}, "Profile" }, notePortLabel { {}, "Notes in" }, encoderPortLabel { {}, "Controls in" }, mappings;
    juce::ComboBox profileBox, notePort, encoderPort;
    juce::TextButton openFolder { "Open profiles folder" };
    std::vector<ProfileEntry> shownProfiles;
    juce::StringArray knownPorts, knownOutPorts;

    // 3: how you play
    juce::Label layoutLabel { {}, "Layout" }, targetLabel { {}, "Knobs and pads change" },
                presetsLabel { {}, "Presets" }, presetsName;
    ui::Segmented layout { { "Poly", "Split ch1 / ch2" } }, target { { "Both SIDs", "SID 1", "SID 2" } };
    juce::ComboBox targetMany;   // instead of target when more than two SIDs play
    int sidsShown = 2;           // SIDs in use, as target / targetMany and the split label show them
    void showSidCount (int sids);
    juce::TextButton loadPresets { "Load file..." }, builtinPresets { "Built-in" };
    // standalone app only: where the streamed C64U audio plays
    juce::Label audioOutLabel { {}, "Audio output (for Stream C64U audio)" };   // or why an output didn't open
    juce::ComboBox audioOut;
    std::vector<audioout::Choice> audioChoices;   // the menu's items, by item ID - 1
    void fillAudioOutputs();
    juce::String notesNoneLabel() const;

    // the window's colours
    juce::Label themeLabel { {}, "Theme" };
    juce::ComboBox themeBox;

    juce::TextButton footnote;   // "Made with JUCE · About SIDwire"
    // old "SID Bridge" bundles (from before the rename) still installed: offer to show them
    juce::TextButton oldInstall;
    juce::Array<juce::File> oldBundles;
    void checkOldInstall();

    // ready bar
    juce::TextButton startPlaying { "Start playing" };
    juce::TextButton openLanSettings { "Open Settings" };   // macOS Local Network privacy blocks this app
    bool lanBlocked = false;
    juce::String readyTitle, readyLine;
    bool ready = false;
    int ticks = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    static constexpr int kCmdOpenProfiles = 10001;
};
