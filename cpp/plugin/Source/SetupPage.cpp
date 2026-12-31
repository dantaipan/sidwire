#include "SetupPage.h"
#include "LocalNetwork.h"
#include "Migration.h"

#include <msid/UsbSidTransport.h>

#include <cstring>
#include <set>

using namespace msid;
using namespace ui::colours;

namespace {
constexpr auto kInUse = " (in use by another app)";
constexpr auto kAudioOutLabel = "Audio output (for Stream C64U audio)";
const juce::String kArrow (juce::CharPointer_UTF8 (" \xe2\x86\x92 "));
const juce::String kDot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
} // namespace

std::function<bool()> SetupPage::usbsidAttached = [] { return ! UsbSidTransport::enumerate().empty(); };

SetupPage::SetupPage (SidBridgeProcessor& p) : proc (p)
{
    for (auto* c : { &c64, &keyboard, &playing })
        addAndMakeVisible (*c);
    c64.setStep (1, false);
    keyboard.setStep (2, false);
    playing.setStep (3, false, "(optional)");

    for (auto* l : { &addressLabel, &passwordLabel, &basesLabel, &viaLabel, &videoLabel, &voicesLabel, &arpByLabel, &bendByLabel, &profileLabel, &notePortLabel,
                     &encoderPortLabel, &layoutLabel, &targetLabel, &presetsLabel, &themeLabel })
    {
        l->setFont (ui::font (ui::type::small));
        l->setColour (juce::Label::textColourId, dim);
        l->setBorderSize ({});
        addAndMakeVisible (*l);
    }
    for (auto* l : { &findText, &c64Info, &mappings, &presetsName })
    {
        l->setFont (ui::font (ui::type::small));
        l->setColour (juce::Label::textColourId, soft);
        l->setJustificationType (l == &presetsName ? juce::Justification::centredLeft : juce::Justification::topLeft);
        l->setBorderSize ({ 2, 2, 2, 2 });
        addAndMakeVisible (*l);
    }

    // 1: C64 Ultimate
    host.setComponentID ("host");
    host.setTextToShowWhenEmpty ("192.168.x.x", label);
    password.setPasswordCharacter ((juce::juce_wchar) 0x2022);
    password.setTextToShowWhenEmpty ("none", label);
    bases.setTextToShowWhenEmpty ("Auto", label);
    for (auto* t : { &host, &password, &bases })
    {
        t->setFont (ui::font (ui::type::body));
        t->setColour (juce::TextEditor::textColourId, bright);   // set before the window's look and feel arrives
        t->setIndents (10, 8);
        t->onReturnKey = [this] { pushSettings(); };
        t->onFocusLost = [this] { pushSettings(); };
        addAndMakeVisible (*t);
    }
    find.setComponentID ("find");
    find.setTooltip ("Search your network for C64 Ultimates (about 3 seconds)");
    find.getProperties().set ("border", (int) selBorder.getARGB());
    find.setColour (juce::TextButton::buttonColourId, selBg);
    find.setColour (juce::TextButton::textColourOffId, selText);
    find.onClick = [this] { startFind(); };
    addAndMakeVisible (find);
    more.setComponentID ("more");
    more.getProperties().set ("border", (int) selBorder.getARGB());
    more.setColour (juce::TextButton::buttonColourId, selBg);
    more.setColour (juce::TextButton::textColourOffId, selText);
    more.onClick = [this] { showMore = ! showMore; showMoreState(); resized(); };
    showMoreState();
    more.setTooltip ("Network password, SID addresses, DMA or HTTP, PAL or NTSC");
    addAndMakeVisible (more);
    via.setComponentID ("via");
    via.onChange = [this] (int) { pushSettings(); };
    video.onChange = [this] (int) { pushSettings(); };
    midiOutBox.setComponentID ("midiOut");
    midiOutBox.setTooltip ("The MIDI port of your USBSID-Pico: SIDwire plays it with notes and CCs, and reads its CC map when connecting.");
    midiOutBox.onChange = [this] { pushSettings(); };
    addChildComponent (midiOutBox);
    via.setTooltip ("DMA needs \"Ultimate DMA Service\" on in the C64U's Network Settings; without it SIDwire uses HTTP by itself. USB plays USBSID-Pico boards: the address field then holds board serials (empty = every board). MIDI plays one USBSID-Pico through its MIDI port.");
    addAndMakeVisible (via);
    addAndMakeVisible (video);
    voices.setComponentID ("voices");
    voices.onChange = [this] (int) { pushSettings(); };
    voices.setTooltip ("As mapped: the SIDs the C64U's own settings map, 3 voices each.\n"
                       "24 voices: SIDwire splits the C64U's two UltiSIDs into 8 SIDs (the sockets are left out).\n"
                       "30 voices: the same, plus the real chips in the sockets.\n"
                       "For 24 and 30 SIDwire changes the C64U's SID Addressing while it is connected. It doesn't "
                       "save the change, and puts the old settings back when it disconnects or quits.");
    addAndMakeVisible (voices);
    arpBy.setComponentID ("arpBy");
    arpBy.onChange = [this] (int) { pushSettings(); };
    arpBy.setTooltip ("The board arpeggiates the held notes on its first channel; SIDwire sends rate, pattern, octaves and MIDI clock. Layers, unison and effects do not apply.");
    addChildComponent (arpBy);
    bendBy.setComponentID ("bendBy");
    bendBy.onChange = [this] (int) { pushSettings(); };
    bendBy.setTooltip ("The raw pitch bend goes to the board, which applies its own bend range (2 semitones unless the patch says otherwise).");
    addChildComponent (bendBy);
    connectButton.onClick = [this] {
        auto s = proc.bridge().getSettings();
        s.enabled = ! s.enabled;
        proc.bridge().setSettings (s);
    };
    addAndMakeVisible (connectButton);

    // 2: keyboard
    profileBox.setComponentID ("profile");
    profileBox.setTooltip ("Controller profile: what your keyboard's knobs, pads and buttons do");
    profileBox.onChange = [this] {
        if (profileBox.getSelectedId() == kCmdOpenProfiles)
        {
            Profiles::prepareUserDir().revealToUser();
            fillProfiles();
            return;
        }
        pushSettings();
    };
    notePort.setComponentID ("notePort");
    encoderPort.setComponentID ("encoderPort");
    notePort.setTooltip ("Open a keyboard directly (lowest latency in the standalone app). While set, MIDI from the host is ignored.");
    encoderPort.setTooltip ("A second input for knobs and buttons, e.g. a DAW / Mackie port. Auto = the one named in the profile.");
    for (auto* c : { &profileBox, &notePort, &encoderPort })
    {
        if (c != &profileBox)
            c->onChange = [this] { pushSettings(); };
        addAndMakeVisible (*c);
    }
    openFolder.onClick = [] { Profiles::prepareUserDir().revealToUser(); };
    addAndMakeVisible (openFolder);

    // 3: how you play
    layout.onChange = [this] (int) { pushSettings(); };
    target.setComponentID ("target");
    target.onChange = [this] (int) { pushSettings(); };
    target.setTooltip ("In split layout: which SID the controls-port knobs and the pads change");
    targetMany.setComponentID ("targetMany");
    targetMany.setTooltip ("In split layout: which SID the controls-port knobs and the pads change");
    targetMany.onChange = [this] { pushSettings(); };
    for (auto* c : std::initializer_list<juce::Component*> { &layout, &target })
        addAndMakeVisible (*c);
    addChildComponent (targetMany);
    loadPresets.onClick = [this] { choosePresetsFile(); };
    builtinPresets.onClick = [this] {
        auto s = proc.bridge().getSettings();
        s.presetsFile = {};
        proc.bridge().setSettings (s);
    };
    addAndMakeVisible (loadPresets);
    addAndMakeVisible (builtinPresets);

    themeBox.setComponentID ("theme");
    themeBox.setTooltip ("Colours of the SIDwire window. Every copy of SIDwire on this Mac (the app and the plug-ins) uses the same theme.");
    for (int i = 0; i < (int) ui::palettes().size(); ++i)
        themeBox.addItem (ui::palettes()[(size_t) i].name, i + 1);
    for (int i = 0; i < (int) ui::palettes().size(); ++i)
        if (ui::palettes()[(size_t) i].name == ui::palette().name)
            themeBox.setSelectedId (i + 1, juce::dontSendNotification);
    themeBox.onChange = [this] {
        if (auto id = themeBox.getSelectedId(); id > 0 && themeBox.getText() != ui::palette().name)
            ui::chooseTheme (themeBox.getText());   // the window rebuilds itself in the new colours
    };
    addAndMakeVisible (themeBox);

    audioOut.setComponentID ("audioOutput");
    audioOutLabel.setComponentID ("audioOutputLabel");
    audioOut.setTooltip ("Your audio interface: where Stream C64U audio plays. SIDwire makes no other sound: the C64U does.");
    audioOut.onChange = [this] {
        auto* dm = standalone::deviceManager();
        auto i = audioOut.getSelectedId() - 1;
        if (dm == nullptr || i < 0 || i >= (int) audioChoices.size())
            return;
        auto choice = audioChoices[(size_t) i];
        auto error = audioout::open (*dm, choice);
        fillAudioOutputs();   // shows what is open now: the previous output, if this one failed
        audioOutLabel.setText (error.isEmpty() ? kAudioOutLabel : choice.device + " didn't open: " + error,
                               juce::dontSendNotification);
    };
    audioOutLabel.setFont (ui::font (ui::type::small));
    audioOutLabel.setColour (juce::Label::textColourId, dim);
    audioOutLabel.setBorderSize ({});
    bool standaloneApp = standalone::deviceManager() != nullptr;
    addChildComponent (audioOutLabel);
    addChildComponent (audioOut);
    audioOutLabel.setVisible (standaloneApp);
    audioOut.setVisible (standaloneApp);
    if (standaloneApp)
        fillAudioOutputs();

    footnote.setComponentID ("footnote");
    footnote.setButtonText ("Made with JUCE" + kDot + "About SIDwire");
    footnote.setTooltip ("Version, and how SIDwire and JUCE are licensed");
    footnote.getProperties().set ("border", 0);
    footnote.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    footnote.setColour (juce::TextButton::textColourOffId, label);
    footnote.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    footnote.onClick = [this] { if (onAbout) onAbout(); };
    addAndMakeVisible (footnote);

    oldInstall.setComponentID ("oldInstall");
    oldInstall.setButtonText ("Old SID Bridge still installed: show it");
    oldInstall.setTooltip ("SIDwire used to be called SID Bridge. Delete the old SID Bridge app and plug-ins: "
                           "with both installed, your DAW may load the wrong one.");
    oldInstall.setColour (juce::TextButton::textColourOffId, warn);
    oldInstall.getProperties().set ("border", (int) warn.withAlpha (0.6f).getARGB());
    oldInstall.onClick = [this] {
        for (auto& f : oldBundles)
            if (f.exists())
            {
                f.revealToUser();
                break;
            }
    };
    addChildComponent (oldInstall);
    checkOldInstall();

    startPlaying.setComponentID ("startPlaying");
    startPlaying.setButtonText (juce::String ("Start playing") + juce::String (juce::CharPointer_UTF8 (" \xe2\x86\x92")));
    startPlaying.setColour (juce::TextButton::buttonColourId, on);
    startPlaying.setColour (juce::TextButton::textColourOffId, onText);
    startPlaying.getProperties().set ("border", (int) on.getARGB());
    startPlaying.onClick = [this] { if (onStartPlaying) onStartPlaying(); };
    addChildComponent (startPlaying);
    openLanSettings.setComponentID ("openLanSettings");
    openLanSettings.setColour (juce::TextButton::buttonColourId, selBg);
    openLanSettings.setColour (juce::TextButton::textColourOffId, selText);
    openLanSettings.getProperties().set ("border", (int) selBorder.getARGB());
    openLanSettings.setTooltip ("Opens System Settings at Privacy & Security: Local Network is in its list");
    openLanSettings.onClick = [] { localnet::openSettings(); };
    addChildComponent (openLanSettings);

    loadSettings();
}

