#include "PluginEditor.h"

using namespace ui::colours;

namespace {
const juce::String kDot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
}

// ---------------------------------------------------------------- frame

SidBridgeEditor::SidBridgeEditor (SidBridgeProcessor& p)
    : AudioProcessorEditor (p), proc (p)
{
    ui::loadSavedTheme();   // another copy of SIDwire may have changed it since
    laf.applyPalette();
    setLookAndFeel (&laf);
    themeEvents->addChangeListener (this);
    makeContent ({});
    setSize (EditorContent::kWidth, EditorContent::kHeight);
}

SidBridgeEditor::~SidBridgeEditor()
{
    themeEvents->removeChangeListener (this);
    content.reset();
    setLookAndFeel (nullptr);
}

void SidBridgeEditor::makeContent (std::optional<Tab> tab)
{
    content.reset();   // before the new one is made: both would talk to the bridge
    content = std::make_unique<EditorContent> (proc);
    if (tab)
        content->showTab (*tab);
    addAndMakeVisible (*content);
    content->setBounds (getLocalBounds());
    tooltips.toFront (false);
}

void SidBridgeEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    auto tab = content->currentTab();
    laf.applyPalette();
    makeContent (tab);
    sendLookAndFeelChange();
}

void SidBridgeEditor::resized()
{
    if (content != nullptr)
        content->setBounds (getLocalBounds());
}

// ---------------------------------------------------------------- contents

