// The SIDwire window: a header (Play / Setup tabs, connection status, Stream C64U audio,
// Silence) over the Play or the Setup page. Opens on Setup until it has connected once.
//
// The editor itself is a frame around an EditorContent. Components pick up some theme colours
// when they are made, so choosing a theme in Setup rebuilds the content (in every open window).
#pragma once

#include "About.h"
#include "PlayPage.h"
#include "PluginProcessor.h"
#include "SetupPage.h"
#include "Ui.h"

class EditorContent : public juce::Component, private juce::Timer
{
public:
    explicit EditorContent (SidBridgeProcessor&);
    ~EditorContent() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;

    enum class Tab { play, setup };
    static constexpr int kWidth = 960, kHeight = 680;
    void showTab (Tab);
    Tab currentTab() const { return tab; }
    void showAbout();
    void checkForUpdates();
    bool isUpdateShowing() const { return updatePanel.isVisible(); }
    const juce::String& updateHeadline() const { return updatePanel.headline(); }
    bool isAboutShowing() const { return about.isVisible(); }
    PlayPage& playPage() { return play; }

private:
    void timerCallback() override;
    /// The standalone app plays notes from the Mac's keys while Play shows (and no text field has them).
    bool typingActive() const;

    SidBridgeProcessor& proc;
    juce::TextButton title, playTab { "Play" }, setupTab { "Setup" }, statusPill;
    juce::ToggleButton stream { "Stream C64U audio" };
    ui::RightClickable<juce::TextButton> silence;
    PlayPage play;
    SetupPage setup;
    AboutPanel about;
    UpdatePanel updatePanel;
    juce::SharedResourcePointer<updates::UpdateChecker> updateChecker;
    Tab tab = Tab::setup;
    BridgeStatus shown;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorContent)
};

class SidBridgeEditor : public juce::AudioProcessorEditor, private juce::ChangeListener
{
public:
    explicit SidBridgeEditor (SidBridgeProcessor&);
    ~SidBridgeEditor() override;

    void resized() override;

    using Tab = EditorContent::Tab;
    void showTab (Tab t) { content->showTab (t); }
    Tab currentTab() const { return content->currentTab(); }
    void showAbout() { content->showAbout(); }
    /// Ask GitHub now; the answer appears over the window.
    void checkForUpdates() { content->checkForUpdates(); }
    bool isUpdateShowing() const { return content->isUpdateShowing(); }
    const juce::String& updateHeadline() const { return content->updateHeadline(); }
    bool isAboutShowing() const { return content->isAboutShowing(); }
    PlayPage& playPage() { return content->playPage(); }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;   // the theme changed
    void makeContent (std::optional<Tab>);

    SidBridgeProcessor& proc;
    ui::LookAndFeel laf;
    juce::TooltipWindow tooltips { this, 600 };
    juce::SharedResourcePointer<ui::ThemeEvents> themeEvents;
    std::unique_ptr<EditorContent> content;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SidBridgeEditor)
};
