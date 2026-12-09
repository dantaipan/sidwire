// The Play tab: preset bar, the sound in four sections (oscillator, filter, envelope, output),
// the voices, the keyboard. Right-click a knob, filter / waveform button, preset arrow or Silence for MIDI learn.
#pragma once

#include "Keyboard.h"
#include "PluginProcessor.h"
#include "Ui.h"

class PlayPage : public juce::Component, private juce::MidiKeyboardState::Listener
{
public:
    explicit PlayPage (SidBridgeProcessor&);
    ~PlayPage() override;

    /// Editor timer: status, parameters -> buttons, badges, banner.
    void refresh (const BridgeStatus&, bool setupDone);
    std::function<void()> onGoToSetup;
    /// Right-click menu for a learnable target (also used for Silence in the header).
    void learnMenu (const juce::String& target, juce::Component& near);

    /// The standalone app's typing (EditorContent passes the window's keys on while Play shows).
    bool typingKeyPressed (const juce::KeyPress&);
    bool typingKeysChanged();
    /// End typed notes (leaving Play, losing focus).
    void releaseTyping();
    /// The on-screen keyboard's own notes (mouse and typing). Tests play through it.
    juce::MidiKeyboardState& keyboardState() { return keyState; }

    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    void fillPresets();
    void choosePresetsFile();
    void setChoice (const char* paramId, int index);
    int choice (const char* paramId) const;
    void clickWave (int i);
    void layoutVoiceBar (juce::Rectangle<int> bar);
    void clickMode (int i);
    void handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float noteVelocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float noteVelocity) override;
    void applyTyping (const std::vector<TypingKeys::Event>&);
    static juce::String badgeFor (const juce::String& target, const BridgeStatus& st, bool& learning);

    SidBridgeProcessor& proc;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    ui::RightClickable<juce::TextButton> prevPreset, nextPreset;
    juce::ComboBox preset;
    juce::Label info;
    ui::RightClickable<juce::TextButton> bannerButton;

    ui::Card osc { "Oscillator" }, filter { "Filter" }, env { "Envelope" }, out { "Output" };
    std::array<ui::Chip, 4> waves;
    std::array<ui::Chip, 3> modes;
    juce::Label waveHint, modeHint, velocityLabel, amountLabel;
    std::array<std::unique_ptr<ui::Knob>, msid::kNumParams> knobs;
    ui::EnvelopeGraph graph;
    ui::Segmented velocity { { "Off", "Sustain", "Volume" } };
    juce::Slider amount;
    ui::VoiceStrip voices;

    // the keyboard row
    juce::MidiKeyboardState keyState;   // before the keyboard, which listens to it
    ui::Keyboard keyboard { keyState };
    juce::Label keysLabel { {}, "KEYBOARD" }, keysInfo;
    TypingKeys typing;
    const bool typingOn;                // the standalone app (a DAW has its own typing)
    static constexpr int kKeyboardHeight = 70;

    // voice mode bar
    juce::Label voiceLabel { {}, "VOICE MODE" }, voicesLabel { {}, "VOICES" }, voiceHint, tempoLabel;
    static constexpr int kRowLabelWidth = 76;   // the VOICE MODE / VOICES column
    ui::Segmented voiceModes { { "Poly", "Mono", "Unison", "Octave", "Fifth", "Chord", "Arp" } };
    juce::ComboBox arpRate, arpPattern;
    ui::Segmented arpOctaves { { "1 oct", "2 oct", "3 oct" } };
    juce::Slider arpGate, arpBpm;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> rateAttachment, patternAttachment;
    bool arpShown = false, relayoutNeeded = false;

    juce::TextButton goSetup { "Go to Setup" };
    bool showOverlay = false;
    int shownPresetsVersion = -1;
    juce::String lastLearnMessage;
    double learnMessageUntil = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    static constexpr int kCmdLoadPresets = 10001, kCmdBuiltinPresets = 10002;
    // last: attachments must go before the sliders they attach to
    std::vector<std::unique_ptr<SliderAttachment>> attachments;
};
