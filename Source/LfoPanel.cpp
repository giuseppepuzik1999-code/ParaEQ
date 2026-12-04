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

    dragHandle.setTooltip ("Auf einen Regler ziehen (Freq, Gain, Q, Thresh, Range), um ihn mit diesem LFO zu bewegen");
    addAndMakeVisible (dragHandle);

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
    dragHandle.repaint();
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

    dragHandle.setBounds (getWidth() - 4 - 44, 4, 44, 16);   // Griff rechts neben dem Titel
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

    // Zufallsformen: die vier Perioden, in denen der LFO gerade laeuft (die Zufallswerte haengen
    // von der Periode ab, sonst laeuft der Punkt neben der Linie), sonst genau eine Periode
    const bool random = shape == lfoSampleHold || shape == lfoRandom;
    const double periods = random ? 4.0 : 1.0;
    const double cycles = owner.processor.getLfoCycles (lfo);
    const double page = random ? std::floor (cycles / periods) * periods : 0.0;
    juce::Path path;
    const int n = 120;

    for (int i = 0; i <= n; ++i)
    {
        const double x = (double) i / n;
        const float v = lfoShapeValue (shape, page + x * periods + (random ? 0.0 : offset), lfo + 1);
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
    const float px = r.getX() + r.getWidth() * (random ? (float) juce::jlimit (0.0, 1.0, (cycles - page) / periods)
                                                       : std::fmod (ph - (float) offset + 1.0f, 1.0f));
    const float py = r.getCentreY() - value * r.getHeight() * 0.5f;

    g.setColour (juce::Colours::white);
    g.fillEllipse (px - 3.5f, py - 3.5f, 7.0f, 7.0f);
}

//==============================================================================
void LfoPanel::DragHandle::paint (juce::Graphics& g)
{
    const auto colour = lfoColour (owner.current);
    auto r = getLocalBounds().toFloat().reduced (0.5f);

    g.setColour (colour.withAlpha (isMouseOverOrDragging() ? 0.45f : 0.25f));
    g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    g.setColour (colour);
    g.drawRoundedRectangle (r, r.getHeight() * 0.5f, 1.0f);

    // Symbol: Kreuz mit vier Pfeilspitzen (verschieben)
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
    g.drawText (juce::String (owner.current + 1), r.withTrimmedRight (5.0f), juce::Justification::centredRight);
}

void LfoPanel::DragHandle::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging && e.getDistanceFromDragStart() < 3)
        return;

    dragging = true;

    if (owner.onModDrag)
        owner.onModDrag (owner.current, e, false);
}

void LfoPanel::DragHandle::mouseUp (const juce::MouseEvent& e)
{
    if (dragging && owner.onModDrag)
        owner.onModDrag (owner.current, e, true);

    dragging = false;
    repaint();
}

//==============================================================================
ModDepthKnob::ModDepthKnob (EQAudioProcessor& p, int stageIndex, int slotIndex, int targetIndex, const juce::String& name)
    : processor (p), stage (stageIndex), slot (slotIndex), target (targetIndex), targetName (name)
{
    setSliderStyle (juce::Slider::RotaryVerticalDrag);
    setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    setMouseDragSensitivity (160);
    setVelocityBasedMode (false);
    setDoubleClickReturnValue (true, 0.0);
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        processor.apvts, modDepthId (stage, slot, target), *this);
    setVisible (false);
}

ModDepthKnob::~ModDepthKnob() = default;

void ModDepthKnob::refresh (bool sliderVisible)
{
    const auto mod = processor.getBandMod (stage, slot);
    const int now = mod.lfo[(size_t) target];
    const bool show = sliderVisible && now >= 0;

    if (show != isVisible())
        setVisible (show);

    if (now != lfo)
    {
        lfo = now;
        repaint();
    }
}

void ModDepthKnob::paint (juce::Graphics& g)
{
    if (lfo < 0)
        return;

    const auto colour = lfoColour (lfo);
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    const auto c = r.getCentre();
    const float radius = r.getWidth() * 0.5f;
    const float depth = (float) getValue() / 100.0f;

    g.setColour (juce::Colour (0xff15181d));
    g.fillEllipse (r);
    g.setColour (colour.withAlpha (isMouseOverOrDragging() ? 1.0f : 0.7f));
    g.drawEllipse (r, 1.0f);

    // Tiefe als Bogen von oben (0) nach rechts (+) bzw. links (-)
    if (std::abs (depth) > 0.0005f)
    {
        const float span = juce::MathConstants<float>::pi * 0.8f;
        juce::Path arc;
        arc.addCentredArc (c.x, c.y, radius - 2.5f, radius - 2.5f, 0.0f, 0.0f, depth * span, true);
        g.setColour (colour);
        g.strokePath (arc, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Mittelpunkt in LFO-Farbe
    g.setColour (colour);
    g.fillEllipse (c.x - 1.5f, c.y - 1.5f, 3.0f, 3.0f);
}

void ModDepthKnob::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        showMenu();
        return;
    }

    juce::Slider::mouseDown (e);
}

juce::String ModDepthKnob::getTooltip()
{
    if (lfo < 0)
        return {};

    return lfoName (lfo) + " > " + targetName + ": " + getTextFromValue (getValue())
         + "\nZiehen = Tiefe, Doppelklick = 0, Rechtsklick = Entfernen";
}

void ModDepthKnob::showMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader (lfoName (lfo) + " > " + targetName);
    menu.addItem (1, "Modulation entfernen");
    menu.addItem (2, "Tiefe umkehren", std::abs (getValue()) > 0.05);
    menu.addItem (3, "Tiefe auf 0");
    menu.addSeparator();

    for (int l = 0; l < numLfos; ++l)
        menu.addItem (10 + l, "Auf " + lfoName (l) + " umstellen", l != lfo, l == lfo);

    juce::Component::SafePointer<ModDepthKnob> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        auto& self = *safe;

        if (result == 1)
            self.processor.removeLfo (self.stage, self.slot, self.target);
        else if (result == 2)
            self.setValue (-self.getValue(), juce::sendNotificationSync);
        else if (result == 3)
            self.setValue (0.0, juce::sendNotificationSync);
        else if (result >= 10)
            self.processor.assignLfo (self.stage, self.slot, self.target, result - 10);

        self.refresh (true);
    });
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

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = sliders[(size_t) t];

        if (s == nullptr || ! s->isVisible() || ! mod.modulates (t))
            continue;

        const auto colour = lfoColour (mod.lfo[(size_t) t]);
        const float lfo = processor.getLfoValue (mod.lfo[(size_t) t]);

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
