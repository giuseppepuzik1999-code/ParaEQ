#include "PluginEditor.h"

namespace
{
    constexpr int cutColumnWidth  = 112;   // Low Cut / High Cut
    constexpr int bandColumnWidth = 124;   // normale Baender
    constexpr int addColumnWidth  = 72;    // Knopf "+ Band"
    constexpr int scrollBarSpace  = 10;
}

EditorContent::EditorContent (EQAudioProcessor& p, int stageIndex)
    : audioProcessor (p), stage (stageIndex), analyzer (p, stageIndex), lfoPanel (p)
{
    addAndMakeVisible (analyzer);
    analyzer.onBandSelected = [this] (int band) { selectBand (band); };
    analyzer.onBandsChanged = [this] { layoutBands(); };

    // Scrollbarer Bereich fuer die Baender
    viewport.setViewedComponent (&strip, false);
    viewport.setScrollBarsShown (false, true, false, false);
    viewport.setScrollBarThickness (scrollBarSpace - 2);
    addAndMakeVisible (viewport);
    strip.onPaint = [this] (juce::Graphics& g)
    {
        for (int b = 0; b < maxBands; ++b)
            if (usedState[(size_t) b])
                paintColumn (g, b);
    };
    strip.addMouseListener (this, false);   // Klick auf eine freie Stelle einer Spalte

    addButton.setButtonText ("+ Band");
    addButton.setTooltip ("Neues Band hinzufuegen (oder Doppelklick in den Analyzer)");
    addButton.onClick = [this] { addBandFromButton(); };
    strip.addAndMakeVisible (addButton);

    for (int i = 0; i < numSlots; ++i)
        setupBand (i);

    setupKnob (*this, outGain, outGainLabel, "Output");
    outGainAtt = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::outGain, outGain);

    addAndMakeVisible (lfoPanel);
    lfoPanel.onModDrag = [this] (int lfo, const juce::MouseEvent& e, bool released) { handleModDrag (lfo, e, released); };
    addChildComponent (dragOverlay);

    rangeView = audioProcessor.isRangeMode (stage);
    selectedBand = audioProcessor.isBandUsed (stage, 0) ? 0 : lowCutSlot;
    analyzer.setSelectedBand (selectedBand);

    setSize (baseWidth, baseHeight);
    layoutBands();
    startTimerHz (30);   // fluessige Anzeige der LFO-Modulation an den Reglern
}

EditorContent::~EditorContent()
{
    stopTimer();
}