SetupPage::~SetupPage() = default;

void SetupPage::checkOldInstall()
{
    oldBundles = migration::oldBundles();
    if (oldInstall.isVisible() != ! oldBundles.isEmpty())
    {
        oldInstall.setVisible (! oldBundles.isEmpty());
        resized();
    }
}

void SetupPage::fillAudioOutputs()
{
    auto* dm = standalone::deviceManager();
    if (dm == nullptr || audioOut.isPopupActive())
        return;
    audioChoices = audioout::choices (*dm);
    const audioout::Choice current { dm->getCurrentAudioDeviceType(), dm->getAudioDeviceSetup().outputDeviceName };
    bool severalTypes = false;
    for (auto& c : audioChoices)
        severalTypes |= c.type != audioChoices.front().type;
    audioOut.clear (juce::dontSendNotification);
    int selected = 0;
    for (size_t i = 0; i < audioChoices.size(); ++i)
    {
        if (severalTypes && (i == 0 || audioChoices[i].type != audioChoices[i - 1].type))
            audioOut.addSectionHeading (audioChoices[i].type);   // Windows: "Windows Audio", "ASIO"
        audioOut.addItem (audioChoices[i].device, (int) i + 1);
        if (audioChoices[i] == current)
            selected = (int) i + 1;
    }
    audioOut.setSelectedId (selected, juce::dontSendNotification);
    audioOut.setTextWhenNothingSelected (audioChoices.empty() ? "No audio outputs" : "Choose an output");
}

