#include "LfoPanel.h"
#include "AnalyzerComponent.h"   // bandColour
#include "ParaLookAndFeel.h"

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

    dragHandle.setTooltip ("Auf einen Regler ziehen (Freq, Gain, Q, Thresh, Range oder Rate/Amount/Phase eines anderen LFOs), "
                           "um ihn mit diesem LFO zu bewegen. Beim Ziehen ueber einen Reiter fahren zeigt den anderen LFO.");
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
        b->setColour (juce::TextButton::buttonOnColourId, Theme::accentFill);
        addAndMakeVisible (*b);
    }

    hzButton.onClick   = [this] { setSync (false); };
    syncButton.onClick = [this] { setSync (true); };

    for (auto* s : { &rate, &division, &amount })
    {
        s->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        addChildComponent (*s);
    }

    amount.setVisible (true);
    amount.setTooltip ("Amount: wie stark dieser LFO alle Regler bewegt, denen er zugewiesen ist. "
                       "0 = aus, negativ = gegenlaeufig. Doppelklick = 100 %");

    phase.setSliderStyle (juce::Slider::LinearHorizontal);
    phase.setTextBoxStyle (juce::Slider::TextBoxRight, false, 38, 16);
    addAndMakeVisible (phase);

    for (auto* l : { &rateLabel, &phaseLabel, &amountLabel })
    {
        l->setJustificationType (juce::Justification::centred);
        l->setFont (juce::FontOptions (11.5f, juce::Font::bold));
        l->setColour (juce::Label::textColourId, Theme::textDim);
        addAndMakeVisible (*l);
    }

    phaseLabel.setText ("PHASE", juce::dontSendNotification);
    amountLabel.setText ("AMOUNT", juce::dontSendNotification);
    amount.getProperties().set ("bipolar", true);
    enableWheelSelection (shapeBox);
    phaseLabel.setJustificationType (juce::Justification::centredLeft);

    // Ringe ueber den Reglern, Rechtsklick-Menue fuer die Modulation der LFO-Regler
    addAndMakeVisible (rings);

    for (auto* s : { &rate, &division, &amount, &phase })
        s->addMouseListener (this, true);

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
    amountAtt.reset();

    shapeAtt =std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, lfoParamId (current, "shape"), shapeBox);
    rateAtt  = std::make_unique<SA> (apvts, lfoParamId (current, "rate"),  rate);
    divAtt   = std::make_unique<SA> (apvts, lfoParamId (current, "div"),   division);
    phaseAtt = std::make_unique<SA> (apvts, lfoParamId (current, "phase"), phase);
    amountAtt = std::make_unique<SA> (apvts, lfoParamId (current, "amount"), amount);

    // Doppelklick: Standardwert
    for (auto [slider, suffix] : { std::pair { &rate, "rate" }, std::pair { &division, "div" }, std::pair { &phase, "phase" }, std::pair { &amount, "amount" } })
        if (auto* param = apvts.getParameter (lfoParamId (current, suffix)))
            slider->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    for (auto* s : { &rate, &division, &amount })
        s->setColour (juce::Slider::rotarySliderFillColourId, lfoColour (current));

    phase.setColour (juce::Slider::trackColourId, lfoColour (current));

    updateSyncView();
    dragHandle.repaint();
    repaint();

    if (onLfoShown)
        onLfoShown();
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
    rateLabel.setText (sync ? "NOTENWERT" : "RATE", juce::dontSendNotification);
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
    rings.repaint();
}

juce::Slider* LfoPanel::getTargetSlider (int target)
{
    switch (target)
    {
        case lfoModRate:   return rate.isVisible() ? &rate : &division;
        case lfoModAmount: return &amount;
        case lfoModPhase:  return &phase;
        default:           return nullptr;
    }
}

int LfoPanel::tabAt (juce::Point<int> pos) const
{
    for (int l = 0; l < numLfos; ++l)
        if (tabs[(size_t) l].getBounds().contains (pos))
            return l;

    return -1;
}

void LfoPanel::mouseDown (const juce::MouseEvent& e)
{
    // Rechtsklick auf einen LFO-Regler, der moduliert wird: Menue (entfernen, umstellen, Tiefe)
    if (! e.mods.isPopupMenu() || onModMenu == nullptr)
        return;

    for (int t = 0; t < numLfoModTargets; ++t)
    {
        auto* s = getTargetSlider (t);

        if (s != nullptr && (e.eventComponent == s || s->isParentOf (e.eventComponent))
            && processor.getLfoTargetMod (current, t).source >= 0)
        {
            onModMenu (t, *s);
            return;
        }
    }
}

