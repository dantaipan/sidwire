// SIDwire's look and its small widgets: knobs, toggle chips, segmented controls, the envelope
// drawing, the voice strip, card backgrounds.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <vector>

namespace ui {

/// A colour theme. The names describe roles, not shades: "bright" is the strongest text (white
/// on a dark theme, near-black on a light one), "field" is where you type or pick, and so on.
struct Palette
{
    juce::String name;
    bool light = false;
    juce::Colour bg, panel, field, border, text, bright, dim, label, accent, selBg, selBorder, on, onText,
        warn, warnBg, err, readyBg, readyBorder, readyText,
        card,        // popups, tooltips, the About and update cards
        cardBorder,
        link,        // "More settings", the About links
        soft,        // secondary text that should still read easily (Setup notes, MIDI-learn tags)
        divider,     // the line under the header
        switchOn,    // a toggle switch that is on
        tagBg,       // the small "CC74" label under a knob
        tagLearn,    // text on the amber "Move a control..." tag
        scrim,       // dims the window behind About / update cards
        headerBg,    // the band behind the title, tabs and status
        headerText,  // the title on that band
        headerDim,   // other text on that band ("Stream C64U audio")
        panelEdge,   // an outline around each panel (transparent = none)
        selText;     // text on a selected button (bright in most themes)
};

/// Every theme, the first being the default.
const std::vector<Palette>& palettes();
/// The theme in use. Change it with setPalette() before an editor is created: components pick
/// some colours up when they are made.
Palette& palette();
void setPalette (const juce::String& name);

/// The theme chosen in Setup, shared by every copy of SIDwire on this Mac (the app and the
/// plug-ins): ~/Library/Application Support/SIDwire.theme. Empty or unknown = the default.
juce::File themeFile();
juce::File& themeFileOverride();   // tests
/// setPalette() with the saved theme. The editor calls it before it makes its contents.
void loadSavedTheme();
/// Use and save a theme, then tell every open SIDwire window to rebuild in it (asynchronously).
void chooseTheme (const juce::String& name);
/// Sends a change message when chooseTheme() switches the theme. Hold it with a
/// juce::SharedResourcePointer.
struct ThemeEvents : juce::ChangeBroadcaster {};

namespace colours {
inline juce::Colour &bg = palette().bg, &panel = palette().panel, &field = palette().field, &border = palette().border,
    &text = palette().text, &bright = palette().bright, &dim = palette().dim, &label = palette().label,
    &accent = palette().accent, &selBg = palette().selBg, &selBorder = palette().selBorder, &on = palette().on,
    &onText = palette().onText, &warn = palette().warn, &warnBg = palette().warnBg, &err = palette().err,
    &readyBg = palette().readyBg, &readyBorder = palette().readyBorder, &readyText = palette().readyText,
    &card = palette().card, &cardBorder = palette().cardBorder, &link = palette().link, &soft = palette().soft,
    &divider = palette().divider, &switchOn = palette().switchOn, &tagBg = palette().tagBg,
    &tagLearn = palette().tagLearn, &scrim = palette().scrim, &headerBg = palette().headerBg,
    &headerText = palette().headerText, &headerDim = palette().headerDim, &panelEdge = palette().panelEdge,
    &selText = palette().selText;
}

/// The selection colour as a background for ordinary text (a filling value bar, selected text):
/// selBg itself, or a tint of it where selBg is too strong for ordinary text to sit on.
juce::Colour selTint();

/// A hover / pressed shade of c: lighter on a dark theme, darker on a light one.
juce::Colour shade (juce::Colour c, float amount);

/// The type scale: every piece of text uses one of these sizes.
namespace type {
constexpr float tag = 10.0f,      // the small "CC74" tags, voice cell headings
                caption = 11.0f,  // section headings (bold), knob sub-values
                small = 12.0f,    // field labels, hints, notes, knob names
                button = 12.0f,   // every button and chip label (bold)
                body = 13.0f,     // text fields, menus, switches, About text
                lead = 14.0f,     // card titles, knob values, the playing note
                title = 18.0f,    // the SIDwire title, the not-connected banner
                heading = 20.0f;  // About and update card titles
}

juce::Font font (float size, bool bold = false);

class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    /// Take the default component colours from the current theme again.
    void applyPalette();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;
    void drawComboBox (juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override { return font (type::body); }
    juce::Font getTextButtonFont (juce::TextButton&, int) override { return font (type::button, true); }
    juce::Font getPopupMenuFont() override { return font (type::body); }
    juce::Font getLabelFont (juce::Label& l) override
    {
        // a slider's value box (gate, BPM) reads like a button; other labels keep their own font
        return dynamic_cast<juce::Slider*> (l.getParentComponent()) != nullptr ? font (type::button, true) : l.getFont();
    }
    void drawLabel (juce::Graphics&, juce::Label&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
    void drawComboBoxTextWhenNothingSelected (juce::Graphics&, juce::ComboBox&, juce::Label&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    void fillTextEditorBackground (juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int w, int h, juce::TextEditor&) override;
};

/// Right-click (or ctrl-click) calls onRightClick instead of acting as a normal click.
template <class Base>
struct RightClickable : Base
{
    using Base::Base;
    std::function<void()> onRightClick;
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && onRightClick)
            onRightClick();
        else
            Base::mouseDown (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! (e.mods.isPopupMenu() && onRightClick)) Base::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! (e.mods.isPopupMenu() && onRightClick)) Base::mouseUp (e); }
};