juce::String SetupPage::notesNoneLabel() const
{
    if (! proc.bridge().isStandalone())
        return "From the host / app";
    auto open = proc.bridge().openNotesPort();
    if (open.isNotEmpty())
        return "Auto: " + open;
    auto busy = proc.bridge().busyPorts();
    return busy.isEmpty() ? juce::String ("Auto (from the profile)") : "Auto: " + busy[0] + kInUse;
}

// ---------------------------------------------------------------- settings

void SetupPage::fillPortBox (juce::ComboBox& box, const juce::String& noneLabel, const juce::String& current)
{
    box.clear (juce::dontSendNotification);
    box.addItem (noneLabel, 1);
    int id = 2, selected = 1;
    auto busy = proc.bridge().busyPorts();
    for (auto& d : juce::MidiInput::getAvailableDevices())
    {
        box.addItem (busy.contains (d.name) ? d.name + kInUse : d.name, id);
        if (d.name == current)
            selected = id;
        ++id;
    }
    if (current.isNotEmpty() && selected == 1)   // saved port not present right now: keep it listed
    {
        box.addItem (current + " (not connected)", id);
        selected = id;
    }
    box.setSelectedId (selected, juce::dontSendNotification);
}

juce::String SetupPage::portFrom (const juce::ComboBox& box) const
{
    if (box.getSelectedId() <= 1)
        return {};
    auto shown = box.getText();
    for (auto* suffix : { " (not connected)", kInUse })
        if (shown.endsWith (suffix))
            return shown.dropLastCharacters ((int) std::strlen (suffix));
    return shown;
}

