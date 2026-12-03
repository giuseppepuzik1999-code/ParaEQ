#include "LfoPanel.h"
#include "AnalyzerComponent.h"   // bandColour

LfoPanel::LfoPanel (EQAudioProcessor& p) : processor (p)
{
    for (int l = 0; l < numLfos; ++l)
    {
        auto& t = tabs[(size_t) l];
        t.setButtonText (juce::String (l + 1));
        t.setClickingTogglesState (false);
        t.setColour (juce::TextButton::buttonOnColourId, lfoColour (l).withAlpha (0.85f));
        t.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        t.setTooltip (lfoName (l) + " bearbeiten");
        t.onClick = [this, l] { showLfo (l); };
        addAndMakeVisible (t);
    }

    addAndMakeVisible (wave);

    shapeBox.addItemList (lfoShapeNames(), 1);
    shapeBox.setTooltip ("Wellenform");
    addAndMakeVisible (shapeBox);

    hzButton.setButtonText ("Hz");
    hzButton.setTooltip ("Freie Geschwindigkeit in Hertz (Schwingungen pro Sekunde)");
    syncButton.setButtonText ("Sync");
    syncButton.setTooltip ("Tempo-Sync: Geschwindigkeit als Notenwert, laeuft im Takt der DAW mit");

    for (auto* b : { &hzButton, &syncButton })
    {
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff3a7bd5));
        addAndMakeVisible (*b);
    }

    hzButton.onClick   = [this] { setSync (false); };
    syncButton.onClick = [this] { setSync (true); };

    for (auto* s : { &rate, &division })
    {
        s->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 16);
        addChildComponent (*s);
    }

    phase.setSliderStyle (juce::Slider::LinearHorizontal);
    phase.setTextBoxStyle (juce::Slider::TextBoxRight, false, 38, 16);
    addAndMakeVisible (phase);

    for (auto* l : { &rateLabel, &phaseLabel })
    {
        l->setJustificationType (juce::Justification::centred);
        l->setFont (juce::FontOptions (12.0f));
        addAndMakeVisible (*l);
    }

    phaseLabel.setText ("Phase", juce::dontSendNotification);
    phaseLabel.setJustificationType (juce::Justification::centredLeft);

    showLfo (juce::jlimit (0, numLfos - 1, processor.editorLfo.load()));
    startTimerHz (30);
}

LfoPanel::~LfoPanel()
{
    stopTimer();
}

void LfoPanel::showLfo (int lfo)
{
    current = juce::jlimit (0, numLfos - 1, lfo);
    processor.editorLfo.store (current);

    for (int l = 0; l < numLfos; ++l)
        tabs[(size_t) l].setToggleState (l == current, juce::dontSendNotification);

    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    auto& apvts = processor.apvts;

    // Zuerst die alten Verbindungen loesen: Die neue Verbindung setzt den Regler auf den Wert
    // des neuen LFOs. Haengt die alte dann noch am Regler, schreibt sie diesen Wert in den
    // vorher angezeigten LFO (Geschwindigkeit/Form/Phase wurden so beim Reiterwechsel kopiert).
    shapeAtt.reset();
    rateAtt.reset();
    divAtt.reset();
    phaseAtt.reset();

    shapeAtt =std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, lfoParamId (current, "shape"), shapeBox);
    rateAtt  = std::make_unique<SA> (apvts, lfoParamId (current, "rate"),  rate);
    divAtt   = std::make_unique<SA> (apvts, lfoParamId (current, "div"),   division);
    phaseAtt = std::make_unique<SA> (apvts, lfoParamId (current, "phase"), phase);

    // Doppelklick: Standardwert
    for (auto [slider, suffix] : { std::pair { &rate, "rate" }, std::pair { &division, "div" }, std::pair { &phase, "phase" } })
        if (auto* param = apvts.getParameter (lfoParamId (current, suffix)))
            slider->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    for (auto* s : { &rate, &division })
        s->setColour (juce::Slider::rotarySliderFillColourId, lfoColour (current));

    updateSyncView();
    repaint();
}

