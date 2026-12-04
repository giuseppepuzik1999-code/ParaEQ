#include "ParaLookAndFeel.h"

namespace Theme
{
    void drawPanel (juce::Graphics& g, juce::Rectangle<int> area, juce::Colour accentColour, const juce::String& title)
    {
        g.setColour (panel);
        g.fillRect (area);
        g.setColour (panelBorder);
        g.drawRect (area, 1);

        // Farbige Oberkante: zeigt, zu welcher Gruppe die Regler gehoeren
        g.setColour (accentColour);
        g.fillRect (area.getX(), area.getY(), area.getWidth(), 2);

        if (title.isNotEmpty())
        {
            g.setColour (textDim);
            g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
            g.drawText (title, area.getX() + 14, area.getY() + 9, area.getWidth() - 28, 14, juce::Justification::centredLeft);
        }
    }

    void drawLed (juce::Graphics& g, juce::Rectangle<float> box, juce::Colour colour, bool on)
    {
        if (on)
        {
            // Leuchten: weicher Schein um das Kaestchen
            for (int i = 3; i >= 1; --i)
            {
                g.setColour (colour.withAlpha (0.12f * (float) (4 - i)));
                g.fillRect (box.expanded ((float) i * 1.6f));
            }

            g.setColour (colour);
            g.fillRect (box);
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.fillRect (box.reduced (box.getWidth() * 0.3f));
        }
        else
        {
            g.setColour (juce::Colour (0xff08090b));
            g.fillRect (box);
            g.setColour (colour.withMultipliedSaturation (0.4f).withAlpha (0.55f));
            g.drawRect (box, 1.0f);
        }
    }

    KnobGeometry knobGeometry (juce::Rectangle<float> b)
    {
        KnobGeometry k;
        const float size = juce::jmin (b.getWidth(), b.getHeight());
        k.centre = b.getCentre();
        k.arcWidth = juce::jlimit (3.5f, 7.0f, size * 0.065f);
        k.arcRadius = size * 0.5f - k.arcWidth * 0.5f - 6.0f;
        k.capRadius = k.arcRadius - k.arcWidth * 0.5f - juce::jmax (3.0f, size * 0.05f);
        k.modRadius = k.arcRadius + k.arcWidth * 0.5f + 3.5f;
        return k;
    }
}

ParaLookAndFeel::ParaLookAndFeel()
{
    using namespace Theme;

    setColour (juce::ResizableWindow::backgroundColourId, background);
    setColour (juce::DocumentWindow::backgroundColourId, background);

    setColour (juce::TextButton::buttonColourId, control);
    setColour (juce::TextButton::buttonOnColourId, accentFill);
    setColour (juce::TextButton::textColourOffId, text.withAlpha (0.85f));
    setColour (juce::TextButton::textColourOnId, juce::Colours::white);

    setColour (juce::ToggleButton::textColourId, text);
    setColour (juce::ToggleButton::tickColourId, filter);

    setColour (juce::ComboBox::backgroundColourId, control);
    setColour (juce::ComboBox::outlineColourId, controlBorder);
    setColour (juce::ComboBox::textColourId, juce::Colours::white);
    setColour (juce::ComboBox::arrowColourId, textDim);

    setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff121316));
    setColour (juce::PopupMenu::textColourId, text);
    setColour (juce::PopupMenu::headerTextColourId, textDim);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, accentFill);
    setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);

    setColour (juce::Label::textColourId, text);
    setColour (juce::Label::outlineWhenEditingColourId, accent);

    setColour (juce::Slider::rotarySliderFillColourId, filter);
    setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23262b));
    setColour (juce::Slider::thumbColourId, juce::Colours::white);
    setColour (juce::Slider::trackColourId, filter);
    setColour (juce::Slider::backgroundColourId, juce::Colour (0xff08090b));
    setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, accentFill);

    setColour (juce::TextEditor::backgroundColourId, control);
    setColour (juce::TextEditor::textColourId, juce::Colours::white);
    setColour (juce::TextEditor::outlineColourId, controlBorder);
    setColour (juce::TextEditor::focusedOutlineColourId, accent);
    setColour (juce::TextEditor::highlightColourId, accentFill);

    setColour (juce::ScrollBar::thumbColourId, juce::Colour (0xff3a3f47));
    setColour (juce::TooltipWindow::backgroundColourId, juce::Colour (0xff121316));
    setColour (juce::TooltipWindow::textColourId, text);
    setColour (juce::TooltipWindow::outlineColourId, controlBorder);

    setColour (juce::AlertWindow::backgroundColourId, juce::Colour (0xff121316));
    setColour (juce::AlertWindow::textColourId, text);
    setColour (juce::AlertWindow::outlineColourId, controlBorder);
}

