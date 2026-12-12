#include "MacroPanel.h"
#include "ParaLookAndFeel.h"

MacroPanel::MacroPanel (EQAudioProcessor& p) : processor (p)
{
    for (int m = 0; m < numMacros; ++m)
    {
        auto& c = cells[(size_t) m];
        const auto colour = macroColour (m);

        c.knob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        c.knob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        c.knob.setColour (juce::Slider::rotarySliderFillColourId, colour);
        c.knob.setTooltip ("Makro-Regler: bewegt alle Regler, auf die das Makro gezogen wurde. Doppelklick = 0 %");
        addAndMakeVisible (c.knob);
        c.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, macroParamId (m), c.knob);
        c.knob.setDoubleClickReturnValue (true, 0.0);
        c.knob.onValueChange = [this, m] { updateValueText (m); };

        // Amount: Staerke des Makros auf allen Zielen (wie der Amount des LFOs)
        c.amount.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        c.amount.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 56, 14);
        c.amount.setColour (juce::Slider::rotarySliderFillColourId, colour);
        c.amount.getProperties().set ("bipolar", true);
        c.amount.setTooltip ("Amount: wie stark dieses Makro alle Regler bewegt, denen es zugewiesen ist. "
                             "0 = aus, negativ = gegenlaeufig. Doppelklick = 100 %");
        addAndMakeVisible (c.amount);
        c.amountAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (processor.apvts, macroAmountParamId (m), c.amount);
        c.amount.setDoubleClickReturnValue (true, 100.0);
        c.amount.textFromValueFunction = [] (double v)
        {
            if (std::abs (v) < 0.05)
                return juce::String ("Aus");

            return (v > 0.0 ? "+" : "") + juce::String (juce::roundToInt (v)) + " %";
        };
        c.amount.updateText();

        c.amountLabel.setText ("AMOUNT", juce::dontSendNotification);
        c.amountLabel.setJustificationType (juce::Justification::centred);
        c.amountLabel.setFont (juce::FontOptions (10.0f, juce::Font::bold));
        c.amountLabel.setColour (juce::Label::textColourId, Theme::textDim);
        c.amountLabel.setBorderSize ({ 0, 0, 0, 0 });
        c.amountLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (c.amountLabel);

        // Name: Doppelklick = umbenennen (leer = Standardname)
        c.name.setText (processor.getMacroName (m), juce::dontSendNotification);
        c.name.setFont (juce::FontOptions (13.5f, juce::Font::bold));
        c.name.setColour (juce::Label::textColourId, colour);
        c.name.setColour (juce::Label::textWhenEditingColourId, Theme::text);
        c.name.setColour (juce::Label::backgroundWhenEditingColourId, Theme::control);
        c.name.setColour (juce::Label::outlineWhenEditingColourId, colour);
        c.name.setEditable (false, true, false);
        c.name.setTooltip ("Doppelklick = Makro umbenennen");
        c.name.setBorderSize ({ 1, 2, 1, 2 });
        c.name.onTextChange = [this, m]
        {
            processor.setMacroName (m, cells[(size_t) m].name.getText());
            cells[(size_t) m].name.setText (processor.getMacroName (m), juce::dontSendNotification);
        };
        addAndMakeVisible (c.name);

        c.value.setFont (juce::FontOptions (12.5f, juce::Font::bold));
        c.value.setColour (juce::Label::textColourId, Theme::text);
        c.value.setBorderSize ({ 1, 2, 1, 2 });
        c.value.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (c.value);

        c.handle = std::make_unique<DragHandle> (*this, m);
        c.handle->setTooltip ("Auf einen Regler ziehen (Freq, Gain, Q, Thresh, Range), um ihn mit diesem Makro zu steuern");
        addAndMakeVisible (*c.handle);

        updateValueText (m);
    }

    timerCallback();
    startTimerHz (10);
}

MacroPanel::~MacroPanel()
{
    stopTimer();
}

void MacroPanel::updateValueText (int macro)
{
    auto& c = cells[(size_t) macro];
    c.value.setText (juce::String (juce::roundToInt (c.knob.getValue())) + " %", juce::dontSendNotification);
}

int MacroPanel::countTargets (int macro) const
{
    const int source = macroSource (macro);
    int count = 0;

    for (int k = 0; k < processor.getNumStages(); ++k)
    {
        for (int b = 0; b < numSlots; ++b)
        {
            const auto mod = processor.getBandMod (k, b);

            for (int t = 0; t < numModTargets; ++t)
                if (mod.lfo[(size_t) t] == source && mod.modulates (t))
                    ++count;
        }
    }

    // Regler der LFOs (Rate, Amount, Phase)
    for (int l = 0; l < numLfos; ++l)
        for (int t = 0; t < numLfoModTargets; ++t)
            if (const auto m = processor.getLfoTargetMod (l, t); m.source == source && m.modulates())
                ++count;

    return count;
}