void LfoPanel::setSync (bool sync)
{
    if (auto* param = processor.apvts.getParameter (lfoParamId (current, "sync")))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (sync ? 1.0f : 0.0f);
        param->endChangeGesture();
    }

    updateSyncView();
}

void LfoPanel::updateSyncView()
{
    const bool sync = processor.apvts.getRawParameterValue (lfoParamId (current, "sync"))->load() > 0.5f;

    hzButton.setToggleState (! sync, juce::dontSendNotification);
    syncButton.setToggleState (sync, juce::dontSendNotification);
    rate.setVisible (! sync);
    division.setVisible (sync);
    rateLabel.setText (sync ? "Notenwert" : "Rate", juce::dontSendNotification);
}

void LfoPanel::timerCallback()
{
    // Sync kann sich auch per Automation/Preset aendern
    const bool sync = processor.apvts.getRawParameterValue (lfoParamId (current, "sync"))->load() > 0.5f;

    if (sync != syncButton.getToggleState())
        updateSyncView();

    // Benutzte LFOs: Reiter mit farbigem Text
    for (int l = 0; l < numLfos; ++l)
        tabs[(size_t) l].setColour (juce::TextButton::textColourOffId,
                                    processor.isLfoUsed (l) ? lfoColour (l) : juce::Colours::white.withAlpha (0.7f));

    wave.repaint();
}

void LfoPanel::paint (juce::Graphics& g)
{
    g.setColour (juce::Colours::white.withAlpha (0.04f));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText ("LFO", juce::Rectangle<int> (6, 3, getWidth() - 12, 18), juce::Justification::centredLeft);
}

void LfoPanel::resized()
{
    auto area = getLocalBounds().reduced (4);

    area.removeFromTop (18);   // Titel "LFO"
    auto header = area.removeFromTop (20);
    const int tabWidth = header.getWidth() / numLfos;

    for (auto& t : tabs)
        t.setBounds (header.removeFromLeft (tabWidth).reduced (1, 0));

    area.removeFromTop (4);
    wave.setBounds (area.removeFromTop (46));
    area.removeFromTop (4);
    shapeBox.setBounds (area.removeFromTop (22));
    area.removeFromTop (4);

    auto modeRow = area.removeFromTop (20);
    hzButton.setBounds (modeRow.removeFromLeft (modeRow.getWidth() / 2).withTrimmedRight (1));
    syncButton.setBounds (modeRow.withTrimmedLeft (1));
    hzButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    syncButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    area.removeFromTop (2);
    rateLabel.setBounds (area.removeFromTop (14));
    const auto knob = area.removeFromTop (72);
    rate.setBounds (knob);
    division.setBounds (knob);

    area.removeFromTop (2);
    phaseLabel.setBounds (area.removeFromTop (14));
    phase.setBounds (area.removeFromTop (20));
}

void LfoPanel::WaveDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff1d2128));
    g.fillRoundedRectangle (r, 4.0f);

    r = r.reduced (4.0f, 5.0f);
    const int lfo = owner.current;
    const auto colour = lfoColour (lfo);
    const auto& apvts = owner.processor.apvts;
    const int shape = juce::roundToInt (apvts.getRawParameterValue (lfoParamId (lfo, "shape"))->load());
    const double offset = apvts.getRawParameterValue (lfoParamId (lfo, "phase"))->load() / 360.0;

    // Mittellinie
    g.setColour (juce::Colours::white.withAlpha (0.12f));
    g.drawHorizontalLine (juce::roundToInt (r.getCentreY()), r.getX(), r.getRight());

    // Zufallsformen: vier Perioden als Beispiel, sonst genau eine Periode
    const bool random = shape == lfoSampleHold || shape == lfoRandom;
    const double periods = random ? 4.0 : 1.0;
    juce::Path path;
    const int n = 120;

    for (int i = 0; i <= n; ++i)
    {
        const double x = (double) i / n;
        const float v = lfoShapeValue (shape, x * periods + (random ? 0.0 : offset), lfo + 1);
        const float px = r.getX() + r.getWidth() * (float) x;
        const float py = r.getCentreY() - v * r.getHeight() * 0.5f;

        if (i == 0) path.startNewSubPath (px, py);
        else        path.lineTo (px, py);
    }

    g.setColour (colour.withAlpha (0.85f));
    g.strokePath (path, juce::PathStrokeType (1.6f));

    // Momentane Position
    const float ph = owner.processor.getLfoPhase (lfo);
    const float value = owner.processor.getLfoValue (lfo);
    const float px = r.getX() + r.getWidth() * (random ? std::fmod (ph * 0.25f + 0.0f, 1.0f) : std::fmod (ph - (float) offset + 1.0f, 1.0f));
    const float py = r.getCentreY() - value * r.getHeight() * 0.5f;

    g.setColour (juce::Colours::white);
    g.fillEllipse (px - 3.5f, py - 3.5f, 7.0f, 7.0f);
}