void SetupPage::showSidCount (int sids)
{
    if (sids == sidsShown)
        return;
    sidsShown = sids;
    // two SIDs: "Split ch1 / ch2" and Both / SID 1 / SID 2 chips; more: a list of them all
    layout.chip (1).setButtonText (sids > 2 ? "Split ch1" + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x93")) + juce::String (sids) : juce::String ("Split ch1 / ch2"));
    targetMany.clear (juce::dontSendNotification);
    targetMany.addItem ("All SIDs", 1);
    for (int i = 1; i <= sids; ++i)
        targetMany.addItem ("SID " + juce::String (i) + " (channel " + juce::String (i) + ")", i + 1);
    auto t = proc.bridge().getSettings().knobsTarget;
    targetMany.setSelectedId (juce::jlimit (0, sids, t) + 1, juce::dontSendNotification);
    target.setSelected (juce::jlimit (0, 2, t));
    target.setVisible (sids <= 2);
    targetMany.setVisible (sids > 2);
}

void SetupPage::fillOutputBox (juce::ComboBox& box, const juce::String& current)
{
    box.clear (juce::dontSendNotification);
    box.addItem ("Choose a MIDI port", 1);
    int id = 2, selected = 1;
    for (auto& d : juce::MidiOutput::getAvailableDevices())
    {
        box.addItem (d.name, id);
        if (d.name == current)
            selected = id;
        ++id;
    }
    if (current.isNotEmpty() && selected == 1)   // saved port not present right now: keep it listed
    {
        box.addItem (current + " (not connected)", id);
        selected = id;
    }
    box.setSelectedId (selected, juce::dontSendNotification);
}

void SetupPage::loadSettings()
{
    auto s = proc.bridge().getSettings();
    applyMode (s.transport);
    host.setText (usbMode ? s.usbSerials : s.host, false);
    password.setText (s.password, false);
    bases.setText (s.bases.equalsIgnoreCase ("auto") ? juce::String() : s.bases, false);   // empty = auto
    via.setSelected (s.transport == "midi" ? 3 : s.transport == "usbsid" ? 2 : s.transport == "http" ? 1 : 0);
    fillOutputBox (midiOutBox, s.midiOutPort);
    knownOutPorts.clear();
    for (auto& d : juce::MidiOutput::getAvailableDevices())
        knownOutPorts.add (d.name);
    video.setSelected (s.video == "NTSC" ? 1 : 0);
    layout.setSelected (s.layout == "split" ? 1 : 0);
    voices.setSelected (s.voices == "24" ? 1 : s.voices == "30" ? 2 : 0);
    bases.setEnabled (s.voices == "mapped");
    arpBy.setSelected (s.arpBy == "board" ? 1 : 0);
    bendBy.setSelected (s.bendBy == "board" ? 1 : 0);
    target.setSelected (juce::jlimit (0, 2, s.knobsTarget));
    targetMany.setSelectedId (s.knobsTarget + 1, juce::dontSendNotification);
    fillPortBox (notePort, notesNoneLabel(), s.notePort);
    fillPortBox (encoderPort, "Auto (from the profile)", s.encoderPort);
    fillProfiles();
    knownPorts.clear();
    for (auto& d : juce::MidiInput::getAvailableDevices())
        knownPorts.add (d.name);
}

void SetupPage::pushSettings()
{
    auto s = proc.bridge().getSettings();   // keeps what this page doesn't show
    if (! midiMode)   // the box is hidden then
        (usbMode ? s.usbSerials : s.host) = host.getText().trim();   // what the box showed, before a mode change
    s.password = password.getText();
    s.bases = bases.getText().trim().isEmpty() ? juce::String ("auto") : bases.getText().trim();
    s.transport = via.selected() == 3 ? "midi" : via.selected() == 2 ? "usbsid" : via.selected() == 1 ? "http" : "dma";
    s.midiOutPort = portFrom (midiOutBox);
    s.video = video.selected() == 1 ? "NTSC" : "PAL";
    s.layout = layout.selected() == 1 ? "split" : "poly";
    s.voices = voices.selected() == 1 ? "24" : voices.selected() == 2 ? "30" : "mapped";
    bases.setEnabled (s.voices == "mapped");
    s.arpBy = arpBy.selected() == 1 ? "board" : "sidwire";
    s.bendBy = bendBy.selected() == 1 ? "board" : "sidwire";
    s.knobsTarget = sidsShown > 2 ? juce::jmax (0, targetMany.getSelectedId() - 1) : target.selected();
    s.notePort = portFrom (notePort);
    s.encoderPort = portFrom (encoderPort);
    if (auto id = selectedProfile(); id.isNotEmpty())
        s.profile = id;
    proc.bridge().setSettings (s);
}

juce::String SetupPage::selectedProfile() const
{
    auto i = profileBox.getSelectedId() - 1;
    return i >= 0 && i < (int) shownProfiles.size() ? shownProfiles[(size_t) i].id : juce::String();
}

void SetupPage::fillProfiles()
{
    auto list = Profiles::list();
    auto current = proc.bridge().getSettings().profile;
    profileBox.clear (juce::dontSendNotification);
    int selected = 0;
    for (size_t i = 0; i < list.size(); ++i)
    {
        profileBox.addItem (list[i].name + (list[i].origin == "built-in" ? "" : "  (yours)"), (int) i + 1);
        profileBox.setItemEnabled ((int) i + 1, list[i].error.isEmpty());
        if (list[i].id == current)
            selected = (int) i + 1;
    }
    if (selected == 0 && current.isNotEmpty())
    {
        ProfileEntry missing;
        missing.id = current;
        missing.name = current + " (missing)";
        list.push_back (missing);
        profileBox.addItem (missing.name, (int) list.size());
        selected = (int) list.size();
    }
    profileBox.addSeparator();
    profileBox.addItem ("Open profiles folder...", kCmdOpenProfiles);
    profileBox.setSelectedId (selected, juce::dontSendNotification);
    shownProfiles = std::move (list);
}

void SetupPage::refreshPorts()
{
    juce::StringArray outs;
    for (auto& d : juce::MidiOutput::getAvailableDevices())
        outs.add (d.name);
    if (outs != knownOutPorts && ! midiOutBox.isPopupActive())
    {
        knownOutPorts = outs;
        fillOutputBox (midiOutBox, proc.bridge().getSettings().midiOutPort);
    }
    juce::StringArray now;
    for (auto& d : juce::MidiInput::getAvailableDevices())
        now.add (d.name);
    if (now == knownPorts || notePort.isPopupActive() || encoderPort.isPopupActive())
        return;
    knownPorts = now;
    auto s = proc.bridge().getSettings();
    fillPortBox (notePort, notesNoneLabel(), s.notePort);
    fillPortBox (encoderPort, "Auto (from the profile)", s.encoderPort);
}

void SetupPage::choosePresetsFile()
{
    auto start = proc.bridge().getSettings().presetsFile;
    chooser = std::make_unique<juce::FileChooser> ("Presets file (.toml)",
                                                   start.isNotEmpty() ? juce::File (start) : juce::File::getSpecialLocation (juce::File::userHomeDirectory),
                                                   "*.toml");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc) {
                              if (auto f = fc.getResult(); f != juce::File())
                              {
                                  auto s = proc.bridge().getSettings();
                                  s.presetsFile = f.getFullPathName();
                                  proc.bridge().setSettings (s);
                              }
                          });
}

