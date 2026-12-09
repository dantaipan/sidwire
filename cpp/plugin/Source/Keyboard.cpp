#include "Keyboard.h"
#include "Ui.h"

// ---------------------------------------------------------------- typing

namespace {
constexpr int kVelocitySteps[] = { 1, 20, 40, 60, 80, 100, 127 };   // C / V, as Ableton steps them
}

std::vector<TypingKeys::Event> TypingKeys::update (const std::function<bool (int)>& isDown, bool commandDown)
{
    std::vector<Event> out;
    auto pressed = [&] (bool& was, int key) {
        bool d = isDown (key);
        bool p = d && ! was && ! commandDown;
        was = d;
        return p;
    };
    if (pressed (octDown, 'z')) baseNote = juce::jmax (kLowestBase, baseNote - 12);
    if (pressed (octUp, 'x'))   baseNote = juce::jmin (kHighestBase, baseNote + 12);
    if (pressed (velDown, 'c'))
        for (int i = (int) std::size (kVelocitySteps); --i >= 0;)
            if (kVelocitySteps[i] < vel) { vel = kVelocitySteps[i]; break; }
    if (pressed (velUp, 'v'))
        for (int s : kVelocitySteps)
            if (s > vel) { vel = s; break; }

    bool tab = isDown (juce::KeyPress::tabKey);
    if (tab != pedal && ! (tab && commandDown))
    {
        pedal = tab;
        out.push_back ({ Event::Type::sustain, 0, tab ? 127 : 0 });
    }

    for (int i = 0; i < kNumNoteKeys; ++i)
    {
        bool d = isDown (kNoteKeys[i]);
        auto& note = playing[(size_t) i];
        if (d && note == 0 && ! commandDown)
        {
            note = baseNote + i;
            out.push_back ({ Event::Type::noteOn, note, vel });
        }
        else if (! d && note != 0)
        {
            out.push_back ({ Event::Type::noteOff, note, 0 });
            note = 0;
        }
    }
    return out;
}

std::vector<TypingKeys::Event> TypingKeys::releaseAll()
{
    std::vector<Event> out;
    for (auto& note : playing)
        if (note != 0)
        {
            out.push_back ({ Event::Type::noteOff, note, 0 });
            note = 0;
        }
    if (pedal)
        out.push_back ({ Event::Type::sustain, 0, 0 });
    pedal = octDown = octUp = velDown = velUp = false;
    return out;
}

bool TypingKeys::anyDown() const noexcept
{
    for (int note : playing)
        if (note != 0)
            return true;
    return pedal;
}

bool TypingKeys::handles (const juce::KeyPress& k)
{
    if (k.getModifiers().isCommandDown() || k.getModifiers().isCtrlDown())
        return false;
    if (k.getKeyCode() == juce::KeyPress::tabKey)
        return true;
    auto c = (int) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) k.getKeyCode());
    return juce::String (kNoteKeys).containsChar ((juce::juce_wchar) c) || juce::String ("zxcv").containsChar ((juce::juce_wchar) c);
}

// ---------------------------------------------------------------- the on-screen keyboard

namespace ui {

using namespace colours;

namespace {
// real piano colours on every theme: a keyboard reads at a glance that way
const juce::Colour kWhite (0xfff4f4f1), kBlack (0xff26272b), kLine (0xffb9b9b4);
}

Keyboard::Keyboard (juce::MidiKeyboardState& s)
    : juce::MidiKeyboardComponent (s, horizontalKeyboard)
{
    setComponentID ("keyboard");
    clearKeyMappings();               // typing is TypingKeys' job, page-wide, not this component's
    setWantsKeyboardFocus (false);
    setAvailableRange (kLowest, kHighest);
    setScrollButtonsVisible (false);
    setOctaveForMiddleC (4);          // 60 = C4, as the voice tiles name notes
    setVelocity (0.8f, true);         // a click lower down the key plays louder
    setBlackNoteLengthProportion (0.62f);
    setColour (whiteNoteColourId, kWhite);
    setColour (blackNoteColourId, kBlack);
    setColour (keySeparatorLineColourId, kLine);
    setColour (shadowColourId, juce::Colours::black.withAlpha (0.18f));
    setColour (textLabelColourId, juce::Colour (0xff8a8a86));
}

void Keyboard::resized()
{
    int whites = 0;
    for (int n = kLowest; n <= kHighest; ++n)
        whites += juce::MidiMessage::isMidiNoteBlack (n) ? 0 : 1;
    setKeyWidth ((float) getWidth() / (float) whites);
    juce::MidiKeyboardComponent::resized();
}

void Keyboard::setNotes (const std::bitset<128>& h, const std::bitset<128>& s)
{
    if (h == held && s == sounding)
        return;
    held = h;
    sounding = s;
    repaint();
}

void Keyboard::setTypingBase (int b)
{
    if (b != typingBase)
    {
        typingBase = b;
        repaint();
    }
}

juce::String Keyboard::letterFor (int note) const
{
    int i = note - typingBase;
    if (typingBase < 0 || i < 0 || i >= TypingKeys::kNumNoteKeys)
        return {};
    return juce::String::charToString ((juce::juce_wchar) TypingKeys::kNoteKeys[i]).toUpperCase();
}

juce::Colour Keyboard::fillFor (int note, bool isDown, bool isOver, juce::Colour key) const
{
    auto c = key;
    if (isDown || held[(size_t) note])
        c = on;
    else if (sounding[(size_t) note])
        c = key.interpolatedWith (on, 0.55f);
    if (isOver)
        c = c.overlaidWith (juce::Colours::black.withAlpha (0.08f));
    return c;
}

void Keyboard::drawWhiteNote (int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                              juce::Colour lineColour, juce::Colour textColour)
{
    auto c = fillFor (note, isDown, isOver, kWhite);
    g.setColour (c);
    g.fillRect (area);
    bool lit = isDown || held[(size_t) note];
    auto labels = area.reduced (1.0f, 0.0f).withTrimmedBottom (3.0f);
    if (note % 12 == 0)   // C1, C2 ... under the keys
    {
        g.setColour (lit ? onText : textColour);
        g.setFont (font (9.0f));
        g.drawText ("C" + juce::String (note / 12 - 1), labels.removeFromBottom (11.0f), juce::Justification::centred, false);
    }
    else
        labels.removeFromBottom (11.0f);
    auto letter = letterFor (note);
    if (letter.isNotEmpty())
    {
        g.setColour (lit ? onText : juce::Colour (0xff4a4a47));
        g.setFont (font (type::tag, true));
        g.drawText (letter, labels.removeFromBottom (13.0f), juce::Justification::centred, false);
    }
    g.setColour (lineColour);
    g.fillRect (area.withWidth (1.0f));
    if (note == getRangeEnd())
        g.fillRect (area.removeFromRight (1.0f));
}

void Keyboard::drawBlackNote (int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                              juce::Colour)
{
    auto c = fillFor (note, isDown, isOver, kBlack);
    g.setColour (c);
    g.fillRect (area);
    auto letter = letterFor (note);
    if (letter.isNotEmpty())
    {
        g.setColour (isDown || held[(size_t) note] ? onText : juce::Colour (0xffd8d8d4));
        g.setFont (font (type::tag, true));
        g.drawText (letter, area.withTrimmedBottom (3.0f).removeFromBottom (13.0f), juce::Justification::centred, false);
    }
}

} // namespace ui