void LfoPanel::paint (juce::Graphics& g)
{
    // Hintergrund und farbige Oberkante zeichnet die Oberflaeche (Feld "LFO")
    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f, juce::Font::bold));
    g.drawText ("LFO", juce::Rectangle<int> (13, 7, 60, 14), juce::Justification::centredLeft);
}

void LfoPanel::resized()
{
    auto area = getLocalBounds().reduced (12, 6);

    dragHandle.setBounds (getWidth() - 12 - 56, 4, 56, 20);   // Griff rechts neben dem Titel
    area.removeFromTop (22);   // Titel "LFO"
    auto header = area.removeFromTop (26);
    const int tabWidth = (header.getWidth() + 4) / numLfos;

    for (auto& t : tabs)
        t.setBounds (header.removeFromLeft (tabWidth).withTrimmedRight (4));

    area.removeFromTop (8);
    wave.setBounds (area.removeFromTop (72));
    area.removeFromTop (8);

    auto row = area.removeFromTop (26);
    shapeBox.setBounds (row.removeFromLeft (row.getWidth() / 2 + 10));
    row.removeFromLeft (6);
    hzButton.setBounds (row.removeFromLeft (row.getWidth() / 2));
    syncButton.setBounds (row);
    hzButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    syncButton.setConnectedEdges (juce::Button::ConnectedOnLeft);

    // Rate (bzw. Notenwert) und Amount nebeneinander
    area.removeFromTop (10);
    auto labels = area.removeFromTop (16);
    auto knobs = area.removeFromTop (100);
    const int half = knobs.getWidth() / 2;
    rateLabel.setBounds (labels.removeFromLeft (half));
    amountLabel.setBounds (labels);
    const auto knob = knobs.removeFromLeft (half);
    rate.setBounds (knob);
    division.setBounds (knob);
    amount.setBounds (knobs);

    area.removeFromTop (6);
    auto phaseRow = area.removeFromTop (22);
    phaseLabel.setBounds (phaseRow.removeFromLeft (52));
    phase.setBounds (phaseRow);

    rings.setBounds (getLocalBounds());
    rings.toFront (false);
}

void LfoPanel::WaveDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colours::black);
    g.fillRect (r);

    r = r.reduced (4.0f, 5.0f);
    const int lfo = owner.current;
    const auto colour = lfoColour (lfo);
    const auto& apvts = owner.processor.apvts;
    const int shape = juce::roundToInt (apvts.getRawParameterValue (lfoParamId (lfo, "shape"))->load());
    const double offset = owner.processor.getLfoOffsetNow (lfo);   // inkl. Modulation der Phase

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
    g.fillRect (r);
    g.setColour (colour);
    g.drawRect (r, 1.0f);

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

    if (! dragging)
        source = owner.current;

    dragging = true;

    if (owner.onModDrag)
        owner.onModDrag (source, e, false);
}

void LfoPanel::DragHandle::mouseUp (const juce::MouseEvent& e)
{
    if (dragging && owner.onModDrag)
        owner.onModDrag (source, e, true);

    dragging = false;
    repaint();
}

//==============================================================================
ModRingOverlay::ModRingOverlay (EQAudioProcessor& p, int stageIndex, int slotIndex)
    : processor (p), stage (stageIndex), slot (slotIndex)
{
    setInterceptsMouseClicks (false, false);
}

void ModRingOverlay::refresh()
{
    const bool active = processor.getBandModRaw (stage, slot).isActive();

    if (active || wasActive)
        repaint();

    wasActive = active;
}

void ModRingOverlay::paint (juce::Graphics& g)
{
    const auto mod = processor.getBandModRaw (stage, slot);

    if (! mod.isActive())
        return;

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = sliders[(size_t) t];

        if (s == nullptr || ! s->isVisible() || ! mod.modulates (t))
            continue;

        const int source = mod.lfo[(size_t) t];
        const auto colour = modSourceColour (source);
        const float lfo = processor.getModSourceOutput (source);

        // LFO: Bereich um den Grundwert (+-Tiefe * Amount). Makro: vom Grundwert bis Grundwert + Tiefe * Amount.
        const bool macro = isMacroSource (source);
        const float depth = mod.depth[(size_t) t] * (macro ? processor.getModSourceAmountNow (source) : std::abs (processor.getLfoAmountNow (source)));
        const float base = (float) s->valueToProportionOfLength (s->getValue());
        const float lo  = juce::jlimit (0.0f, 1.0f, macro ? juce::jmin (base, base + depth) : base - std::abs (depth));
        const float hi  = juce::jlimit (0.0f, 1.0f, macro ? juce::jmax (base, base + depth) : base + std::abs (depth));
        const float now = juce::jlimit (0.0f, 1.0f, base + mod.depth[(size_t) t] * lfo);

        paintModRing (g, *s, s->getPosition() - getPosition(), colour, lo, hi, now);
    }
}

