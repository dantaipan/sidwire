#include "Ui.h"
#include "Migration.h"

namespace ui {

using namespace colours;

// ---------------------------------------------------------------- themes

namespace {
Palette make (const char* name, bool light, std::initializer_list<juce::uint32> c)
{
    jassert (c.size() == 31 || c.size() == 33);
    auto v = c.begin();
    Palette p;
    p.name = name;
    p.light = light;
    for (auto* f : { &p.bg, &p.panel, &p.field, &p.border, &p.text, &p.bright, &p.dim, &p.label, &p.accent, &p.selBg, &p.selBorder, &p.on, &p.onText, &p.warn, &p.warnBg, &p.err, &p.readyBg, &p.readyBorder, &p.readyText, &p.card, &p.cardBorder, &p.link, &p.soft, &p.divider, &p.switchOn, &p.tagBg, &p.tagLearn, &p.scrim, &p.headerBg, &p.headerText, &p.headerDim })
        *f = juce::Colour (*v++);
    p.panelEdge = c.size() == 33 ? juce::Colour (*v++) : juce::Colours::transparentBlack;
    p.selText = c.size() == 33 ? juce::Colour (*v++) : p.bright;
    return p;
}
} // namespace

const std::vector<Palette>& palettes()
{
    // "C64" is built on the colodore blue (2e2c9b) and light blue (706deb); "VIC Paper" and
    // "VIC Screen" use only the C64's own 16 colours (VIC-II, colodore values),
    // apart from the window-dimming scrim
    static const std::vector<Palette> all {
        make ("C64", false, { 0xff272583, 0xff2e2c9b, 0xff212072, 0xff706deb, 0xffc3c2f5, 0xffffffff, 0xff9d9ce8, 0xff908fe0, 0xffb0afff, 0xff4d4bb0, 0xffb0afff, 0xff9ae29b, 0xff1d3a1d, 0xffe8c26a, 0xff3a3a52, 0xffff8a8a, 0xff2f4a5a, 0xff5aa07a, 0xffb8ecc8, 0xff3d3b9e, 0xff706deb, 0xffc1c0ff, 0xffcfceff, 0xff4d4bb0, 0xff706deb, 0xff4240a6, 0xff2a1d07, 0x8c000000, 0xff706deb, 0xffffffff, 0xffededff }),
        make ("Midnight", false, { 0xff1b1d2a, 0xff232639, 0xff1d2033, 0xff343957, 0xffd8dcf0, 0xffffffff, 0xffa3a9c7, 0xff8a91b4, 0xff8f9bff, 0xff3a4170, 0xff6f7cf0, 0xff6fdc8c, 0xff13261a, 0xffffb454, 0xff3a2f1c, 0xffff6b6b, 0xff1f3328, 0xff2f6b45, 0xffa9d9b8, 0xff2a2e47, 0xff454b73, 0xffaab3ff, 0xffc3c8e3, 0xff2c3048, 0xff5b67c9, 0xff2f3557, 0xff2a1d07, 0x8c000000, 0xff131521, 0xffffffff, 0xffc3c8e3 }),
        make ("Paper", true, { 0xfff3f4f8, 0xffffffff, 0xfff6f7fb, 0xffd5d8e6, 0xff2b2f45, 0xff12142a, 0xff5d6380, 0xff7a8099, 0xff5b67e0, 0xffe3e6ff, 0xff6f7cf0, 0xff2fa65a, 0xffffffff, 0xffc77700, 0xfffff2dc, 0xffd93a3a, 0xffe6f6ec, 0xff9fd6b2, 0xff2c6b44, 0xffffffff, 0xffd5d8e6, 0xff4f5bd5, 0xff474c66, 0xff262b5c, 0xff5b67e0, 0xffe9ebf5, 0xff2a1d07, 0x59000000, 0xff2f3570, 0xffffffff, 0xffd3d7f5 }),
        make ("Breadbin", true, { 0xffe9e1cf, 0xfff4eedf, 0xfffbf7ee, 0xffcfc3a8, 0xff3d3426, 0xff241d12, 0xff6e6250, 0xff8a7d66, 0xffb5502f, 0xfff0d9c4, 0xffc56a43, 0xff4f8f3a, 0xffffffff, 0xffb86e00, 0xfff8e7c4, 0xffc0392b, 0xffe2ecd2, 0xffa9c48c, 0xff3f6a2c, 0xfffbf7ee, 0xffcfc3a8, 0xffa2482a, 0xff4f4535, 0xff5a482e, 0xffb5502f, 0xffebe2cd, 0xff2a1d07, 0x59201810, 0xff6b5638, 0xfff7efdd, 0xffe2d5b9 }),
        make ("Mist", true, { 0xffe8eef2, 0xfff7fafc, 0xffffffff, 0xffc9d5de, 0xff263643, 0xff0f1e2a, 0xff566a79, 0xff74889a, 0xff1f9aa8, 0xffd3eef1, 0xff2aa7b5, 0xff2f9e5e, 0xffffffff, 0xffc27400, 0xfffdf0d8, 0xffd0453f, 0xffe1f3e8, 0xff9fd2b2, 0xff2b6644, 0xffffffff, 0xffc9d5de, 0xff18808d, 0xff3c4f5d, 0xff223c47, 0xff1f9aa8, 0xffe3eaef, 0xff2a1d07, 0x59101820, 0xff2c4a57, 0xffffffff, 0xffcfe0e7 }),
        make ("Graphite", false, { 0xff1c1c1e, 0xff262628, 0xff1f1f21, 0xff3a3a3e, 0xffdcdcde, 0xffffffff, 0xffa5a5ab, 0xff8c8c93, 0xfff2a541, 0xff4a3a22, 0xfff2a541, 0xff6fdc8c, 0xff13261a, 0xffffb454, 0xff3a2f1c, 0xffff6b6b, 0xff1f3328, 0xff2f6b45, 0xffa9d9b8, 0xff2c2c2f, 0xff4a4a50, 0xfff5bd6a, 0xffc8c8cc, 0xff303033, 0xffd18a2e, 0xff333336, 0xff2a1d07, 0x8c000000, 0xff111112, 0xffffffff, 0xffc8c8cc }),
        make ("Hi-Fi", true, { 0xffcfcfca, 0xffe4e4df, 0xfff2f2ee, 0xffa3a39c, 0xff2b2a26, 0xff121210, 0xff57564f, 0xff6e6c64, 0xffd0661c, 0xfff2d6b0, 0xffc0601c, 0xffe8a33a, 0xff2a1704, 0xffb56a00, 0xfff5e3c0, 0xffb3352b, 0xffefe0bd, 0xffc39a52, 0xff5a3b0e, 0xffecece8, 0xffa3a39c, 0xffa8501a, 0xff3f3e38, 0xff2e1b0f, 0xffd0661c, 0xffd5d5cf, 0xff2a1d07, 0x59000000, 0xff5b3a24, 0xfff3e6d3, 0xffdcc7ab }),
        make ("VIC Paper", true, { 0xffffffff, 0xffffffff, 0xffffffff, 0xffb2b2b2, 0xff000000, 0xff000000, 0xff4a4a4a, 0xff7b7b7b, 0xff2e2c9b, 0xff2e2c9b, 0xff2e2c9b, 0xff56ac4d, 0xff000000, 0xff8e5029, 0xffedf171, 0xff813338, 0xffffffff, 0xff56ac4d, 0xff4a4a4a, 0xffffffff, 0xffb2b2b2, 0xff2e2c9b, 0xff4a4a4a, 0xff2e2c9b, 0xff2e2c9b, 0xffb2b2b2, 0xff000000, 0x59000000, 0xff2e2c9b, 0xffffffff, 0xffb2b2b2, 0xffb2b2b2, 0xffffffff }),
        make ("VIC Screen", false, { 0xff2e2c9b, 0xff2e2c9b, 0xff2e2c9b, 0xff706deb, 0xffffffff, 0xffffffff, 0xffb2b2b2, 0xffb2b2b2, 0xff75cec8, 0xff706deb, 0xff706deb, 0xffa9ff9f, 0xff000000, 0xffedf171, 0xff000000, 0xffc46c71, 0xff2e2c9b, 0xffa9ff9f, 0xffa9ff9f, 0xff2e2c9b, 0xff706deb, 0xff75cec8, 0xffb2b2b2, 0xff706deb, 0xff706deb, 0xff000000, 0xff000000, 0x8c000000, 0xff706deb, 0xffffffff, 0xffffffff, 0xff706deb, 0xffffffff }),
    };
    return all;
}

Palette& palette()
{
    static Palette current = palettes().front();
    return current;
}

void setPalette (const juce::String& name)
{
    for (auto& p : palettes())
        if (p.name.equalsIgnoreCase (name))
            palette() = p;
}

juce::File& themeFileOverride()
{
    static juce::File f;
    return f;
}

juce::File themeFile()
{
    return themeFileOverride() != juce::File() ? themeFileOverride()
                                               : migration::filesDir().getChildFile ("SIDwire.theme");
}

void loadSavedTheme()
{
    auto name = themeFile().loadFileAsString().trim();
    setPalette (palettes().front().name);   // the default, unless the saved name is a theme
    setPalette (name);
}

void chooseTheme (const juce::String& name)
{
    setPalette (name);
    themeFile().replaceWithText (palette().name);
    juce::SharedResourcePointer<ThemeEvents>()->sendChangeMessage();
}

juce::Colour selTint()
{
    return palette().selText == palette().bright ? palette().selBg : palette().selBg.withAlpha (0.3f);
}

juce::Colour shade (juce::Colour c, float amount)
{
    // white can't get lighter, so it darkens on every theme (the Silence button)
    return palette().light || c.getPerceivedBrightness() > 0.95f ? c.darker (amount * 0.6f) : c.brighter (amount);
}

juce::Font font (float size, bool bold)
{
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
}

namespace {
const int kAttackMs[16] = { 2, 8, 16, 24, 38, 56, 68, 80, 100, 250, 500, 800, 1000, 3000, 5000, 8000 };
const int kDecayMs[16] = { 6, 24, 48, 72, 114, 168, 204, 240, 300, 750, 1500, 2400, 3000, 9000, 15000, 24000 };

juce::String ms (int v) { return v < 1000 ? juce::String (v) + " ms" : juce::String (v / 1000.0, v % 1000 ? 1 : 0) + " s"; }
} // namespace

juce::String attackTime (int n) { return ms (kAttackMs[juce::jlimit (0, 15, n)]); }
juce::String decayReleaseTime (int n) { return ms (kDecayMs[juce::jlimit (0, 15, n)]); }

// ---------------------------------------------------------------- look and feel

LookAndFeel::LookAndFeel()
{
    applyPalette();
}

void LookAndFeel::applyPalette()
{
    setColour (juce::ResizableWindow::backgroundColourId, bg);
    setColour (juce::Slider::rotarySliderFillColourId, accent);
    setColour (juce::TextButton::buttonColourId, field);
    setColour (juce::TextButton::buttonOnColourId, selBg);
    setColour (juce::TextButton::textColourOffId, text);
    setColour (juce::TextButton::textColourOnId, selText);
    setColour (juce::ComboBox::backgroundColourId, field);
    setColour (juce::ComboBox::textColourId, bright);
    setColour (juce::ComboBox::outlineColourId, border);
    setColour (juce::ComboBox::arrowColourId, label);
    setColour (juce::PopupMenu::backgroundColourId, card);
    setColour (juce::PopupMenu::textColourId, text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, selBg);
    setColour (juce::PopupMenu::highlightedTextColourId, selText);
    setColour (juce::TextEditor::backgroundColourId, field);
    setColour (juce::TextEditor::textColourId, bright);
    setColour (juce::TextEditor::outlineColourId, border);
    setColour (juce::TextEditor::focusedOutlineColourId, selBorder);
    setColour (juce::TextEditor::highlightColourId, selTint());
    setColour (juce::CaretComponent::caretColourId, bright);
    setColour (juce::Label::textColourId, dim);
    setColour (juce::ToggleButton::textColourId, soft);
    setColour (juce::ToggleButton::tickDisabledColourId, border);   // the switch's track when off
    setColour (juce::ToggleButton::tickColourId, switchOn);         // ... and when on
    setColour (juce::TooltipWindow::backgroundColourId, card);
    setColour (juce::TooltipWindow::textColourId, text);
    setColour (juce::TooltipWindow::outlineColourId, border);
}

void LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end, juce::Slider& s)
{
    auto box = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (4.0f);
    auto r = juce::jmin (box.getWidth(), box.getHeight()) / 2.0f;
    auto c = box.getCentre();
    float thick = juce::jmax (4.0f, r * 0.2f);
    juce::Path track, value;
    track.addCentredArc (c.x, c.y, r - thick / 2, r - thick / 2, 0.0f, start, end, true);
    g.setColour (border);
    g.strokePath (track, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    if (pos > 0.001f)
    {
        value.addCentredArc (c.x, c.y, r - thick / 2, r - thick / 2, 0.0f, start, start + pos * (end - start), true);
        g.setColour (s.findColour (juce::Slider::rotarySliderFillColourId));
        g.strokePath (value, juce::PathStrokeType (thick, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    if (s.hasKeyboardFocus (true))
    {
        g.setColour (selBorder.withAlpha (0.6f));
        g.drawEllipse (box.reduced (-2.0f), 1.0f);
    }
}

void LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                    juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style == juce::Slider::LinearBar)   // a small value field that fills up; its text is the slider's label
    {
        auto r = s.getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (field);
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (selTint());
        g.fillRoundedRectangle (r.withRight (juce::jmax (r.getX() + 7.0f, pos)), 7.0f);
        g.setColour (border);
        g.drawRoundedRectangle (r, 7.0f, 1.0f);
        return;
    }
    auto bar = juce::Rectangle<float> ((float) x, (float) y + (float) h / 2.0f - 3.0f, (float) w, 6.0f);
    g.setColour (border);
    g.fillRoundedRectangle (bar, 3.0f);
    g.setColour (accent);
    g.fillRoundedRectangle (bar.withRight (pos), 3.0f);
    g.setColour (bright);
    g.fillEllipse (pos - 7.0f, bar.getCentreY() - 7.0f, 14.0f, 14.0f);
}

void LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& base, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = b.getToggleState() ? b.findColour (juce::TextButton::buttonOnColourId) : base;
    if (down) fill = shade (fill, 0.15f);
    else if (over) fill = shade (fill, 0.07f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, 8.0f);
    auto edge = b.getToggleState() && b.getProperties().contains ("borderOn")
                    ? b.getProperties()["borderOn"]
                    : b.getProperties().getWithDefault ("border", (int) border.getARGB());
    g.setColour (juce::Colour ((juce::uint32) (int) edge));
    g.drawRoundedRectangle (r, 8.0f, 1.0f);
}

void LookAndFeel::drawLabel (juce::Graphics& g, juce::Label& l)
{
    // as JUCE's, but text is never squeezed sideways to fit (minimum horizontal scale 1)
    g.fillAll (l.findColour (juce::Label::backgroundColourId));
    if (l.isBeingEdited())
        return;
    auto f = getLabelFont (l);
    auto area = getLabelBorderSize (l).subtractedFrom (l.getLocalBounds());
    g.setColour (l.findColour (juce::Label::textColourId).withMultipliedAlpha (l.isEnabled() ? 1.0f : 0.5f));
    g.setFont (f);
    g.drawFittedText (l.getText(), area, l.getJustificationType(),
                      juce::jmax (1, (int) ((float) area.getHeight() / f.getHeight())), 1.0f);
}

juce::Label* LookAndFeel::createSliderTextBox (juce::Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (font (type::button, true));
    l->setBorderSize ({ 1, 3, 1, 3 });
    l->setMinimumHorizontalScale (1.0f);
    return l;
}

void LookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    g.setColour (b.findColour (b.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId));
    if (int dir = b.getProperties().getWithDefault ("chevron", 0); dir != 0)   // -1 = left, 1 = right
    {
        // drawn, not a glyph: a "‹" at button size is a speck. Matches the menus' arrow.
        auto c = b.getLocalBounds().toFloat().getCentre();
        float w = 3.0f, h = 6.0f;   // a right angle, as the menus draw it, 12 px tall
        juce::Path p;
        p.startNewSubPath (c.x - w * (float) dir, c.y - h);
        p.lineTo (c.x + w * (float) dir, c.y);
        p.lineTo (c.x - w * (float) dir, c.y + h);
        g.strokePath (p, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }
    g.setFont (getTextButtonFont (b, b.getHeight()));
    if (int dir = b.getProperties().getWithDefault ("disclosure", 0); dir != 0)   // 1 = opens (down), -1 = closes (up)
    {
        // the text with a chevron after it, centred together: drawn like the preset arrows
        auto f = getTextButtonFont (b, b.getHeight());
        float tw = juce::GlyphArrangement::getStringWidth (f, b.getButtonText()), gap = 6.0f, cw = 9.0f;
        auto r = b.getLocalBounds().toFloat();
        float x = r.getCentreX() - (tw + gap + cw) / 2, cy = r.getCentreY();
        g.drawText (b.getButtonText(), juce::Rectangle<float> (x, r.getY(), tw + 1, r.getHeight()), juce::Justification::centredLeft, false);
        float cx = x + tw + gap + cw / 2, h = 2.5f * (float) dir;
        juce::Path p;
        p.startNewSubPath (cx - cw / 2, cy - h);
        p.lineTo (cx, cy + h);
        p.lineTo (cx + cw / 2, cy - h);
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }
    int padLeft = b.getProperties().getWithDefault ("padLeft", 0);   // room for an icon / dot
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (8, 2).withTrimmedLeft (padLeft),
                      padLeft > 0 ? juce::Justification::centredLeft : juce::Justification::centred, 1, 1.0f);
}

void LookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool)
{
    // a switch, then the label
    auto r = b.getLocalBounds();
    auto sw = r.removeFromLeft (34).withSizeKeepingCentre (34, 20).toFloat();
    bool isOn = b.getToggleState();
    g.setColour (isOn ? b.findColour (juce::ToggleButton::tickColourId) : shade (b.findColour (juce::ToggleButton::tickDisabledColourId), over ? 0.1f : 0.0f));
    g.fillRoundedRectangle (sw, 10.0f);
    g.setColour (isOn ? bright : dim);
    g.fillEllipse (isOn ? sw.getRight() - 18.0f : sw.getX() + 2.0f, sw.getY() + 2.0f, 16.0f, 16.0f);
    r.removeFromLeft (8);
    g.setColour (b.findColour (juce::ToggleButton::textColourId));
    g.setFont (font (type::body));
    g.drawFittedText (b.getButtonText(), r, juce::Justification::centredLeft, 2, 1.0f);
}

void LookAndFeel::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
    g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (box.hasKeyboardFocus (true) ? selBorder : box.findColour (juce::ComboBox::outlineColourId));
    g.drawRoundedRectangle (r, 8.0f, 1.0f);
    juce::Path chevron;
    float cx = (float) w - 16.0f, cy = (float) h / 2.0f;
    chevron.startNewSubPath (cx - 4.0f, cy - 2.0f);
    chevron.lineTo (cx, cy + 2.0f);
    chevron.lineTo (cx + 4.0f, cy - 2.0f);
    g.setColour (label);
    g.strokePath (chevron, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void LookAndFeel::drawComboBoxTextWhenNothingSelected (juce::Graphics& g, juce::ComboBox& box, juce::Label& l)
{
    // JUCE draws this in the box's coordinates but at the label's local bounds, which loses the
    // left padding positionComboBoxText gives the label: use the label's place in the box
    g.setColour (label);
    g.setFont (getComboBoxFont (box));
    g.drawFittedText (box.getTextWhenNothingSelected(), l.getBounds(), l.getJustificationType(), 1, 1.0f);
}

void LookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& l)
{
    l.setBounds (12, 1, box.getWidth() - 36, box.getHeight() - 2);   // the chevron sits in the last 24px
    l.setBorderSize ({});
    l.setFont (getComboBoxFont (box));
}