void EditorContent::setupBand (int i)
{
    auto& apvts = audioProcessor.apvts;
    auto& b = bands[(size_t) i];
    const bool cut = isCutSlot (i);

    // Low Cut / High Cut liegen direkt in der Oberflaeche, die Baender im scrollbaren Bereich
    juce::Component& parent = cut ? static_cast<juce::Component&> (*this) : strip;

    b.onButton.setButtonText (i == lowCutSlot  ? "Low Cut"
                            : i == highCutSlot ? "High Cut"
                                               : "Band " + juce::String (i + 1));
    parent.addAndMakeVisible (b.onButton);

    setupKnob (parent, b.freq,  b.freqLabel,  "Freq");
    setupKnob (parent, b.slope, b.slopeLabel, "Order");
    setupKnob (parent, b.q,     b.qLabel,     cut ? "Reso" : "Q");

    b.onAtt    = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "on"),    b.onButton);
    b.slopeAtt = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "slope"), b.slope);
    b.freqAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "freq"),  b.freq);
    b.qAtt     = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "q"),     b.q);

    std::vector<std::pair<juce::Slider*, const char*>> resettable { { &b.freq, "freq" }, { &b.slope, "slope" }, { &b.q, "q" } };

    if (! cut)
    {
        b.removeButton.setButtonText (juce::String::fromUTF8 ("\xc3\x97"));   // Malzeichen
        b.removeButton.setTooltip ("Band entfernen");
        b.removeButton.onClick = [this, i] { analyzer.removeBand (i); };
        strip.addAndMakeVisible (b.removeButton);

        // Typ: nur Peak und Shelves (Low/High Cut sind eigene Filter)
        b.typeBox.onChange = [this, i]
        {
            if (syncingType)
                return;

            if (auto* param = audioProcessor.apvts.getParameter (paramId (stage, i, "type")))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 ((float) (bands[(size_t) i].typeBox.getSelectedId() - 1)));
                param->endChangeGesture();
            }

            updateBandEnablement (i);
        };
        strip.addAndMakeVisible (b.typeBox);
        syncTypeBox (i);

        // Spectral-Modus: Dynamik pro Frequenz statt fuer das ganze Band
        b.spectralButton.setButtonText ("Spectral");
        b.spectralButton.setClickingTogglesState (true);
        b.spectralButton.setTooltip ("Spectral: Nur die Frequenzen im Band, die den Threshold ueberschreiten, "
                                     "werden geregelt. Der Rest des Bands bleibt unberuehrt. "
                                     "Bringt ca. 43 ms Latenz (gleicht die DAW automatisch aus).");
        b.spectralButton.setColour (juce::TextButton::buttonOnColourId, bandColour (i).withAlpha (0.75f));
        b.spectralButton.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        strip.addAndMakeVisible (b.spectralButton);
        b.spectralAtt = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "spectral"), b.spectralButton);

        // Range-Modus: weicher Uebergang (statt Typ-Auswahl)
        b.smoothButton.setButtonText ("Smooth");
        b.smoothButton.setClickingTogglesState (true);
        b.smoothButton.setTooltip ("Smooth: weicher Uebergang zu den Nachbarbereichen (6 statt 24 dB/Oktave). "
                                   "Hilft, wenn benachbarte Bereiche sehr verschiedenen Gain haben.");
        b.smoothButton.setColour (juce::TextButton::buttonOnColourId, bandColour (i).withAlpha (0.75f));
        b.smoothButton.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        strip.addChildComponent (b.smoothButton);
        b.smoothAtt = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "smooth"), b.smoothButton);

        setupKnob (strip, b.gain,    b.gainLabel,    "Gain");
        setupKnob (strip, b.thresh,  b.threshLabel,  "Thresh");
        setupKnob (strip, b.range,   b.rangeLabel,   "Range");
        setupKnob (strip, b.attack,  b.attackLabel,  "Att");
        setupKnob (strip, b.release, b.releaseLabel, "Rel");

        // Gain als schmaler, senkrechter Fader
        b.gain.setSliderStyle (juce::Slider::LinearVertical);

        // Attack/Release sind dem Threshold untergeordnet: kleiner und in gedaempfter Schrift
        for (auto* l : { &b.attackLabel, &b.releaseLabel })
        {
            l->setFont (juce::FontOptions (11.0f));
            l->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
        }

        b.gainAtt    = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "gain"),    b.gain);
        b.threshAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "thresh"),  b.thresh);
        b.rangeAtt   = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "range"),   b.range);
        b.attackAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "attack"),  b.attack);
        b.releaseAtt = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "release"), b.release);

        resettable.insert (resettable.end(), { { &b.gain, "gain" }, { &b.thresh, "thresh" }, { &b.range, "range" },
                                               { &b.attack, "attack" }, { &b.release, "release" } });

        b.range.onValueChange = [this, i] { updateBandEnablement (i); };
    }

    // Kurze Anzeige der Filterordnung, damit sie in den schmalen Textkasten passt
    b.slope.textFromValueFunction = [] (double v)
    {
        const int index = juce::jlimit (0, numSlopes - 1, juce::roundToInt (v));
        return juce::String (6 * slopeOrders[(size_t) index]) + " dB";
    };
    b.slope.updateText();

    // Doppelklick setzt jeden Regler auf seinen Standardwert zurueck (Range z. B. auf "Off")
    for (auto [slider, suffix] : resettable)
        if (auto* param = apvts.getParameter (paramId (stage, i, suffix)))
            slider->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    b.slope.onValueChange = [this, i] { updateBandEnablement (i); };
    updateBandEnablement (i);

    // LFO-Modulation: Ringe zeigen die Modulation an den Reglern (Zuweisung per Drag & Drop aus dem
    // LFO-Fenster, Staerke ueber den Amount des LFOs, Rechtsklick auf den Regler = entfernen)
    b.modRings = std::make_unique<ModRingOverlay> (audioProcessor, stage, i);
    b.modRings->sliders = { &b.freq, cut ? nullptr : &b.gain, &b.q, cut ? nullptr : &b.thresh, cut ? nullptr : &b.range };
    parent.addAndMakeVisible (*b.modRings);

    for (juce::Component* c : std::initializer_list<juce::Component*> {
             &b.onButton, &b.spectralButton, &b.smoothButton, &b.typeBox, &b.freq, &b.slope, &b.gain, &b.q, &b.thresh, &b.range,
             &b.attack, &b.release, &b.freqLabel, &b.slopeLabel, &b.gainLabel, &b.qLabel, &b.threshLabel, &b.rangeLabel,
             &b.attackLabel, &b.releaseLabel })
        registerForSelection (*c, i);
}

juce::Slider* EditorContent::getModTargetSlider (int slot, int target)
{
    auto& b = bands[(size_t) slot];

    if (! slotHasModTarget (slot, target))
        return nullptr;

    // Range-Modus: kein Q bei den Bereichen
    if (rangeView && ! isCutSlot (slot) && target == modQ)
        return nullptr;

    switch (target)
    {
        case modFreq:   return &b.freq;
        case modGain:   return &b.gain;
        case modQ:      return &b.q;
        case modThresh: return &b.thresh;
        case modRange:  return &b.range;
        default:        return nullptr;
    }
}