void paintModRing (juce::Graphics& g, juce::Slider& s, juce::Point<int> offset, juce::Colour colour,
                   float lo, float hi, float now)
{
    if (s.isRotary())
    {
        // Gleiche Geometrie wie der Drehregler (LookAndFeel_V4), Ring etwas ausserhalb
        const auto layout = s.getLookAndFeel().getSliderLayout (s);
        const auto knob = Theme::knobGeometry (layout.sliderBounds.toFloat().translated ((float) offset.x, (float) offset.y));
        const float ringRadius = knob.modRadius;
        const auto centre = knob.centre;
        const auto rp = s.getRotaryParameters();
        auto angle = [&rp] (float prop) { return rp.startAngleRadians + prop * (rp.endAngleRadians - rp.startAngleRadians); };

        juce::Path arc;
        arc.addCentredArc (centre.x, centre.y, ringRadius, ringRadius, 0.0f, angle (lo), angle (hi), true);
        g.setColour (colour.withAlpha (0.55f));
        g.strokePath (arc, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const auto dot = centre.getPointOnCircumference (ringRadius, angle (now));
        g.setColour (colour);
        g.fillEllipse (dot.x - 3.0f, dot.y - 3.0f, 6.0f, 6.0f);
    }
    else if (s.isHorizontal())
    {
        // Waagerechter Regler (Phase): Balken unter der Schiene
        auto xOf = [&s, offset] (float prop) { return (float) s.getPositionOfValue (s.proportionOfLengthToValue (prop)) + (float) offset.x; };
        const float y = (float) offset.y + (float) s.getHeight() * 0.5f + 7.0f;
        const float x0 = xOf (lo), x1 = xOf (hi);

        g.setColour (colour.withAlpha (0.55f));
        g.fillRoundedRectangle (juce::jmin (x0, x1), y - 1.5f, juce::jmax (3.0f, std::abs (x1 - x0)), 3.0f, 1.5f);
        g.setColour (colour);
        g.fillEllipse (xOf (now) - 3.0f, y - 3.0f, 6.0f, 6.0f);
    }
    else
    {
        // Fader: senkrechter Balken rechts neben der Schiene
        auto yOf = [&s, offset] (float prop) { return (float) s.getPositionOfValue (s.proportionOfLengthToValue (prop)) + (float) offset.y; };
        const float x = (float) offset.x + (float) s.getWidth() * 0.5f + 9.0f;
        const float y0 = yOf (hi), y1 = yOf (lo);

        g.setColour (colour.withAlpha (0.55f));
        g.fillRoundedRectangle (x - 1.5f, juce::jmin (y0, y1), 3.0f, std::abs (y1 - y0), 1.5f);
        g.setColour (colour);
        g.fillEllipse (x - 3.0f, yOf (now) - 3.0f, 6.0f, 6.0f);
    }
}

//==============================================================================
void LfoPanel::RingOverlay::paint (juce::Graphics& g)
{
    const int lfo = owner.current;

    for (int t = 0; t < numLfoModTargets; ++t)
    {
        const auto mod = owner.processor.getLfoTargetMod (lfo, t);
        auto* s = owner.getTargetSlider (t);

        if (s == nullptr || ! s->isVisible() || ! mod.modulates())
            continue;

        const int source = mod.source;
        const bool macro = isMacroSource (source);
        const auto colour = modSourceColour (source);
        const float value = owner.processor.getModSourceOutput (source);
        const float depth = mod.depth * (macro ? owner.processor.getModSourceAmountNow (source) : std::abs (owner.processor.getLfoAmountNow (source)));
        const float base = (float) s->valueToProportionOfLength (s->getValue());
        const bool wraps = (t == lfoModPhase);
        auto clampOrWrap = [wraps] (float v) { return wraps ? v - std::floor (v) : juce::jlimit (0.0f, 1.0f, v); };

        const float lo  = juce::jlimit (0.0f, 1.0f, macro ? juce::jmin (base, base + depth) : base - std::abs (depth));
        const float hi  = juce::jlimit (0.0f, 1.0f, macro ? juce::jmax (base, base + depth) : base + std::abs (depth));
        const float now = clampOrWrap (base + mod.depth * value);

        paintModRing (g, *s, s->getPosition(), colour, wraps && std::abs (depth) >= 0.5f ? 0.0f : lo,
                      wraps && std::abs (depth) >= 0.5f ? 1.0f : hi, now);
    }
}