void LookAndFeel::fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor& t)
{
    g.setColour (t.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<float> (0, 0, (float) w, (float) h), 8.0f);
}

void LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& t)
{
    g.setColour (t.hasKeyboardFocus (true) ? selBorder : border);
    g.drawRoundedRectangle (juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f), 8.0f, 1.0f);
}

// ---------------------------------------------------------------- chip / segmented

void Chip::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    auto fill = selected ? selBg : field;
    if (down) fill = shade (fill, 0.15f);
    else if (over) fill = shade (fill, 0.07f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, 7.0f);
    g.setColour (selected ? selBorder : border);
    g.drawRoundedRectangle (r, 7.0f, 1.0f);
    g.setColour (selected ? selText : dim);
    auto area = getLocalBounds();
    if (! icon.isEmpty())
    {
        auto iconBox = area.removeFromTop (getHeight() / 2 + 2).withTrimmedTop (5).toFloat();
        auto p = icon;
        p.applyTransform (p.getTransformToScaleToFit (iconBox.withSizeKeepingCentre (26.0f, 11.0f), true));
        g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::mitered));
    }
    g.setFont (font (type::button, true));
    g.drawFittedText (getButtonText(), area.reduced (4, 0), juce::Justification::centred, 1, 1.0f);
}

Segmented::Segmented (juce::StringArray labels) { setLabels (labels); }