//==============================================================================
void ParaLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                        float startAngle, float endAngle, juce::Slider& slider)
{
    const auto k = Theme::knobGeometry (juce::Rectangle<int> (x, y, width, height).toFloat());
    const bool enabled = slider.isEnabled();
    const auto c = k.centre;
    const float angle = startAngle + sliderPos * (endAngle - startAngle);

    // Dunkle Grundplatte
    g.setColour (juce::Colours::black);
    g.fillEllipse (juce::Rectangle<float> (k.arcRadius * 2.0f + k.arcWidth + 3.0f, k.arcRadius * 2.0f + k.arcWidth + 3.0f).withCentre (c));

    // Spur und farbiger Ring (Stellung). Regler mit Nullpunkt in der Mitte fuellen von der Mitte aus.
    juce::Path track;
    track.addCentredArc (c.x, c.y, k.arcRadius, k.arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour (slider.findColour (juce::Slider::rotarySliderOutlineColourId));
    g.strokePath (track, juce::PathStrokeType (k.arcWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const bool bipolar = (bool) slider.getProperties().getWithDefault ("bipolar", false);
    const float from = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;

    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value;
        value.addCentredArc (c.x, c.y, k.arcRadius, k.arcRadius, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
        auto colour = slider.findColour (juce::Slider::rotarySliderFillColourId);
        g.setColour (enabled ? colour : colour.withMultipliedSaturation (0.3f).withAlpha (0.35f));
        g.strokePath (value, juce::PathStrokeType (k.arcWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Knopf mit leichter Schattierung (Licht von oben links)
    const auto cap = juce::Rectangle<float> (k.capRadius * 2.0f, k.capRadius * 2.0f).withCentre (c);
    juce::ColourGradient grad (juce::Colour (0xff3a3f47), c.x - k.capRadius * 0.35f, c.y - k.capRadius * 0.45f,
                               juce::Colour (0xff15171a), c.x + k.capRadius * 0.6f, c.y + k.capRadius * 0.9f, true);
    g.setGradientFill (grad);
    g.fillEllipse (cap);
    g.setColour (juce::Colour (0xff3a3f47));
    g.drawEllipse (cap, 1.0f);

    // Zeiger
    const auto p1 = c.getPointOnCircumference (k.capRadius * 0.35f, angle);
    const auto p2 = c.getPointOnCircumference (k.capRadius - 3.0f, angle);
    g.setColour (juce::Colours::white.withAlpha (enabled ? 0.95f : 0.35f));
    g.drawLine ({ p1, p2 }, k.capRadius > 26.0f ? 3.0f : 2.0f);
}

void ParaLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                        float minSliderPos, float maxSliderPos, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    const auto fill = slider.findColour (juce::Slider::trackColourId);

    if (style == juce::Slider::LinearBar)
    {
        // Wertfeld (z. B. Output): eckiger Kasten, Fuellung von der Mitte bzw. von links
        auto r = juce::Rectangle<int> (x, y, width, height).toFloat();
        g.setColour (Theme::control);
        g.fillRect (r);
        const bool bipolar = (bool) slider.getProperties().getWithDefault ("bipolar", false);
        const float from = bipolar ? r.getCentreX() : r.getX();
        g.setColour (fill.withAlpha (0.22f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (from, sliderPos), r.getY(), juce::jmax (from, sliderPos), r.getBottom()));
        g.setColour (Theme::controlBorder);
        g.drawRect (r, 1.0f);
        return;
    }

    if (style == juce::Slider::LinearHorizontal)
    {
        const float cy = (float) y + (float) height * 0.5f;
        const auto track = juce::Rectangle<float> ((float) x, cy - 2.0f, (float) width, 4.0f);
        g.setColour (juce::Colours::black);
        g.fillRect (track);
        g.setColour (fill);
        g.fillRect (track.withRight (sliderPos));
        g.setColour (juce::Colours::white.withAlpha (slider.isEnabled() ? 0.95f : 0.4f));
        g.fillRect (juce::Rectangle<float> (6.0f, 14.0f).withCentre ({ sliderPos, cy }));
        return;
    }

    LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
}

juce::Label* ParaLookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (slider);
    const float size = (float) slider.getProperties().getWithDefault ("valueFontSize", 13.0f);
    l->setFont (juce::FontOptions (size, juce::Font::bold));
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::textColourId, juce::Colours::white);
    return l;
}

//==============================================================================
void ParaLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                                            bool isMouseOverButton, bool isButtonDown)
{
    auto r = button.getLocalBounds().toFloat().reduced (0.5f);
    const bool led = (bool) button.getProperties().getWithDefault ("led", false);
    const bool on = button.getToggleState();

    auto bg = led ? button.findColour (juce::TextButton::buttonColourId) : backgroundColour;

    if (isButtonDown)            bg = bg.brighter (0.25f);
    else if (isMouseOverButton)  bg = bg.brighter (0.12f);

    if (! button.isEnabled())
        bg = bg.withMultipliedAlpha (0.5f);

    g.setColour (bg);
    g.fillRect (r);

    // LED-Knoepfe bekommen im eingeschalteten Zustand einen Rand in ihrer Farbe
    const auto onColour = button.findColour (juce::TextButton::buttonOnColourId);
    g.setColour (led && on ? onColour : (on ? onColour.brighter (0.2f) : Theme::controlBorder));
    g.drawRect (r, 1.0f);
}

void ParaLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    const bool led = (bool) button.getProperties().getWithDefault ("led", false);
    const bool on = button.getToggleState();
    auto r = button.getLocalBounds();
    const float fontSize = juce::jmin (13.0f, (float) button.getHeight() * 0.56f);
    g.setFont (juce::FontOptions (fontSize));

    auto textColour = button.findColour (on && ! led ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);

    if (! button.isEnabled())
        textColour = textColour.withMultipliedAlpha (0.4f);

    if (led)
    {
        const auto onColour = button.findColour (juce::TextButton::buttonOnColourId);
        const float s = juce::jmin (9.0f, (float) button.getHeight() * 0.4f);
        // LED + Text als Gruppe mittig
        const float textW = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), button.getButtonText());
        const float total = s + 7.0f + textW;
        const float x0 = juce::jmax (6.0f, ((float) r.getWidth() - total) * 0.5f);
        Theme::drawLed (g, { x0, (float) r.getCentreY() - s * 0.5f, s, s }, onColour, on && button.isEnabled());
        g.setColour (on ? juce::Colours::white : textColour);
        g.drawText (button.getButtonText(), juce::Rectangle<float> (x0 + s + 7.0f, 0.0f, (float) r.getWidth() - x0 - s - 7.0f, (float) r.getHeight()),
                    juce::Justification::centredLeft, false);
        return;
    }

    g.setColour (textColour);
    g.drawFittedText (button.getButtonText(), r.reduced (4, 1), juce::Justification::centred, 1);
}

void ParaLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool isMouseOverButton, bool)
{
    // Leuchtendes Kaestchen statt Haekchen
    const float size = juce::jmin (16.0f, (float) button.getHeight() - 6.0f);
    const auto colour = button.findColour (juce::ToggleButton::tickColourId);
    const auto box = juce::Rectangle<float> (3.0f, ((float) button.getHeight() - size) * 0.5f, size, size);
    Theme::drawLed (g, box, colour, button.getToggleState());

    if (isMouseOverButton && ! button.getToggleState())
    {
        g.setColour (colour.withAlpha (0.4f));
        g.drawRect (box.expanded (1.0f), 1.0f);
    }

    const float fontSize = (float) button.getProperties().getWithDefault ("fontSize", 14.0f);
    g.setColour (button.findColour (juce::ToggleButton::textColourId).withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f));
    g.setFont (juce::FontOptions (fontSize, juce::Font::bold));
    g.drawFittedText (button.getButtonText(), button.getLocalBounds().withTrimmedLeft (juce::roundToInt (size) + 10),
                      juce::Justification::centredLeft, 1);
}

//==============================================================================
void ParaLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box)
{
    auto r = juce::Rectangle<int> (0, 0, width, height).toFloat().reduced (0.5f);
    g.setColour (box.findColour (juce::ComboBox::backgroundColourId).brighter (box.isMouseOver (true) ? 0.1f : 0.0f));
    g.fillRect (r);
    g.setColour (box.findColour (juce::ComboBox::outlineColourId));
    g.drawRect (r, 1.0f);

    // "<" und ">": Mausrad (oder Klick) schaltet um
    g.setColour (box.findColour (juce::ComboBox::arrowColourId).withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.4f));
    g.setFont (juce::FontOptions (juce::jmin (16.0f, (float) height * 0.7f)));
    g.drawText (juce::String::fromUTF8 ("\xe2\x80\xb9"), juce::Rectangle<int> (2, 0, 14, height), juce::Justification::centred);
    g.drawText (juce::String::fromUTF8 ("\xe2\x80\xba"), juce::Rectangle<int> (width - 16, 0, 14, height), juce::Justification::centred);
}

void ParaLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (16, 1, box.getWidth() - 32, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
    label.setJustificationType (juce::Justification::centred);
}

juce::Font ParaLookAndFeel::getComboBoxFont (juce::ComboBox& box)
{
    return juce::FontOptions (juce::jmin (14.0f, (float) box.getHeight() * 0.56f), juce::Font::bold);
}

void ParaLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (findColour (juce::PopupMenu::backgroundColourId));
    g.setColour (Theme::controlBorder);
    g.drawRect (0, 0, width, height, 1);
}

void ParaLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    g.fillAll (findColour (juce::TooltipWindow::backgroundColourId));
    g.setColour (findColour (juce::TooltipWindow::outlineColourId));
    g.drawRect (0, 0, width, height, 1);

    juce::AttributedString s;
    s.setJustification (juce::Justification::centredLeft);
    s.append (text, juce::FontOptions (13.0f), findColour (juce::TooltipWindow::textColourId));
    juce::TextLayout layout;
    layout.createLayoutWithBalancedLineLengths (s, (float) width - 16.0f);
    layout.draw (g, juce::Rectangle<float> (8.0f, 0.0f, (float) width - 16.0f, (float) height));
}

void ParaLookAndFeel::drawCornerResizer (juce::Graphics& g, int w, int h, bool isMouseOver, bool isMouseDragging)
{
    g.setColour (juce::Colours::white.withAlpha (isMouseOver || isMouseDragging ? 0.5f : 0.22f));

    for (float i = 0.3f; i < 1.0f; i += 0.3f)
        g.drawLine ((float) w * i, (float) h, (float) w, (float) h * i, 1.2f);
}
