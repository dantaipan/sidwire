// The on-screen keyboard on Play, and playing notes from the Mac's keyboard.
//
// Keyboard draws every note in play, whatever it comes from: keys held (MIDI keyboard, DAW,
// mouse, typing) in the theme's "on" colour, and notes the SIDs play that no key holds (chord,
// octave, fifth, arpeggio, sustain pedal) in a lighter shade. Clicking a key plays it.
//
// TypingKeys turns the Mac's keys into notes, in the layout Logic ("Musical Typing") and
// Ableton ("Computer MIDI Keyboard") use:
//     W E   T Y U   O P        black keys
//    A S D F G H J K L ; '     white keys, C to F an octave up
//    Z / X octave down / up, C / V velocity down / up, Tab sustain pedal
// It reads which keys are down (a function, so tests need no real keyboard) and reports what
// changed since it last looked.
#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <bitset>
#include <functional>
#include <vector>

class TypingKeys
{
public:
    struct Event
    {
        enum class Type { noteOn, noteOff, sustain } type;
        int note = 0;    // noteOn / noteOff
        int value = 0;   // noteOn: velocity 1-127; sustain: 127 down, 0 up
        bool operator== (const Event&) const = default;
    };

    static constexpr const char* kNoteKeys = "awsedftgyhujkolp;'";   // semitones 0-17 above the base
    static constexpr int kNumNoteKeys = 18;
    static constexpr int kLowestBase = 24, kHighestBase = 84;      // C1 .. C6 (middle C = C4 = 60)

    /// isDown (key) for 'a'..'z', ';', '\'' and juce::KeyPress::tabKey. With command (or
    /// control) held nothing new starts, so menu shortcuts like Cmd+S don't play; keys let go
    /// still end their notes.
    std::vector<Event> update (const std::function<bool (int)>& isDown, bool commandDown);
    /// End every note and the pedal (the window lost focus, the page closes).
    std::vector<Event> releaseAll();
    /// Keys this handles (so the Mac doesn't beep at them).
    static bool handles (const juce::KeyPress&);

    int base() const noexcept { return baseNote; }
    int velocity() const noexcept { return vel; }
    bool anyDown() const noexcept;

private:
    int baseNote = 60, vel = 100;
    std::array<int, kNumNoteKeys> playing {};   // note each key started (0 = none): an octave change while held still ends the right one
    bool octDown = false, octUp = false, velDown = false, velUp = false, pedal = false;
};

namespace ui {

class Keyboard : public juce::MidiKeyboardComponent, public juce::SettableTooltipClient
{
public:
    explicit Keyboard (juce::MidiKeyboardState&);
    /// held: keys down on any MIDI input; sounding: notes the SIDs play.
    void setNotes (const std::bitset<128>& held, const std::bitset<128>& sounding);
    /// Letters on the keys that typing plays from this base note (-1 = none).
    void setTypingBase (int base);

    static constexpr int kLowest = 21, kHighest = 108;   // A0 .. C8, a piano's 88 keys

    void resized() override;

private:
    void drawWhiteNote (int note, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour lineColour, juce::Colour textColour) override;
    void drawBlackNote (int note, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour noteFillColour) override;
    juce::String getWhiteNoteText (int) override { return {}; }
    juce::String letterFor (int note) const;
    juce::Colour fillFor (int note, bool isDown, bool isOver, juce::Colour key) const;

    std::bitset<128> held, sounding;
    int typingBase = -1;
};

} // namespace ui