void Segmented::setLabels (const juce::StringArray& labels)
{
    chips.clear();
    current = -1;
    for (int i = 0; i < labels.size(); ++i)
    {
        auto c = std::make_unique<Chip> (labels[i]);
        c->onClick = [this, i] {
            setSelected (i);
            if (onChange)
                onChange (i);
        };
        c->setTooltip (tooltip);
        addAndMakeVisible (*c);
        chips.push_back (std::move (c));
    }
    resized();
}

void Segmented::setSelected (int index)
{
    current = index;
    for (size_t i = 0; i < chips.size(); ++i)
        chips[i]->setSelected ((int) i == index);
}

void Segmented::paint (juce::Graphics& g)
{
    g.setColour (field);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
}

void Segmented::resized()
{
    // separate buttons with a small gap, like every other row of buttons
    constexpr int gap = 4;
    auto r = getLocalBounds().reduced (0, 2);   // no side inset: the first and last chips line up with whatever is above or below
    int n = juce::jmax (1, (int) chips.size());
    int w = (r.getWidth() - gap * (n - 1)) / n;
    for (size_t i = 0; i < chips.size(); ++i)
    {
        chips[i]->setBounds (i + 1 == chips.size() ? r : r.removeFromLeft (w));
        r.removeFromLeft (gap);
    }
}