//==============================================================================
ModPanel::ModPanel (EQAudioProcessor& p, int stageIndex, int slotIndex, bool rangeMode)
    : processor (p), stage (stageIndex), slot (slotIndex)
{
    const juce::String bandName = slot == lowCutSlot  ? juce::String ("Low Cut")
                                : slot == highCutSlot ? juce::String ("High Cut")
                                : (rangeMode ? "Bereich " : "Band ") + juce::String (slot + 1);

    title.setText (bandName + juce::String::fromUTF8 (" \xe2\x80\x93 LFO-Modulation"), juce::dontSendNotification);
    title.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    title.setColour (juce::Label::textColourId, bandColour (slot));
    addAndMakeVisible (title);

    closeButton.setButtonText (juce::String::fromUTF8 ("\xc3\x97"));
    closeButton.setTooltip ("Schliessen");
    closeButton.onClick = [this] { if (onClose) onClose(); };
    addAndMakeVisible (closeButton);

    sourceBox.addItem ("Aus", 1);
    for (int l = 0; l < numLfos; ++l)
        sourceBox.addItem (lfoName (l), l + 2);

    sourceBox.setTooltip ("Welcher LFO dieses Band moduliert");
    addAndMakeVisible (sourceBox);
    sourceAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (processor.apvts, modSourceId (stage, slot), sourceBox);

    static const char* names[] { "Freq", "Gain", "Q", "Thresh", "Range" };

    for (int t = 0; t < numModTargets; ++t)
    {
        if (! slotHasModTarget (slot, t))
            continue;

        // Range-Modus: kein Q; Freq = untere Grenze
        if (rangeMode && ! isCutSlot (slot) && t == modQ)
            continue;

        targets.push_back (t);

        auto& label = labels[(size_t) t];
        label.setText (isCutSlot (slot) && t == modQ ? juce::String ("Reso")
                       : rangeMode && t == modFreq   ? juce::String ("Grenze")
                                                     : juce::String (names[t]), juce::dontSendNotification);
        label.setFont (juce::FontOptions (12.0f));
        addAndMakeVisible (label);

        auto& s = depths[(size_t) t];
        s.setSliderStyle (juce::Slider::LinearBar);
        s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 18);
        s.setDoubleClickReturnValue (true, 0.0);
        s.setTooltip ("Tiefe in Prozent des Reglerwegs (negativ = gegenlaeufig). Doppelklick = 0");
        addAndMakeVisible (s);
        depthAtts[(size_t) t] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            processor.apvts, modDepthId (stage, slot, t), s);
    }

    setSize (panelWidth, getPreferredHeight());
}

ModPanel::~ModPanel() = default;

int ModPanel::getPreferredHeight() const
{
    return 8 + 22 + 6 + 24 + 8 + (int) targets.size() * 26 + 22;
}