// ---------------------------------------------------------------- finding the C64U

void SetupPage::autoFindIfNeeded()
{
    auto s = proc.bridge().getSettings();
    if (s.transport != "usbsid" && s.transport != "midi" && ! s.setupDone && s.host.trim().isEmpty() && ! proc.bridge().findState().running)
    {
        autoUse = true;
        startFind();
    }
}

void SetupPage::visibilityChanged()
{
    if (! isVisible())
        usbsidProbed = false;
}

// USB boards are set up under "More settings": open it once when one is attached
void SetupPage::openForUsbsid()
{
    if (usbsidSeen || usbsidProbed || ! isVisible())
        return;
    usbsidProbed = true;
    if (! usbsidAttached())
        return;
    usbsidSeen = true;
    showMore = true;
    resized();
}

// card 1 asks for other things over USB than over the network
void SetupPage::applyMode (const juce::String& transport)
{
    const bool usb = transport == "usbsid", midi = transport == "midi";
    if (usb == usbMode && midi == midiMode)
        return;
    usbMode = usb;
    midiMode = midi;
    const auto s = proc.bridge().getSettings();
    c64.setHeading (usb || midi ? "Your USBSID-Pico" : "Your C64 Ultimate");
    addressLabel.setText (midi ? "MIDI output port" : usb ? "Board serials" : "Address", juce::dontSendNotification);
    host.setTextToShowWhenEmpty (usb ? "empty = every board" : "192.168.x.x", label);
    host.setText (usb ? s.usbSerials : s.host, false);
    host.repaint();
    host.setVisible (! midi);
    midiOutBox.setVisible (midi);
    find.setVisible (! usb && ! midi);
    foundButtons.clear();
    found.clear();
    findText.setText (midi ? "Plays notes and CCs over the board's MIDI port. When connecting, SIDwire reads the board's CC map."
                      : usb ? "Plays over USB, no network needed. Leave the serials empty to use every attached board."
                            : "Press Find to search your network, or type the address shown in the C64U's network menu.",
                      juce::dontSendNotification);
    const bool audio = standalone::deviceManager() != nullptr && ! usb && ! midi;   // only the C64U streams audio
    audioOutLabel.setVisible (audio);
    audioOut.setVisible (audio);
    resized();
}