EditorContent::EditorContent (SidBridgeProcessor& p)
    : proc (p), play (p), setup (p)
{
    title.setComponentID ("title");
    title.setTooltip ("About SIDwire");
    title.getProperties().set ("border", 0);
    title.setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    title.setColour (juce::TextButton::textColourOffId, juce::Colours::transparentBlack);   // the title is painted
    title.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    title.onClick = [this] { showAbout(); };
    addAndMakeVisible (title);

    playTab.setComponentID ("tab:play");
    setupTab.setComponentID ("tab:setup");
    for (auto* t : { &playTab, &setupTab })
    {
        t->getProperties().set ("border", 0);
        t->setColour (juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        t->setColour (juce::TextButton::buttonOnColourId, selBg);
        t->getProperties().set ("borderOn", (int) selBorder.getARGB());   // outlined when selected, like chips
        t->setColour (juce::TextButton::textColourOffId, dim);
        addAndMakeVisible (*t);
    }
    playTab.onClick = [this] { showTab (Tab::play); };
    setupTab.onClick = [this] { showTab (Tab::setup); };

    statusPill.setComponentID ("status");
    statusPill.setTooltip ("Connection. Click for Setup.");
    statusPill.onClick = [this] { showTab (Tab::setup); };
    statusPill.setColour (juce::TextButton::buttonColourId, panel);
    statusPill.getProperties().set ("border", (int) panel.getARGB());
    statusPill.getProperties().set ("padLeft", 18);
    addAndMakeVisible (statusPill);

    stream.setComponentID ("stream");
    stream.setColour (juce::ToggleButton::textColourId, headerDim);
    // the switch's usual tracks vanish into a header of (nearly) the same colour, as in C64
    auto nearHeader = [] (juce::Colour c) {
        auto d = [] (juce::uint8 a, juce::uint8 b) { return std::abs ((int) a - (int) b); };
        return d (c.getRed(), headerBg.getRed()) + d (c.getGreen(), headerBg.getGreen()) + d (c.getBlue(), headerBg.getBlue()) < 60;
    };
    if (nearHeader (border))     // off
        stream.setColour (juce::ToggleButton::tickDisabledColourId, field);
    if (nearHeader (switchOn))   // on: the theme's "on" green
        stream.setColour (juce::ToggleButton::tickColourId, on);
    stream.setTooltip ("Play the C64U's own audio out of SIDwire, streamed over the network (adds about 30-40 ms). "
                       "The C64U streams to one app at a time, so this takes the stream over from any other.");
    stream.onClick = [this] {
        auto s = proc.bridge().getSettings();
        s.hearC64 = stream.getToggleState();
        proc.bridge().setSettings (s);
    };
    addAndMakeVisible (stream);

    silence.setComponentID ("silence");
    silence.setButtonText ("Silence");
    silence.setTooltip ("Stop every note on the C64 now (volume comes back with the next note). Right-click: MIDI learn.");
    // white with the header's colour as its text, in every theme: it stands out on any header
    silence.setColour (juce::TextButton::buttonColourId, juce::Colours::white);
    silence.setColour (juce::TextButton::textColourOffId, headerBg);
    silence.getProperties().set ("border", (int) juce::Colours::white.getARGB());
    silence.onClick = [this] { proc.bridge().panic(); };
    silence.onRightClick = [this] { play.learnMenu ("action:panic", silence); };
    addAndMakeVisible (silence);

    play.onGoToSetup = [this] { showTab (Tab::setup); };
    setup.onStartPlaying = [this] { showTab (Tab::play); };
    setup.onAbout = [this] { showAbout(); };
    about.onClose = [this] { about.setVisible (false); };
    about.onCheckForUpdates = [this] { checkForUpdates(); };
    addChildComponent (about);
    updatePanel.onClose = [this] { updatePanel.setVisible (false); };
    addChildComponent (updatePanel);
    addChildComponent (play);
    addChildComponent (setup);

    setSize (EditorContent::kWidth, EditorContent::kHeight);
    if (proc.bridge().isStandalone())
        setWantsKeyboardFocus (true);   // keys reach the page even when nothing in it has focus
    showTab (proc.bridge().getSettings().setupDone ? Tab::play : Tab::setup);
    timerCallback();
    startTimerHz (15);
}

EditorContent::~EditorContent()
{
    stopTimer();
}

void EditorContent::showAbout()
{
    about.setVisible (true);
    about.toFront (true);
}

void EditorContent::checkForUpdates()
{
    updateChecker->check (true);
}

void EditorContent::showTab (Tab t)
{
    if (t != Tab::play)
        play.releaseTyping();
    tab = t;
    play.setVisible (t == Tab::play);
    setup.setVisible (t == Tab::setup);
    playTab.setToggleState (t == Tab::play, juce::dontSendNotification);
    setupTab.setToggleState (t == Tab::setup, juce::dontSendNotification);
    if (t == Tab::setup)
        setup.autoFindIfNeeded();
}

void EditorContent::timerCallback()
{
    if (auto o = updateChecker->takeOutcome())
    {
        about.setUpdateStatus (o->error.isNotEmpty() ? o->error
                               : o->offer ? "SIDwire " + o->release->version.trimCharactersAtStart ("vV") + " is available."
                                          : "Up to date (" + updates::currentVersion() + ").");
        if (o->offer || o->manual)   // automatic checks only speak up when there's something new
        {
            about.setVisible (false);
            updatePanel.show (*o);
            updatePanel.setVisible (true);
            updatePanel.toFront (true);
        }
    }
    shown = proc.bridge().status();
    auto s = proc.bridge().getSettings();
    juce::String pill;
    switch (shown.state)
    {
        case BridgeStatus::State::connected:
            pill = "Connected" + kDot + (s.transport == "usbsid" ? juce::String ("USBSID-Pico")
                                         : s.transport == "midi" ? s.midiOutPort : s.host.trim()) + kDot
                 + (s.transport == "usbsid" ? "USB" : s.transport == "midi" ? "MIDI" : shown.via.startsWith ("DMA") ? "DMA" : "HTTP");
            break;
        case BridgeStatus::State::retrying:  pill = "Can't reach " + (s.transport == "usbsid" ? juce::String ("USBSID-Pico")
                                                                    : s.transport == "midi" ? s.midiOutPort : s.host.trim()); break;
        case BridgeStatus::State::lockedOut: pill = "In use by another bridge"; break;
        case BridgeStatus::State::idle:      pill = "Not connected"; break;
    }
    statusPill.setButtonText (pill);
    // the standalone window keeps the keyboard focus inside SIDwire's content while Play shows
    // (at launch it sits on the window itself, which would swallow the keys)
    if (proc.bridge().isStandalone() && tab == Tab::play && isShowing() && ! about.isVisible() && ! updatePanel.isVisible())
        if (auto* peer = getPeer(); peer != nullptr && peer->isFocused())
            if (auto* f = getCurrentlyFocusedComponent(); f == nullptr || (f != this && ! isParentOf (f)))
                grabKeyboardFocus();
    stream.setToggleState (s.hearC64, juce::dontSendNotification);
    stream.setVisible (s.transport != "usbsid" && s.transport != "midi");   // only the C64U streams audio
    if (tab == Tab::play)
        play.refresh (shown, s.setupDone);
    else
        setup.refresh (shown);
    repaint (statusPill.getBounds().expanded (2));
}

bool EditorContent::typingActive() const
{
    return proc.bridge().isStandalone() && tab == Tab::play && ! about.isVisible() && ! updatePanel.isVisible()
        && dynamic_cast<juce::TextEditor*> (getCurrentlyFocusedComponent()) == nullptr;
}

bool EditorContent::keyPressed (const juce::KeyPress& k)
{
    return typingActive() && play.typingKeyPressed (k);
}

bool EditorContent::keyStateChanged (bool)
{
    return typingActive() && play.typingKeysChanged();
}

void EditorContent::paint (juce::Graphics& g)
{
    g.fillAll (bg);
    g.setColour (headerBg);
    g.fillRect (0, 0, getWidth(), 56);
    g.setColour (headerText);
    g.setFont (ui::font (ui::type::title, true));
    g.drawText ("SIDwire", 20, 0, 120, 56, juce::Justification::centredLeft);
    auto tabs = playTab.getBounds().getUnion (setupTab.getBounds()).expanded (3).toFloat();
    g.setColour (panel);
    g.fillRoundedRectangle (tabs, 8.0f);
    g.setColour (divider);
    g.fillRect (0, 56, getWidth(), 1);
}

void EditorContent::paintOverChildren (juce::Graphics& g)
{
    // the status dot inside the pill
    auto b = statusPill.getBounds();
    juce::Colour dot = shown.state == BridgeStatus::State::connected ? on
                     : shown.state == BridgeStatus::State::retrying ? err
                     : shown.state == BridgeStatus::State::lockedOut ? warn : label;
    g.setColour (dot);
    g.fillEllipse ((float) b.getX() + 12.0f, (float) b.getCentreY() - 4.0f, 8.0f, 8.0f);
}

void EditorContent::resized()
{
    auto head = getLocalBounds().removeFromTop (56).reduced (20, 0);
    title.setBounds (head.removeFromLeft (120).reduced (0, 10));
    head.removeFromLeft (10);
    auto tabs = head.removeFromLeft (150).withSizeKeepingCentre (150, 30);
    playTab.setBounds (tabs.removeFromLeft (75));
    setupTab.setBounds (tabs);
    silence.setBounds (head.removeFromRight (90).withSizeKeepingCentre (90, 32));
    head.removeFromRight (16);
    stream.setBounds (head.removeFromRight (172).withSizeKeepingCentre (172, 32));
    head.removeFromRight (12);
    int pillW = juce::jmin (300, head.getWidth());
    statusPill.setBounds (head.removeFromRight (pillW).withSizeKeepingCentre (pillW, 32));
    auto body = getLocalBounds().withTrimmedTop (57);
    play.setBounds (body);
    setup.setBounds (body);
    about.setBounds (getLocalBounds());
    updatePanel.setBounds (getLocalBounds());
}