void ModPanel::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xf0262a31));
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (bandColour (slot).withAlpha (0.9f));
    g.drawRoundedRectangle (r.reduced (0.75f), 8.0f, 1.5f);

    g.setColour (juce::Colours::white.withAlpha (0.5f));
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("Tiefe in % des Reglerwegs, Doppelklick = 0", getLocalBounds().removeFromBottom (22).reduced (10, 0),
                juce::Justification::centredLeft);
}

void ModPanel::resized()
{
    auto area = getLocalBounds().reduced (10, 8);
    auto header = area.removeFromTop (22);
    closeButton.setBounds (header.removeFromRight (22));
    title.setBounds (header);

    area.removeFromTop (6);
    sourceBox.setBounds (area.removeFromTop (24));
    area.removeFromTop (8);

    for (int t : targets)
    {
        auto row = area.removeFromTop (26).withTrimmedBottom (4);
        labels[(size_t) t].setBounds (row.removeFromLeft (56));
        depths[(size_t) t].setBounds (row);
    }
}

//==============================================================================
ModRingOverlay::ModRingOverlay (EQAudioProcessor& p, int stageIndex, int slotIndex)
    : processor (p), stage (stageIndex), slot (slotIndex)
{
    setInterceptsMouseClicks (false, false);
}

void ModRingOverlay::refresh()
{
    const bool active = processor.getBandMod (stage, slot).isActive();

    if (active || wasActive)
        repaint();

    wasActive = active;
}

void ModRingOverlay::paint (juce::Graphics& g)
{
    const auto mod = processor.getBandMod (stage, slot);

    if (! mod.isActive())
        return;

    const auto colour = lfoColour (mod.lfo);
    const float lfo = processor.getLfoValue (mod.lfo);

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = sliders[(size_t) t];

        if (s == nullptr || ! s->isVisible() || ! mod.modulates (t))
            continue;

        const float depth = mod.depth[(size_t) t];
        const float base = (float) s->valueToProportionOfLength (s->getValue());
        const float lo  = juce::jlimit (0.0f, 1.0f, base - std::abs (depth));
        const float hi  = juce::jlimit (0.0f, 1.0f, base + std::abs (depth));
        const float now = juce::jlimit (0.0f, 1.0f, base + depth * lfo);
        const auto offset = s->getPosition() - getPosition();

        if (s->isRotary())
        {
            // Gleiche Geometrie wie der Drehregler (LookAndFeel_V4), Ring etwas ausserhalb
            const auto layout = s->getLookAndFeel().getSliderLayout (*s);
            const auto bounds = layout.sliderBounds.toFloat().translated ((float) offset.x, (float) offset.y).reduced (10.0f);
            const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
            const float ringRadius = radius + 3.5f;
            const auto centre = bounds.getCentre();
            const auto rp = s->getRotaryParameters();
            auto angle = [&rp] (float prop) { return rp.startAngleRadians + prop * (rp.endAngleRadians - rp.startAngleRadians); };

            juce::Path arc;
            arc.addCentredArc (centre.x, centre.y, ringRadius, ringRadius, 0.0f, angle (lo), angle (hi), true);
            g.setColour (colour.withAlpha (0.55f));
            g.strokePath (arc, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const auto dot = centre.getPointOnCircumference (ringRadius, angle (now));
            g.setColour (colour);
            g.fillEllipse (dot.x - 3.0f, dot.y - 3.0f, 6.0f, 6.0f);
        }
        else
        {
            // Fader: senkrechter Balken rechts neben der Schiene
            auto yOf = [s, offset] (float prop) { return (float) s->getPositionOfValue (s->proportionOfLengthToValue (prop)) + (float) offset.y; };
            const float x = (float) offset.x + (float) s->getWidth() * 0.5f + 9.0f;
            const float y0 = yOf (hi), y1 = yOf (lo);

            g.setColour (colour.withAlpha (0.55f));
            g.fillRoundedRectangle (x - 1.5f, juce::jmin (y0, y1), 3.0f, std::abs (y1 - y0), 1.5f);
            g.setColour (colour);
            g.fillEllipse (x - 3.0f, yOf (now) - 3.0f, 6.0f, 6.0f);
        }
    }
}