// ---------------------------------------------------------------- knob

Knob::Knob (const juce::String& l, std::function<juce::String (double)> format, int d)
    : label (l), fmt (std::move (format)), diameter (d)
{
    s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    s.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    s.onValueChange = [this] { repaint(); };
    s.onRightClick = [this] { if (onRightClick) onRightClick(); };
    s.setTitle (l);
    addAndMakeVisible (s);
}

void Knob::setBadge (const juce::String& newBadge, bool isLearning)
{
    if (newBadge == badge && isLearning == learning)
        return;
    badge = newBadge;
    learning = isLearning;
    s.setColour (juce::Slider::rotarySliderFillColourId, learning ? warn : accent);
    repaint();
}

void Knob::resized()
{
    auto r = getLocalBounds();
    s.setBounds (r.removeFromTop (diameter).withSizeKeepingCentre (diameter, diameter));
}

void Knob::paint (juce::Graphics& g)
{
    if (learning)
    {
        g.setColour (warn.withAlpha (0.08f));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 10.0f);
        g.setColour (warn);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 10.0f, 2.0f);
    }
    auto r = getLocalBounds().withTrimmedTop (diameter);
    g.setColour (bright);
    g.setFont (font (type::lead, true));
    g.drawText (fmt ? fmt (s.getValue()) : juce::String (s.getValue()), r.removeFromTop (18), juce::Justification::centred);
    g.setColour (dim);
    g.setFont (font (type::small));
    g.drawText (label, r.removeFromTop (15), juce::Justification::centred);
    if (hint.isNotEmpty())
    {
        g.setColour (colours::label);
        g.setFont (font (type::caption));
        g.drawText (hint, r.removeFromTop (14), juce::Justification::centred);
    }
    auto shown = learning ? juce::String ("Move a control...") : badge;
    if (shown.isNotEmpty())
    {
        auto f = font (type::tag, true);
        int w = juce::GlyphArrangement::getStringWidthInt (f, shown) + 12;
        auto b = r.removeFromTop (18).withSizeKeepingCentre (juce::jmin (w, getWidth()), 16).toFloat();
        g.setColour (learning ? warn : tagBg);
        g.fillRoundedRectangle (b, 4.0f);
        g.setColour (learning ? tagLearn : soft);
        g.setFont (f);
        g.drawText (shown, b, juce::Justification::centred);
    }
}