bool EditorContent::showModMenu (const juce::MouseEvent& e)
{
    // Welcher Regler wurde angeklickt (auch Textkasten des Reglers)?
    for (int slot = 0; slot < numSlots; ++slot)
    {
        if (! isCutSlot (slot) && ! usedState[(size_t) slot])
            continue;

        for (int t = 0; t < numModTargets; ++t)
        {
            auto* s = getModTargetSlider (slot, t);

            if (s == nullptr || (e.eventComponent != s && ! s->isParentOf (e.eventComponent)))
                continue;

            const auto mod = audioProcessor.getBandMod (stage, slot);
            const int lfo = mod.lfo[(size_t) t];

            if (lfo < 0)
                return false;

            static const char* names[] { "Freq", "Gain", "Q", "Thresh", "Range" };
            const juce::String name = isCutSlot (slot) && t == modQ ? juce::String ("Reso") : juce::String (names[t]);

            juce::PopupMenu menu;
            menu.addSectionHeader (lfoName (lfo) + " > " + name);
            menu.addItem (1, "Modulation entfernen");
            menu.addSeparator();

            for (int l = 0; l < numLfos; ++l)
                menu.addItem (10 + l, "Auf " + lfoName (l) + " umstellen", l != lfo, l == lfo);

            juce::Component::SafePointer<EditorContent> safe (this);
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (s), [safe, slot, t] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;

                if (result == 1)
                    safe->audioProcessor.removeLfo (safe->stage, slot, t);
                else if (result >= 10)
                    safe->audioProcessor.assignLfo (safe->stage, slot, t, result - 10);
            });

            return true;
        }
    }

    return false;
}

EditorContent::ModTargetHit EditorContent::findModTarget (juce::Point<int> pos)
{
    const bool inStrip = viewport.getBounds().contains (pos);

    for (int slot = 0; slot < numSlots; ++slot)
    {
        const bool cut = isCutSlot (slot);

        if (! cut && (! usedState[(size_t) slot] || ! inStrip))
            continue;

        for (int t = 0; t < numModTargets; ++t)
        {
            auto* s = getModTargetSlider (slot, t);

            if (s == nullptr || ! s->isShowing())
                continue;

            if (getLocalArea (s, s->getLocalBounds()).contains (pos))
                return { slot, t, s };
        }
    }

    return {};
}

void EditorContent::handleModDrag (int lfo, const juce::MouseEvent& e, bool released)
{
    const auto pos = e.getEventRelativeTo (this).getPosition();

    if (released)
    {
        const auto hit = findModTarget (pos);
        dragOverlay.setVisible (false);

        if (hit.slot >= 0)
        {
            audioProcessor.assignLfo (stage, hit.slot, hit.target, lfo);
            selectBand (hit.slot);
        }

        return;
    }

    // Am Rand des Bandbereichs weiterscrollen
    if (viewport.getBounds().expanded (0, 40).contains (pos))
    {
        const auto vp = pos - viewport.getPosition();
        viewport.autoScroll (vp.x, vp.y, 30, 10);
    }

    dragOverlay.lfo = lfo;
    dragOverlay.mouse = pos;
    dragOverlay.hit = findModTarget (pos);

    if (! dragOverlay.isVisible())
    {
        dragOverlay.setBounds (getLocalBounds());
        dragOverlay.setVisible (true);
    }

    dragOverlay.toFront (false);
    dragOverlay.repaint();
}

void EditorContent::DragOverlay::paint (juce::Graphics& g)
{
    if (lfo < 0)
        return;

    const auto colour = lfoColour (lfo);
    auto& o = owner;

    // Alle moeglichen Ziele dezent markieren, das Ziel unter der Maus deutlich
    g.saveState();
    for (int slot = 0; slot < numSlots; ++slot)
    {
        if (! isCutSlot (slot) && ! o.usedState[(size_t) slot])
            continue;

        for (int t = 0; t < numModTargets; ++t)
        {
            auto* s = o.getModTargetSlider (slot, t);

            if (s == nullptr || ! s->isShowing())
                continue;

            auto area = o.getLocalArea (s, s->getLocalBounds());

            if (! isCutSlot (slot))
                area = area.getIntersection (o.viewport.getBounds());

            if (area.isEmpty())
                continue;

            const bool isHit = slot == hit.slot && t == hit.target;
            g.setColour (colour.withAlpha (isHit ? 0.22f : 0.06f));
            g.fillRoundedRectangle (area.toFloat().reduced (1.0f), 6.0f);
            g.setColour (colour.withAlpha (isHit ? 1.0f : 0.35f));
            g.drawRoundedRectangle (area.toFloat().reduced (1.0f), 6.0f, isHit ? 2.0f : 1.0f);
        }
    }
    g.restoreState();

    // Am Mauszeiger: Kreis in LFO-Farbe mit Nummer
    const auto m = mouse.toFloat();
    g.setColour (colour);
    g.fillEllipse (m.x - 9.0f, m.y - 9.0f, 18.0f, 18.0f);
    g.setColour (juce::Colours::black);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText (juce::String (lfo + 1), juce::Rectangle<float> (m.x - 9.0f, m.y - 9.0f, 18.0f, 18.0f), juce::Justification::centred);
}