/// A text button that shows a selected state (setSelected), optionally with a small icon path.
class Chip : public RightClickable<juce::TextButton>
{
public:
    explicit Chip (const juce::String& caption = {}) { setButtonText (caption); }
    void setSelected (bool s) { if (s != selected) { selected = s; repaint(); } }
    bool isSelected() const { return selected; }
    juce::Path icon;   // drawn above the text, in a 28x12 box
    void paintButton (juce::Graphics&, bool over, bool down) override;
private:
    bool selected = false;
};

/// A row of chips where exactly one is selected.
class Segmented : public juce::Component
{
public:
    explicit Segmented (juce::StringArray labels);
    /// Replace the chips; the caller sets the selection again.
    void setLabels (const juce::StringArray& labels);
    void setSelected (int index);
    int selected() const { return current; }
    std::function<void (int)> onChange;
    void resized() override;
    void paint (juce::Graphics&) override;
    Chip& chip (int i) { return *chips[(size_t) i]; }
    void setTooltip (const juce::String& t) { tooltip = t; for (auto& c : chips) c->setTooltip (t); }
private:
    std::vector<std::unique_ptr<Chip>> chips;
    int current = -1;
    juce::String tooltip;
};

/// A rotary knob with its value, label, a hint line and an optional badge (what controls it).
class Knob : public juce::Component
{
public:
    Knob (const juce::String& label, std::function<juce::String (double)> format, int diameter = 64);
    juce::Slider& slider() { return s; }
    void setHint (const juce::String& h) { if (h != hint) { hint = h; repaint(); } }
    void setBadge (const juce::String& text, bool learning);
    std::function<void()> onRightClick;
    void paint (juce::Graphics&) override;
    void resized() override;
    const juce::String& badgeText() const { return badge; }
private:
    struct S : RightClickable<juce::Slider> {};
    S s;
    juce::String label, hint, badge;
    bool learning = false;
    std::function<juce::String (double)> fmt;
    int diameter;
};

/// The ADSR shape.
class EnvelopeGraph : public juce::Component
{
public:
    void setAdsr (int a, int d, int s, int r);
    void paint (juce::Graphics&) override;
private:
    int attack = 0, decay = 9, sustain = 10, release = 4;
};

struct Voice
{
    juce::String where, note;
    bool on = false;
    juce::String group;   // effects: the tile's heading ("Layer 2", "Echo 1") instead of "SID n"
};

class VoiceStrip : public juce::Component
{
public:
    void setVoices (std::vector<Voice> v);
    const std::vector<Voice>& shown() const { return voices; }
    void paint (juce::Graphics&) override;
private:
    std::vector<Voice> voices;
};

/// A rounded card with a small caps title (or a numbered step heading).
class Card : public juce::Component
{
public:
    explicit Card (const juce::String& t) : title (t) { setInterceptsMouseClicks (false, true); }
    void setHeading (const juce::String& t) { if (t != title) { title = t; repaint(); } }
    void setStep (int number, bool done, const juce::String& note = {}) { step = number; stepDone = done; stepNote = note; repaint(); }
    void paint (juce::Graphics&) override;
    /// The area for the card's controls, in the parent's coordinates (they are the parent's children).
    juce::Rectangle<int> content() const { return getBounds().reduced (14).withTrimmedTop (step > 0 ? 34 : 24); }
private:
    juce::String title, stepNote;
    int step = 0;
    bool stepDone = false;
};

/// SID envelope times by nibble (datasheet), for the knob hints and the drawing.
juce::String attackTime (int nibble);
juce::String decayReleaseTime (int nibble);

} // namespace ui