// ---------------------------------------------------------------- envelope / voices / card

void EnvelopeGraph::setAdsr (int a, int d, int s, int r)
{
    if (a == attack && d == decay && s == sustain && r == release)
        return;
    attack = a; decay = d; sustain = s; release = r;
    repaint();
}

void EnvelopeGraph::paint (juce::Graphics& g)
{
    auto box = getLocalBounds().toFloat();
    g.setColour (field);
    g.fillRoundedRectangle (box, 8.0f);
    auto r = box.reduced (8.0f, 8.0f);
    // segment widths: log-ish of the real times, so short and long settings both read
    auto seg = [] (int ms) { return std::log10 (1.0f + (float) ms) ; };
    float a = seg (kAttackMs[attack]), d = seg (kDecayMs[decay]), hold = 3.0f, rl = seg (kDecayMs[release]);
    float scale = r.getWidth() / (a + d + hold + rl);
    float x0 = r.getX(), base = r.getBottom(), top = r.getY();
    float sy = base - (base - top) * (float) sustain / 15.0f;
    juce::Path p;
    p.startNewSubPath (x0, base);
    p.lineTo (x0 + a * scale, top);
    p.lineTo (x0 + (a + d) * scale, sy);
    p.lineTo (x0 + (a + d + hold) * scale, sy);
    p.lineTo (x0 + (a + d + hold + rl) * scale, base);
    auto fill = p;
    fill.closeSubPath();
    g.setColour (accent.withAlpha (0.16f));
    g.fillPath (fill);
    g.setColour (accent);
    g.strokePath (p, juce::PathStrokeType (2.0f, juce::PathStrokeType::mitered));
}