void MacroPanel::timerCallback()
{
    // Namen koennen sich durch Laden eines Projekts/Presets aendern, die Anzahl der Ziele durch
    // Zuweisen/Entfernen (auch aus anderen Fenstern)
    bool changed = false;

    for (int m = 0; m < numMacros; ++m)
    {
        auto& c = cells[(size_t) m];

        if (! c.name.isBeingEdited() && c.name.getText() != processor.getMacroName (m))
            c.name.setText (processor.getMacroName (m), juce::dontSendNotification);

        const int n = countTargets (m);

        if (n != c.targets)
        {
            c.targets = n;
            changed = true;
        }
    }

    if (changed)
        repaint();
}

void MacroPanel::paint (juce::Graphics& g)
{
    // Hintergrund und Oberkante zeichnet die Oberflaeche (Feld "MAKROS")
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.drawText ("MAKROS", juce::Rectangle<int> (13, 7, 80, 14), juce::Justification::centredLeft);

    g.setFont (juce::FontOptions (11.0f));
    g.drawFittedText ("Griff auf\neinen Regler\nziehen", juce::Rectangle<int> (13, 26, 70, 46),
                      juce::Justification::topLeft, 3);

    for (int m = 0; m < numMacros; ++m)
    {
        const auto& c = cells[(size_t) m];

        // Trennlinie links von jeder Zelle
        g.setColour (Theme::panelBorder);
        g.drawVerticalLine (c.bounds.getX() - 10, 10.0f, (float) getHeight() - 10.0f);

        // Anzahl der gesteuerten Regler
        const auto info = c.handle->getBounds().withX (c.handle->getRight() + 6).withRight (c.amount.getX() - 2);
        g.setColour (c.targets > 0 ? macroColour (m).withAlpha (0.8f) : Theme::textDim.withAlpha (0.6f));
        g.setFont (juce::FontOptions (11.0f));
        g.drawFittedText (c.targets == 0 ? juce::String ("kein Ziel")
                                         : juce::String (c.targets) + " Regler",
                          info, juce::Justification::centredLeft, 1, 0.8f);
    }
}

void MacroPanel::resized()
{
    auto area = getLocalBounds().reduced (0, 6);
    area.removeFromLeft (88);    // Titel und Hinweis
    const int cellWidth = area.getWidth() / numMacros;

    for (int m = 0; m < numMacros; ++m)
    {
        auto& c = cells[(size_t) m];
        c.bounds = area.removeFromLeft (cellWidth).withTrimmedRight (12);
        auto r = c.bounds;

        c.knob.setBounds (r.removeFromLeft (64).withSizeKeepingCentre (64, 64));
        r.removeFromLeft (6);

        // Amount ganz rechts: Beschriftung, kleiner Regler, Wert darunter
        auto amountArea = r.removeFromRight (54);
        c.amountLabel.setBounds (amountArea.removeFromTop (12));
        c.amount.setBounds (amountArea.withHeight (juce::jmin (amountArea.getHeight(), 56)));
        r.removeFromRight (4);
        c.name.setBounds (r.getX(), r.getY() + 2, r.getWidth(), 20);
        c.value.setBounds (r.getX(), r.getY() + 23, 60, 18);
        c.handle->setBounds (r.getX() + 2, r.getY() + 45, 46, 19);
    }
}

//==============================================================================
void MacroPanel::DragHandle::paint (juce::Graphics& g)
{
    const auto colour = macroColour (macro);
    auto r = getLocalBounds().toFloat().reduced (0.5f);

    g.setColour (colour.withAlpha (isMouseOverOrDragging() ? 0.45f : 0.22f));
    g.fillRect (r);
    g.setColour (colour);
    g.drawRect (r, 1.0f);

    // Symbol: Kreuz mit vier Pfeilspitzen (wie beim LFO-Griff)
    const auto icon = r.removeFromLeft (r.getHeight()).reduced (3.0f);
    const auto c = icon.getCentre();
    const float h = icon.getWidth() * 0.5f, a = h * 0.45f;
    juce::Path p;
    p.startNewSubPath (c.x - h, c.y); p.lineTo (c.x + h, c.y);
    p.startNewSubPath (c.x, c.y - h); p.lineTo (c.x, c.y + h);
    p.startNewSubPath (c.x - h + a, c.y - a); p.lineTo (c.x - h, c.y); p.lineTo (c.x - h + a, c.y + a);
    p.startNewSubPath (c.x + h - a, c.y - a); p.lineTo (c.x + h, c.y); p.lineTo (c.x + h - a, c.y + a);
    p.startNewSubPath (c.x - a, c.y - h + a); p.lineTo (c.x, c.y - h); p.lineTo (c.x + a, c.y - h + a);
    p.startNewSubPath (c.x - a, c.y + h - a); p.lineTo (c.x, c.y + h); p.lineTo (c.x + a, c.y + h - a);
    g.strokePath (p, juce::PathStrokeType (1.2f));

    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText (modSourceShortName (macroSource (macro)), r.withTrimmedRight (5.0f), juce::Justification::centredRight);
}

void MacroPanel::DragHandle::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging && e.getDistanceFromDragStart() < 3)
        return;

    dragging = true;

    if (owner.onModDrag)
        owner.onModDrag (macroSource (macro), e, false);
}

void MacroPanel::DragHandle::mouseUp (const juce::MouseEvent& e)
{
    if (dragging && owner.onModDrag)
        owner.onModDrag (macroSource (macro), e, true);

    dragging = false;
    repaint();
}