void EditorContent::syncTypeBox (int band)
{
    // Auswahlliste an den Parameter anpassen (Preset, Automation, Rechtsklick-Menue im Analyzer).
    // Ein Band kann nur noch aus alten Projekten ein Cut-Filter sein, dann steht dieser Typ zusaetzlich da.
    auto& box = bands[(size_t) band].typeBox;
    const int type = audioProcessor.getBandSettings (stage, band).type;
    const bool needsCutItem = isCutType (type);

    juce::ScopedValueSetter<bool> svs (syncingType, true);

    if (box.getNumItems() == 0 || (box.getNumItems() > 3) != needsCutItem
        || (needsCutItem && box.getItemId (3) != type + 1))
    {
        const auto names = bandTypeNames();
        box.clear (juce::dontSendNotification);

        for (int t : { (int) typePeak, (int) typeLowShelf, (int) typeHighShelf })
            box.addItem (names[t], t + 1);

        if (needsCutItem)
            box.addItem (names[type], type + 1);
    }

    if (box.getSelectedId() != type + 1)
    {
        box.setSelectedId (type + 1, juce::dontSendNotification);
        updateBandEnablement (band);
    }
}

void EditorContent::registerForSelection (juce::Component& c, int band)
{
    c.getProperties().set ("band", band);
    c.addMouseListener (this, true);
}

void EditorContent::mouseDown (const juce::MouseEvent& e)
{
    // Rechtsklick auf einen Regler mit LFO: Menue zum Entfernen / Umstellen
    if (e.mods.isPopupMenu() && showModMenu (e))
        return;

    // Bedienelement eines Bands (auch verschachtelte Teile wie der Textkasten eines Reglers)
    for (auto* c = e.eventComponent; c != nullptr && c != this; c = c->getParentComponent())
    {
        if (c->getProperties().contains ("band"))
        {
            selectBand ((int) c->getProperties()["band"]);
            return;
        }
    }

    // Klick auf eine freie Stelle einer Band-Spalte (Baender im scrollbaren Bereich, Cuts direkt hier)
    const bool inStrip = (e.eventComponent == &strip);
    const auto pos = e.getEventRelativeTo (inStrip ? static_cast<juce::Component*> (&strip) : this).getPosition();

    for (int b = 0; b < numSlots; ++b)
    {
        if (isCutSlot (b) == inStrip || (! isCutSlot (b) && ! usedState[(size_t) b]))
            continue;

        if (columnBounds[(size_t) b].contains (pos))
            selectBand (b);
    }
}

void EditorContent::selectBand (int band)
{
    if (! audioProcessor.isBandUsed (stage, band))
        return;

    // Band im scrollbaren Bereich sichtbar machen
    if (! isCutSlot (band))
    {
        const auto col = columnBounds[(size_t) band];
        const int viewX = viewport.getViewPositionX();
        const int viewW = viewport.getViewWidth();

        if (col.getX() < viewX)
            viewport.setViewPosition (col.getX(), 0);
        else if (col.getRight() > viewX + viewW)
            viewport.setViewPosition (col.getRight() - viewW, 0);
    }

    if (band == selectedBand)
        return;

    selectedBand = band;
    analyzer.setSelectedBand (band);   // ruft onBandSelected erneut auf, endet aber oben
    repaint();
    strip.repaint();
}

void EditorContent::timerCallback()
{
    // Baender koennen sich auch ohne die Oberflaeche aendern (Preset laden, Automation, Undo)
    bool changed = false;

    for (int b = 0; b < maxBands; ++b)
        changed = changed || (usedState[(size_t) b] != audioProcessor.isBandUsed (stage, b));

    // Moduswechsel (Knopf in den Reitern, Automation, Undo)
    if (audioProcessor.isRangeMode (stage) != rangeView)
    {
        rangeView = ! rangeView;
        changed = true;
    }

    if (changed || (rangeView && computeColumnOrder() != columnOrder))
        layoutBands();

    for (int b = 0; b < maxBands; ++b)
        if (usedState[(size_t) b])
            syncTypeBox (b);

    if (rangeView)
        updateRangeEdges();

    for (int b = 0; b < numSlots; ++b)
    {
        if (! isCutSlot (b) && ! usedState[(size_t) b])
            continue;

        bands[(size_t) b].modRings->refresh();
    }
}