void SetupPage::startFind()
{
    proc.bridge().startFind();
    findWasRunning = true;
    showFound (proc.bridge().findState());
}

void SetupPage::useDevice (const FoundDevice& d)
{
    host.setText (d.ip, false);
    auto s = proc.bridge().getSettings();
    s.host = d.ip;
    s.enabled = true;
    proc.bridge().setSettings (s);
    if (d.locked)
    {
        showMore = true;   // it needs the network password
        resized();
        password.grabKeyboardFocus();
    }
}

void SetupPage::showFound (const BridgeController::FindState& f)
{
    bool changed = f.found != found;
    found = f.found;
    if (changed)
    {
        foundButtons.clear();
        for (auto& d : found)
        {
            auto b = std::make_unique<juce::TextButton>();
            b->setButtonText (juce::String (d.hostname.empty() ? d.ip : d.hostname) + "   " + juce::String (d.ip)
                              + (d.locked ? juce::String ("  (password protected)") : kDot + "firmware " + juce::String (d.firmware)));
            b->setComponentID ("found:" + juce::String (d.ip));
            b->onClick = [this, d] { useDevice (d); };
            addAndMakeVisible (*b);
            foundButtons.push_back (std::move (b));
        }
        resized();
    }
    if (f.running)
        findText.setText ("Searching your network... " + juce::String (f.progress) + "%", juce::dontSendNotification);
    else if (f.finished && found.empty() && f.lanBlocked)
        findText.setText ("Nothing found: " + localnet::hint(), juce::dontSendNotification);
    else if (f.finished && found.empty())
        findText.setText ("No C64 Ultimate found. Is it on this network, with Web Remote Control on "
                          "(C64U menu > Network Settings)? You can also type its address.", juce::dontSendNotification);
    else if (f.finished)
        findText.setText ("Found on your network:", juce::dontSendNotification);
    else
        findText.setText ("Press Find to search your network, or type the address shown in the C64U's network menu.",
                          juce::dontSendNotification);
    find.setEnabled (! f.running);
}

// ---------------------------------------------------------------- refresh / layout