void VoiceStrip::setVoices (std::vector<Voice> v)
{
    bool same = v.size() == voices.size();
    for (size_t i = 0; same && i < v.size(); ++i)
        same = v[i].where == voices[i].where && v[i].note == voices[i].note && v[i].on == voices[i].on && v[i].group == voices[i].group;
    if (! same)
    {
        voices = std::move (v);
        repaint();
    }
}

void VoiceStrip::paint (juce::Graphics& g)
{
    // tiles fill the whole width, first flush left and last flush right (the row label is the page's)
    if (voices.empty())
        return;
    constexpr int gap = 6;
    auto r = getLocalBounds();
    int n = (int) voices.size();
    if (n > 12 && n % 3 == 0)
    {
        // many SIDs (Voices 24 / 30): a tile per SID, its three voices as small cells in it
        int sids = n / 3;
        int w = (r.getWidth() - gap * (sids - 1)) / sids;
        for (int sid = 0; sid < sids; ++sid)
        {
            auto tile = (sid + 1 == sids ? r : r.removeFromLeft (w)).toFloat();
            r.removeFromLeft (gap);
            g.setColour (panel);
            g.fillRoundedRectangle (tile, 8.0f);
            if (! panelEdge.isTransparent())
            {
                g.setColour (panelEdge);
                g.drawRoundedRectangle (tile.reduced (0.5f), 8.0f, 1.0f);
            }
            g.setColour (colours::label);
            g.setFont (font (type::tag));
            auto& group = voices[(size_t) sid * 3].group;
            g.drawText (group.isNotEmpty() ? group : "SID " + juce::String (sid + 1), tile.removeFromTop (18).withTrimmedTop (4),
                        juce::Justification::centred, true);
            auto cells = tile.reduced (4.0f).withTrimmedTop (1.0f);
            float cw = (cells.getWidth() - 2 * 3.0f) / 3;
            for (int k = 0; k < 3; ++k)
            {
                auto& v = voices[(size_t) (sid * 3 + k)];
                auto cell = cells.removeFromLeft (cw);
                cells.removeFromLeft (3.0f);
                g.setColour (v.on ? on : field);
                g.fillRoundedRectangle (cell, 5.0f);
                if (v.on)
                {
                    g.setColour (onText);
                    g.setFont (font (type::tag, true));
                    g.drawText (v.note, cell, juce::Justification::centred, false);
                }
            }
        }
        return;
    }
    int w = (r.getWidth() - gap * (n - 1)) / n;
    for (size_t i = 0; i < voices.size(); ++i)
    {
        auto& v = voices[i];
        auto cell = (i + 1 == voices.size() ? r : r.removeFromLeft (w)).toFloat();
        r.removeFromLeft (gap);
        g.setColour (v.on ? on : panel);
        g.fillRoundedRectangle (cell, 8.0f);
        if (! v.on && ! panelEdge.isTransparent())
        {
            g.setColour (panelEdge);
            g.drawRoundedRectangle (cell.reduced (0.5f), 8.0f, 1.0f);
        }
        g.setColour (v.on ? onText : colours::label);
        g.setFont (font (type::tag));
        g.drawText (v.where, cell.withTrimmedBottom (cell.getHeight() / 2).withTrimmedTop (4), juce::Justification::centred);
        g.setFont (font (type::lead, true));
        g.drawText (v.note, cell.withTrimmedTop (cell.getHeight() / 2 - 4), juce::Justification::centredTop);
    }
}