std::array<int, maxBands> EditorContent::computeColumnOrder() const
{
    std::array<int, maxBands> order {};

    for (int b = 0; b < maxBands; ++b)
        order[(size_t) b] = b;

    if (rangeView)
    {
        // benutzte Bereiche nach Frequenz, unbenutzte dahinter
        std::array<BandSettings, numSlots> settings;
        audioProcessor.getStageSettings (stage, settings);
        std::array<int, maxBands> sorted {};
        const int n = sortRanges (settings, sorted);
        int k = 0;

        for (int p = 0; p < n; ++p)
            order[(size_t) k++] = sorted[(size_t) p];

        for (int b = 0; b < maxBands; ++b)
            if (! settings[(size_t) b].on)
                order[(size_t) k++] = b;
    }

    return order;
}

void EditorContent::applyMode()
{
    // Range-Modus: kein Typ, keine Ordnung, kein Q; dafuer "Smooth". Freq = untere Grenze.
    for (int b = 0; b < maxBands; ++b)
    {
        auto& ui = bands[(size_t) b];
        const bool used = usedState[(size_t) b];

        ui.typeBox.setVisible (used && ! rangeView);
        ui.smoothButton.setVisible (used && rangeView);

        for (juce::Component* c : std::initializer_list<juce::Component*> { &ui.slope, &ui.slopeLabel, &ui.q, &ui.qLabel })
            c->setVisible (used && ! rangeView);

        ui.onButton.setButtonText ((rangeView ? "Bereich " : "Band ") + juce::String (b + 1));
        ui.freqLabel.setText (rangeView ? "Ab" : "Freq", juce::dontSendNotification);
        ui.freq.setEnabled (true);
    }

    addButton.setButtonText (rangeView ? "+ Bereich" : "+ Band");
    addButton.setTooltip (rangeView ? "Bereich teilen: neuer Bereich in der Mitte des breitesten (oder Doppelklick in den Analyzer)"
                                    : "Neues Band hinzufuegen (oder Doppelklick in den Analyzer)");

    if (rangeView)
        updateRangeEdges();
}

void EditorContent::updateRangeEdges()
{
    std::array<BandSettings, numSlots> settings;
    audioProcessor.getStageSettings (stage, settings);

    for (int b = 0; b < maxBands; ++b)
    {
        // Der unterste Bereich reicht bis ganz unten, seine Grenze wirkt nicht
        const bool lowest = settings[(size_t) b].on && settings[(size_t) b].rangeLo <= 0.0f;
        bands[(size_t) b].freq.setEnabled (! lowest);
        bands[(size_t) b].freqLabel.setText (lowest ? "ab 20 Hz" : "Ab", juce::dontSendNotification);
    }
}

void EditorContent::addBandFromButton()
{
    // Neues Band in die groesste Luecke zwischen den vorhandenen Baendern setzen (logarithmisch)
    std::vector<float> freqs { 20.0f, 20000.0f };

    // Range-Modus: Grenzen der Bereiche (der unterste beginnt bei 20 Hz)
    std::array<BandSettings, numSlots> settings;
    audioProcessor.getStageSettings (stage, settings);

    for (int b = 0; b < maxBands; ++b)
        if (audioProcessor.isBandUsed (stage, b) && ! (rangeView && settings[(size_t) b].rangeLo <= 0.0f))
            freqs.push_back (audioProcessor.getBandSettings (stage, b).freq);

    std::sort (freqs.begin(), freqs.end());
    float best = 1000.0f, bestGap = 0.0f;

    for (size_t k = 1; k < freqs.size(); ++k)
    {
        const float gap = std::log (freqs[k] / juce::jmax (1.0f, freqs[k - 1]));

        if (gap > bestGap)
        {
            bestGap = gap;
            best = std::sqrt (freqs[k] * freqs[k - 1]);
        }
    }

    analyzer.addBandAt (best, 0.0f);
}

void EditorContent::updateBandEnablement (int band)
{
    auto& b = bands[(size_t) band];
    const int type  = audioProcessor.getBandSettings (stage, band).type;
    const int slope = juce::jlimit (0, numSlopes - 1, juce::roundToInt (b.slope.getValue()));
    const bool cut  = isCutType (type);

    b.gain.setEnabled (! cut);
    b.thresh.setEnabled (! cut);   // Cut-Filter haben keinen Gain -> keine Dynamik
    b.range.setEnabled (! cut);
    b.spectralButton.setEnabled (! cut);

    // Attack/Release wirken nur, wenn die Dynamik aktiv ist (Range nicht "Off")
    const bool dynamic = ! cut && std::abs ((float) b.range.getValue()) >= 0.05f;
    b.attack.setEnabled (dynamic);
    b.release.setEnabled (dynamic);
    b.slope.setEnabled (type != typePeak);

    // Bei Cut-Filtern steuert der Q-Regler die Resonanz an der Grenzfrequenz.
    // Ein Cut mit 6 dB/oct (1. Ordnung) kann keine Resonanz haben.
    b.qLabel.setText (cut ? "Reso" : "Q", juce::dontSendNotification);
    b.q.setEnabled (! (cut && slopeOrders[(size_t) slope] == 1));

    repaint();
    strip.repaint();
}