void SetupPage::refresh (const BridgeStatus& st)
{
    if (++ticks % 15 == 0)
    {
        refreshPorts();
        checkOldInstall();
        fillAudioOutputs();
        if (! notePort.isPopupActive() && notePort.getItemText (0) != notesNoneLabel())
            notePort.changeItemText (1, notesNoneLabel());
        if (! profileBox.isPopupActive())
        {
            auto key = [] (const std::vector<ProfileEntry>& l) {
                juce::StringArray k;
                for (auto& e : l)
                    if (e.origin.isNotEmpty())
                        k.add (e.id + "|" + e.name);
                return k;
            };
            if (key (Profiles::list()) != key (shownProfiles) || selectedProfile() != proc.bridge().getSettings().profile)
                fillProfiles();
        }
    }
    applyMode (proc.bridge().getSettings().transport);
    auto f = proc.bridge().findState();
    if (! usbMode && ! midiMode)
        showFound (f);
    if (findWasRunning && f.finished)
    {
        findWasRunning = false;
        int usable = 0;
        for (auto& d : f.found)
            usable += d.locked ? 0 : 1;
        if (! usbMode && ! midiMode && autoUse && f.found.size() == 1 && usable == 1 && host.getText().trim().isEmpty())
            useDevice (f.found[0]);   // first run, exactly one: just use it
        autoUse = false;
    }

    auto s = proc.bridge().getSettings();
    const auto& address = usbMode ? s.usbSerials : s.host;
    if (! host.hasKeyboardFocus (true) && host.getText().trim() != address)
        host.setText (address, false);
    if (usbMode && st.state == BridgeStatus::State::connected)   // reconnects keep the last count
    {
        std::set<int> sids;
        for (auto& v : st.voices)
            sids.insert (v.base);
        showSidCount (juce::jmax (2, (int) sids.size(), s.knobsTarget));
    }
    bool connected = st.state == BridgeStatus::State::connected;
    c64.setStep (1, connected);
    keyboard.setStep (2, connected);
    openForUsbsid();
    connectButton.setButtonText (s.enabled ? "Disconnect" : "Connect");
    showMoreState();

    juce::String info;
    info << "Sending via " << (st.via.isEmpty() ? juce::String ("-") : st.via) << "\n"
         << "Writes / s " << (int) st.writesPerSec << kDot << "errors " << st.errors;
    if (st.audio.isNotEmpty())
        info << "\n" << st.audio;
    c64Info.setText (info, juce::dontSendNotification);

    // one line per thing controlled: "Cutoff: CC16 ctl, CC74"
    juce::StringArray targets;
    std::map<juce::String, juce::StringArray> triggers;
    for (auto port : { Port::Controls, Port::Notes })
        for (auto& c : st.profile.controls)
            if (c.port == port)
            {
                auto t = c.param.empty() ? "action:" + juce::String (c.action) : "param:" + juce::String (c.param);
                targets.addIfNotAlreadyThere (t);
                triggers[t].add (shortTrigger (c));
            }
    juce::StringArray params, actions;
    for (int i = 0; i < kNumParams; ++i)
        if (targets.contains ("param:" + juce::String (paramName ((Param) i))))
            params.add ("param:" + juce::String (paramName ((Param) i)));
    for (auto& t : targets)
        if (t.startsWith ("action:"))
            actions.add (t);
    juce::String map;
    for (auto& t : params)
        map << BridgeController::targetName (t) << ": " << triggers[t].joinIntoString (", ") << "\n";
    for (auto& t : actions)
        map << BridgeController::targetName (t) << ": " << triggers[t].joinIntoString (", ") << "\n";
    if (! st.profile.ignoreChannels.empty())
        map << "Notes on channel " << st.profile.ignoreChannels[0] << ": never played\n";
    if (map.isEmpty())
        map = "Nothing mapped yet: right-click a knob on the Play tab to MIDI learn it.";
    mappings.setText ("What this profile does\n" + map, juce::dontSendNotification);

    auto presetsFile = s.presetsFile;
    presetsName.setText (presetsFile.isEmpty() ? "Built-in (" + juce::String ((int) proc.bridge().presets().size()) + ")"
                                               : juce::File (presetsFile).getFileName(),
                         juce::dontSendNotification);
    builtinPresets.setEnabled (presetsFile.isNotEmpty());

    bool nowReady = connected;
    bool blocked = ! connected && st.lanBlocked;
    readyTitle = connected ? juce::String ("Ready to play") : blocked ? localnet::headline() : juce::String ("Not connected yet");
    readyLine = connected ? "Connected to " + (midiMode ? s.midiOutPort : usbMode ? juce::String ("your USBSID-Pico") : s.host) + ". "
                              + (midiMode && st.ccMap.isNotEmpty() ? st.ccMap + ". " : juce::String())
                              + "Play a key: the voices light up on the Play tab."
              : blocked   ? localnet::whatToDo()
                          : st.message.isNotEmpty() ? st.message
                          : juce::String (midiMode ? "Choose the USBSID-Pico's MIDI port and press Connect."
                                          : usbMode ? "Plug in a USBSID-Pico and press Connect." : "Enter your C64U's address or press Find.");
    if (blocked != lanBlocked)
    {
        lanBlocked = blocked;
        openLanSettings.setVisible (blocked);
    }
    if (st.notice.isNotEmpty())
        readyLine << "   ! " << st.notice;
    if (connected && st.sidsProblem)
        readyLine << "   ! " << st.sids;
    if (connected && st.sidAddresses.isNotEmpty())
        showSidCount (juce::StringArray::fromTokens (st.sidAddresses, ",", "").size());
    auto basesHint = s.voices != "mapped" ? (connected && st.sidAddresses.isNotEmpty() ? "Set by Voices (" + st.sidAddresses + ")" : juce::String ("Set by Voices"))
                   : connected && st.sidAddresses.isNotEmpty() ? "Auto (" + st.sidAddresses + ")" : juce::String ("Auto");
    if (basesHint != bases.getTextToShowWhenEmpty())
        bases.setTextToShowWhenEmpty (basesHint, label);
    bases.setTooltip ("Empty = Auto: the SIDs the C64U has mapped (sockets with real chips, UltiSIDs). "
                      "Or type addresses, e.g. D400,D420."
                      + (connected && st.sids.isNotEmpty() ? "\n" + st.sids : juce::String()));
    if (nowReady != ready)
    {
        ready = nowReady;
        startPlaying.setVisible (ready);
    }
    repaint (getLocalBounds().removeFromBottom (80));
}

void SetupPage::paint (juce::Graphics& g)
{
    auto bar = getLocalBounds().reduced (20, 0).removeFromBottom (76).withTrimmedBottom (16).toFloat();
    g.setColour (ready ? readyBg : panel);
    g.fillRoundedRectangle (bar, 12.0f);
    g.setColour (ready ? readyBorder : border);
    g.drawRoundedRectangle (bar.reduced (0.5f), 12.0f, 1.0f);
    auto r = bar.toNearestInt().reduced (16, 10);
    auto dot = r.removeFromLeft (10).withSizeKeepingCentre (10, 10).toFloat();
    g.setColour (ready ? on : warn);
    g.fillEllipse (dot);
    r.removeFromLeft (12);
    if (ready || lanBlocked)
        r.removeFromRight (180);
    g.setColour (bright);
    g.setFont (ui::font (ui::type::lead, true));
    g.drawText (readyTitle, r.removeFromTop (r.getHeight() / 2), juce::Justification::bottomLeft);
    g.setColour (ready ? readyText : dim);
    g.setFont (ui::font (ui::type::small));
    g.drawFittedText (readyLine, r, juce::Justification::topLeft, 1, 1.0f);
}

void SetupPage::showMoreState()
{
    more.setButtonText (showMore ? juce::String ("Fewer settings") : juce::String ("More settings"));
    more.getProperties().set ("disclosure", showMore ? -1 : 1);   // a chevron: down to open, up to close
    more.repaint();
}