void Card::paint (juce::Graphics& g)
{
    g.setColour (panel);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 12.0f);
    if (! panelEdge.isTransparent())
    {
        g.setColour (panelEdge);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 12.0f, 1.0f);
    }
    auto r = getLocalBounds().reduced (14);
    if (step > 0)
    {
        auto head = r.removeFromTop (22);
        auto dot = head.removeFromLeft (22).toFloat();
        g.setColour (stepDone ? on : border);
        g.fillEllipse (dot);
        g.setColour (stepDone ? onText : text);
        g.setFont (font (type::small, true));
        g.drawText (stepDone ? juce::String (juce::CharPointer_UTF8 ("\xe2\x9c\x93")) : juce::String (step), dot, juce::Justification::centred);
        head.removeFromLeft (10);
        g.setColour (bright);
        g.setFont (font (type::lead, true));
        g.drawText (title, head, juce::Justification::centredLeft);
        if (stepNote.isNotEmpty())
        {
            int tw = juce::GlyphArrangement::getStringWidthInt (font (type::lead, true), title);
            g.setColour (colours::label);
            g.setFont (font (type::small));
            g.drawText (stepNote, head.withTrimmedLeft (tw + 6), juce::Justification::centredLeft);
        }
    }
    else
    {
        g.setColour (colours::label);
        g.setFont (font (type::caption, true));
        g.drawText (title.toUpperCase(), r.removeFromTop (14), juce::Justification::centredLeft);
    }
}

} // namespace ui