void EditorContent::setupKnob (juce::Component& parent, juce::Slider& slider, juce::Label& label, const juce::String& labelText)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    parent.addAndMakeVisible (slider);

    label.setText (labelText, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    parent.addAndMakeVisible (label);
}

void EditorContent::paintColumn (juce::Graphics& g, int i) const
{
    const auto& b = bands[(size_t) i];
    const auto col = columnBounds[(size_t) i].toFloat();
    const auto colour = bandColour (i);
    const bool selected = (i == selectedBand);

    // Ausgewaehltes Band: farbig hinterlegt und umrandet, sonst nur ein Farbstreifen oben
    if (selected)
    {
        g.setColour (colour.withAlpha (0.10f));
        g.fillRoundedRectangle (col, 6.0f);
        g.setColour (colour.withAlpha (0.9f));
        g.drawRoundedRectangle (col.reduced (0.75f), 6.0f, 1.5f);
    }
    else if (isCutSlot (i))
    {
        g.setColour (juce::Colours::white.withAlpha (0.03f));
        g.fillRoundedRectangle (col, 6.0f);
    }

    g.setColour (colour.withAlpha (selected ? 1.0f : 0.5f));
    g.fillRoundedRectangle (col.getX() + 6.0f, col.getY() + 1.0f, col.getWidth() - 12.0f, 3.0f, 1.5f);

    if (isCutSlot (i))
        return;

    // Verbindungslinie von Thresh zu Attack/Release: zeigt, dass beide zur Pegelerkennung gehoeren
    const auto t  = b.thresh.getBounds().toFloat();
    const auto a  = b.attackLabel.getBounds().toFloat();
    const auto r  = b.releaseLabel.getBounds().toFloat();
    const float x = t.getX() + 6.0f;
    const float y = a.getCentreY();

    g.setColour (juce::Colours::white.withAlpha (b.attack.isEnabled() ? 0.35f : 0.15f));
    g.drawLine (x, t.getBottom() - 2.0f, x, y, 1.0f);
    g.drawLine (x, y, a.getCentreX() - 12.0f, y, 1.0f);
    g.drawLine (a.getCentreX() + 12.0f, y, r.getCentreX() - 12.0f, y, 1.0f);
}

void EditorContent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    g.drawText ("ParaEQ", getLocalBounds().removeFromTop (40), juce::Justification::centred);

    paintColumn (g, lowCutSlot);
    paintColumn (g, highCutSlot);
}

void EditorContent::layoutColumn (int i, juce::Rectangle<int> colArea)
{
    auto& b = bands[(size_t) i];
    columnBounds[(size_t) i] = colArea;

    auto layoutCell = [] (juce::Rectangle<int> cell, juce::Label& label, juce::Slider& slider)
    {
        label.setBounds (cell.removeFromTop (16));
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, juce::jmin (80, cell.getWidth() - 2), 18);
        slider.setBounds (cell);
    };

    auto layoutSmallCell = [] (juce::Rectangle<int> cell, juce::Label& label, juce::Slider& slider)
    {
        label.setBounds (cell.removeFromTop (14));
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, juce::jmin (60, cell.getWidth() - 2), 16);
        slider.setBounds (cell);
    };

    auto col = colArea.reduced (4, 6);

    if (isCutSlot (i))
    {
        // Low Cut / High Cut: an/aus, darunter Freq, Order, Reso untereinander
        b.onButton.setBounds (col.removeFromTop (24));
        col.removeFromTop (30);   // auf Hoehe der Freq-Regler der Baender

        layoutCell (col.removeFromTop (96), b.freqLabel, b.freq);
        col.removeFromTop (8);
        layoutCell (col.removeFromTop (96), b.slopeLabel, b.slope);
        col.removeFromTop (8);
        layoutCell (col.removeFromTop (96), b.qLabel, b.q);
        b.modRings->setBounds (colArea);
        b.modRings->toFront (false);
        return;
    }

    // Band-Spalte:
    //   Band an/aus + Entfernen, Typ
    //   Freq | Order
    //   Gain-Fader | Q
    //   Thresh | Range
    //   darunter kleiner und dem Threshold untergeordnet: Attack | Release
    auto header = col.removeFromTop (24);
    b.removeButton.setBounds (header.removeFromRight (22));
    header.removeFromRight (2);
    b.onButton.setBounds (header);
    col.removeFromTop (2);
    b.typeBox.setBounds (col.removeFromTop (24));
    b.smoothButton.setBounds (b.typeBox.getBounds().reduced (8, 1));
    col.removeFromTop (4);

    auto subRow = col.removeFromBottom (80);
    col.removeFromBottom (6);   // Platz fuer die Verbindungslinie von Thresh

    auto row = col.removeFromTop (96);
    layoutCell (row.removeFromLeft (row.getWidth() / 2), b.freqLabel, b.freq);
    layoutCell (row, b.slopeLabel, b.slope);

    auto dynRow = col.removeFromBottom (96);

    // Umschalter fuer den Spectral-Modus direkt ueber Thresh/Range
    col.removeFromBottom (4);
    b.spectralButton.setBounds (col.removeFromBottom (20).reduced (14, 0));
    col.removeFromBottom (4);

    // Gain-Fader nimmt die ganze restliche Hoehe ein, Q steht daneben
    row = col;
    layoutCell (row.removeFromLeft (row.getWidth() / 2), b.gainLabel, b.gain);
    layoutCell (row.removeFromTop (96), b.qLabel, b.q);

    layoutCell (dynRow.removeFromLeft (dynRow.getWidth() / 2), b.threshLabel, b.thresh);
    layoutCell (dynRow, b.rangeLabel, b.range);

    subRow.removeFromLeft (8);   // leicht eingerueckt
    layoutSmallCell (subRow.removeFromLeft (subRow.getWidth() / 2), b.attackLabel, b.attack);
    layoutSmallCell (subRow, b.releaseLabel, b.release);

    b.modRings->setBounds (colArea);
    b.modRings->toFront (false);
}