void SetupPage::resized()
{
    auto r = getLocalBounds().reduced (20, 16);
    auto bar = r.removeFromBottom (60);
    startPlaying.setBounds (bar.removeFromRight (180).reduced (10, 10));
    openLanSettings.setBounds (startPlaying.getBounds());
    r.removeFromBottom (12);
    int w = (r.getWidth() - 24) / 3;
    c64.setBounds (r.removeFromLeft (w));
    r.removeFromLeft (12);
    keyboard.setBounds (r.removeFromLeft (w));
    r.removeFromLeft (12);
    playing.setBounds (r);

    auto place = [] (juce::Rectangle<int>& c, juce::Label& l, juce::Component& comp, int h = 34) {
        l.setBounds (c.removeFromTop (16));
        c.removeFromTop (4);
        comp.setBounds (c.removeFromTop (h));
        c.removeFromTop (10);
    };

    // 1
    auto c = c64.content();
    addressLabel.setBounds (c.removeFromTop (16));
    c.removeFromTop (4);
    auto row = c.removeFromTop (36);
    if (! usbMode && ! midiMode)
    {
        find.setBounds (row.removeFromRight (76));
        row.removeFromRight (6);
    }
    host.setBounds (row);
    midiOutBox.setBounds (row.withHeight (34));
    c.removeFromTop (8);
    auto bottom = c.removeFromBottom (34);
    connectButton.setBounds (bottom);
    c.removeFromBottom (10);
    if (! showMore)
    {
        findText.setBounds (c.removeFromTop (foundButtons.empty() ? 52 : 20));
        for (auto& b : foundButtons)
        {
            b->setVisible (c.getHeight() >= 40);
            b->setBounds (c.removeFromTop (40));
            c.removeFromTop (4);
        }
        c.removeFromTop (4);
        more.setBounds (c.removeFromTop (30));
        c64Info.setBounds (c.removeFromBottom (56));
        for (auto* comp : std::initializer_list<juce::Component*> { &passwordLabel, &password, &basesLabel, &bases, &viaLabel, &via, &videoLabel, &video,
                                                                    &voicesLabel, &voices, &arpByLabel, &arpBy, &bendByLabel, &bendBy })
            comp->setVisible (false);
        findText.setVisible (true);
        c64Info.setVisible (true);
    }
    else
    {
        findText.setVisible (false);
        c64Info.setVisible (false);
        for (auto& b : foundButtons)
            b->setVisible (false);
        more.setBounds (c.removeFromTop (30));
        c.removeFromTop (8);
        for (auto* comp : std::initializer_list<juce::Component*> { &viaLabel, &via, &videoLabel, &video })
            comp->setVisible (true);
        for (auto* comp : std::initializer_list<juce::Component*> { &passwordLabel, &password, &basesLabel, &bases, &voicesLabel, &voices })
            comp->setVisible (! usbMode && ! midiMode);
        if (! usbMode && ! midiMode)
        {
            place (c, passwordLabel, password);
            place (c, basesLabel, bases);
            place (c, voicesLabel, voices, 30);
        }
        place (c, viaLabel, via, 30);
        place (c, videoLabel, video, 30);
        // label left of its chips: two stacked label rows would not fit the card
        for (auto* comp : std::initializer_list<juce::Component*> { &arpByLabel, &arpBy, &bendByLabel, &bendBy })
            comp->setVisible (midiMode);
        if (midiMode)
        {
            auto rowBy = [&c] (juce::Label& l, juce::Component& chips) {
                auto strip = c.removeFromTop (30);
                l.setBounds (strip.removeFromLeft (76));
                chips.setBounds (strip);
                c.removeFromTop (6);
            };
            rowBy (arpByLabel, arpBy);
            rowBy (bendByLabel, bendBy);
        }
    }

    // 2
    c = keyboard.content();
    place (c, profileLabel, profileBox);
    place (c, notePortLabel, notePort);
    place (c, encoderPortLabel, encoderPort);
    openFolder.setBounds (c.removeFromBottom (32));
    c.removeFromBottom (8);
    mappings.setBounds (c);

    // 3
    c = playing.content();
    place (c, layoutLabel, layout, 30);
    place (c, targetLabel, target, 30);
    targetMany.setBounds (target.getBounds());
    presetsLabel.setBounds (c.removeFromTop (16));
    c.removeFromTop (4);
    auto prow = c.removeFromTop (32);
    builtinPresets.setBounds (prow.removeFromRight (74));
    prow.removeFromRight (6);
    loadPresets.setBounds (prow.removeFromRight (90));
    prow.removeFromRight (6);
    presetsName.setBounds (prow);
    c.removeFromTop (14);
    if (audioOut.isVisible())
        place (c, audioOutLabel, audioOut);
    place (c, themeLabel, themeBox);
    auto foot = playing.getBounds().reduced (6, 8);
    footnote.setBounds (foot.removeFromBottom (24));
    oldInstall.setBounds (foot.removeFromBottom (30).reduced (10, 0));
}