void EditorContent::layoutBands()
{
    // Nur die benutzten Baender bekommen eine Spalte, dahinter der Knopf "+ Band"
    const int height = juce::jmax (0, viewport.getHeight() - scrollBarSpace);
    int x = 0;

    // Range-Modus: Spalten in der Reihenfolge der Bereiche (tief -> hoch)
    columnOrder = computeColumnOrder();

    for (int b : columnOrder)
    {
        const bool used = audioProcessor.isBandUsed (stage, b);
        usedState[(size_t) b] = used;

        auto& ui = bands[(size_t) b];

        for (juce::Component* c : std::initializer_list<juce::Component*> {
                 &ui.onButton, &ui.removeButton, &ui.spectralButton, &ui.smoothButton, &ui.typeBox, &ui.freq, &ui.slope, &ui.gain, &ui.q, &ui.thresh,
                 &ui.range, &ui.attack, &ui.release, &ui.freqLabel, &ui.slopeLabel, &ui.gainLabel, &ui.qLabel,
                 &ui.threshLabel, &ui.rangeLabel, &ui.attackLabel, &ui.releaseLabel, ui.modRings.get() })
            c->setVisible (used);

        if (! used)
            continue;

        layoutColumn (b, { x, 0, bandColumnWidth, height });
        syncTypeBox (b);
        x += bandColumnWidth;
    }

    applyMode();

    const bool canAdd = audioProcessor.getNumUsedBands (stage) < maxBands;
    addButton.setVisible (canAdd);

    if (canAdd)
    {
        addButton.setBounds (x + 8, 6, addColumnWidth - 16, 50);
        x += addColumnWidth;
    }

    strip.setSize (juce::jmax (x, viewport.getWidth()), height);

    // Ausgewaehltes Band wurde entfernt (z. B. durch Undo oder ein Preset): anderes waehlen
    if (! audioProcessor.isBandUsed (stage, selectedBand))
    {
        int next = lowCutSlot;

        for (int b = maxBands - 1; b >= 0; --b)
            if (usedState[(size_t) b])
                next = b;

        selectBand (next);
    }

    strip.repaint();
}

void EditorContent::resized()
{
    auto area = getLocalBounds().reduced (10);
    area.removeFromTop (30 + tabsHeight);   // Instanzen-Leiste + EQ-Reiter

    analyzer.setBounds (area.removeFromTop (282));
    area.removeFromTop (8);

    // Rechte Spalte: Output Gain (die RTA-Kurven werden ueber die Legende im Analyzer geschaltet)
    auto rightPanel = area.removeFromRight (120).reduced (8, 4);

    rightPanel.removeFromTop (54);   // auf Hoehe der Freq-Regler
    outGainLabel.setBounds (rightPanel.removeFromTop (18));
    outGain.setBounds (rightPanel.removeFromTop (110));

    // LFOs darunter
    rightPanel.removeFromTop (10);
    lfoPanel.setBounds (rightPanel.withWidth (rightPanel.getWidth() + 8).translated (-4, 0)
                                  .withHeight (juce::jmin (rightPanel.getHeight(), 276)));

    // Feste Filter links und rechts, dazwischen die Baender
    layoutColumn (lowCutSlot,  area.removeFromLeft (cutColumnWidth).reduced (2, 0));
    layoutColumn (highCutSlot, area.removeFromRight (cutColumnWidth).reduced (2, 0));

    viewport.setBounds (area.reduced (2, 0));
    layoutBands();
}

//==============================================================================
EQAudioProcessorEditor::EQAudioProcessorEditor (EQAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), instanceBar (p), overview (p)
{
    showInstance (p);
    addChildComponent (overview);
    addAndMakeVisible (instanceBar);
    addAndMakeVisible (stageTabs);
    stageTabs.onStageChosen = [this] (int stage) { showStage (stage); };

    instanceBar.onInstanceChosen = [this] (EQAudioProcessor& target)
    {
        setOverviewShown (false);
        showInstance (target);
    };
    instanceBar.onOverviewToggled = [this] (bool shown) { setOverviewShown (shown); };
    overview.onOpenInstance = instanceBar.onInstanceChosen;
    InstanceRegistry::get().addListener (this);

    constexpr int w = EditorContent::baseWidth;
    constexpr int h = EditorContent::baseHeight;

    // Groesse begrenzen und Seitenverhaeltnis festhalten, damit nichts verzerrt wird
    setResizeLimits (juce::roundToInt (w * minScale), juce::roundToInt (h * minScale),
                     juce::roundToInt (w * maxScale), juce::roundToInt (h * maxScale));
    getConstrainer()->setFixedAspectRatio ((double) w / (double) h);
    setResizable (true, true);   // true, true = DAW darf skalieren + Eckgriff unten rechts

    // Gespeicherte Groesse wiederherstellen (0 = noch nie veraendert -> Grundgroesse)
    const int savedWidth = audioProcessor.editorWidth.load();
    const double scale = savedWidth > 0 ? juce::jlimit (minScale, maxScale, savedWidth / (double) w) : 1.0;

    setSize (juce::roundToInt (w * scale), juce::roundToInt (h * scale));
    restoringSize = false;
}

EQAudioProcessorEditor::~EQAudioProcessorEditor()
{
    InstanceRegistry::get().removeListener (this);
}

void EQAudioProcessorEditor::showInstance (EQAudioProcessor& target)
{
    const int stage = juce::jlimit (0, target.getNumStages() - 1, target.editorStage.load());

    if (viewed == &target && viewedStage == stage && content != nullptr)
        return;

    content.reset();   // alte Oberflaeche (und ihre Verbindungen zur alten Instanz) zuerst loesen
    viewed = &target;
    viewedStage = stage;
    target.editorStage.store (stage);   // Analyzer-Abgriff: Pre/Post dieses EQs
    content = std::make_unique<EditorContent> (target, stage);
    addAndMakeVisible (*content);
    content->setVisible (! overview.isVisible());
    content->toBack();   // Instanzen-Leiste und Reiter bleiben darueber

    instanceBar.setViewedInstance (target);
    stageTabs.setTarget (target, stage);
    resized();
}

void EQAudioProcessorEditor::showStage (int stage)
{
    if (viewed == nullptr)
        return;

    viewed->editorStage.store (juce::jlimit (0, viewed->getNumStages() - 1, stage));
    showInstance (*viewed);
}

void EQAudioProcessorEditor::setOverviewShown (bool shown)
{
    overview.setVisible (shown);
    instanceBar.setOverviewShown (shown);

    if (content != nullptr)
        content->setVisible (! shown);   // spart auch die Rechenzeit des Haupt-Analyzers

    stageTabs.setVisible (! shown);
}

void EQAudioProcessorEditor::instanceAboutToBeRemoved (EQAudioProcessor& p)
{
    // Die angezeigte fremde Instanz wird geloescht -> zurueck zur eigenen
    if (&p == viewed && &p != &audioProcessor)
        showInstance (audioProcessor);
}

void EQAudioProcessorEditor::paint (juce::Graphics& g)
{
    // Hintergrund (sichtbar, solange die Vergleichsansicht die Oberflaeche ersetzt)
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void EQAudioProcessorEditor::resized()
{
    // Die Oberflaeche bleibt intern immer 1120 x 880 gross und wird als Ganzes skaliert
    if (getWidth() <= 0)
        return;   // noch keine Groesse (waehrend des Aufbaus)

    const float scale = (float) getWidth() / (float) EditorContent::baseWidth;

    if (content != nullptr)
    {
        content->setTransform (juce::AffineTransform::scale (scale));
        content->setBounds (0, 0, EditorContent::baseWidth, EditorContent::baseHeight);
    }

    // Instanzen-Leiste links neben dem Titel, wird genauso skaliert
    instanceBar.setTransform (juce::AffineTransform::scale (scale));
    instanceBar.setBounds (10, 6, EditorContent::baseWidth - 20, 30);

    stageTabs.setTransform (juce::AffineTransform::scale (scale));
    stageTabs.setBounds (10, EditorContent::tabsTop, EditorContent::baseWidth - 20, EditorContent::tabsHeight);

    overview.setTransform (juce::AffineTransform::scale (scale));
    overview.setBounds (0, 40, EditorContent::baseWidth, EditorContent::baseHeight - 40);

    if (! restoringSize)
        audioProcessor.editorWidth.store (getWidth());
}
