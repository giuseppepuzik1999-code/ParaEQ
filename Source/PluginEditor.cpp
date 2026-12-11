#include "PluginEditor.h"

namespace
{
    constexpr int analyzerTop = 72, analyzerHeight = 388;
    constexpr int bandBarTop = 468, bandBarHeight = 32;

    // Groessen der Regler (Feld inkl. Beschriftung oben und Wert unten)
    constexpr int bigKnob = 124, midKnob = 106, smallKnob = 84;
}

EditorContent::EditorContent (EQAudioProcessor& p, int stageIndex)
    : audioProcessor (p), stage (stageIndex), analyzer (p, stageIndex), lfoPanel (p), macroPanel (p)
{
    addAndMakeVisible (analyzer);
    analyzer.onBandSelected = [this] (int band) { selectBand (band); };
    analyzer.onBandsChanged = [this] { updateBands(); };

    addAndMakeVisible (bandBar);

    for (int i = 0; i < numSlots; ++i)
        setupBand (i);

    // Sidechain-Quelle des Bands (gesetzt wird sie im Vergleich per Rechtsklick-Ziehen)
    sidechainButton.onClick = [this] { showSidechainMenu(); };
    addChildComponent (sidechainButton);

    // Output oben rechts als Wertfeld: ziehen oder Mausrad, Doppelklick = 0 dB
    outGain.setSliderStyle (juce::Slider::LinearBar);
    outGain.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 100, 26);
    outGain.getProperties().set ("bipolar", true);
    outGain.setColour (juce::Slider::trackColourId, Theme::accent);
    outGain.setTooltip ("Ausgangspegel (Doppelklick = 0 dB)");
    addAndMakeVisible (outGain);
    outGainAtt = std::make_unique<SliderAttachment> (audioProcessor.apvts, ParamIDs::outGain, outGain);
    outGain.textFromValueFunction = [] (double v) { return "OUT  " + juce::String (v, 1) + " dB"; };
    outGain.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getDoubleValue(); };
    outGain.setDoubleClickReturnValue (true, 0.0);
    outGain.updateText();

    addAndMakeVisible (lfoPanel);
    lfoPanel.onModDrag = [this] (int lfo, const juce::MouseEvent& e, bool released) { handleModDrag (lfo, e, released); };
    lfoPanel.onLfoShown = [this] { repaint (lfoArea); };
    lfoPanel.onModMenu = [this] (int target, juce::Slider& s) { showLfoModMenu (target, s); };
    addAndMakeVisible (macroPanel);
    macroPanel.onModDrag = [this] (int source, const juce::MouseEvent& e, bool released) { handleModDrag (source, e, released); };
    addChildComponent (dragOverlay);

    rangeView = audioProcessor.isRangeMode (stage);
    selectedBand = audioProcessor.isBandUsed (stage, 0) ? 0 : lowCutSlot;
    analyzer.setSelectedBand (selectedBand);

    setSize (baseWidth, baseHeight);
    updateBands();
    startTimerHz (30);   // fluessige Anzeige der LFO-Modulation und der Pegelanzeige
}

EditorContent::~EditorContent()
{
    stopTimer();
}

juce::String EditorContent::bandTitle (int slot) const
{
    if (slot == lowCutSlot)  return "Low Cut";
    if (slot == highCutSlot) return "High Cut";
    return (rangeView ? "Bereich " : "Band ") + juce::String (slot + 1);
}

void EditorContent::setupBand (int i)
{
    auto& apvts = audioProcessor.apvts;
    auto& b = bands[(size_t) i];
    const bool cut = isCutSlot (i);
    const auto colour = bandColour (i);

    b.onButton.setButtonText (bandTitle (i));
    b.onButton.setColour (juce::ToggleButton::tickColourId, colour);
    b.onButton.setColour (juce::ToggleButton::textColourId, colour);
    b.onButton.getProperties().set ("fontSize", 17.0f);
    b.onButton.setTooltip ("Band ein-/ausschalten");
    addChildComponent (b.onButton);

    setupKnob (b.freq,  b.freqLabel,  "Freq", colour, false);
    setupKnob (b.slope, b.slopeLabel, "Order", colour, false);
    setupKnob (b.q,     b.qLabel,     cut ? "Reso" : "Q", colour, false);

    b.onAtt    = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "on"),    b.onButton);
    b.slopeAtt = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "slope"), b.slope);
    b.freqAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "freq"),  b.freq);
    b.qAtt     = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "q"),     b.q);

    std::vector<std::pair<juce::Slider*, const char*>> resettable { { &b.freq, "freq" }, { &b.slope, "slope" }, { &b.q, "q" } };

    if (! cut)
    {
        b.removeButton.setButtonText ("Entfernen");
        b.removeButton.setTooltip ("Band entfernen");
        b.removeButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffe08a8a));
        b.removeButton.onClick = [this, i] { analyzer.removeBand (i); };
        addChildComponent (b.removeButton);

        // Typ: Peak, Shelves, Low Cut (Hochpass) und High Cut (Tiefpass). Mausrad schaltet um.
        b.typeBox.onChange = [this, i]
        {
            if (syncingType)
                return;

            audioProcessor.setBandType (stage, i, bands[(size_t) i].typeBox.getSelectedId() - 1);
            updateBandEnablement (i);
        };
        b.typeBox.setTooltip ("Filtertyp");
        enableWheelSelection (b.typeBox);
        addChildComponent (b.typeBox);
        syncTypeBox (i);

        // Spectral-Modus: Dynamik pro Frequenz statt fuer das ganze Band
        b.spectralButton.setButtonText ("Spectral");
        b.spectralButton.setClickingTogglesState (true);
        b.spectralButton.getProperties().set ("led", true);
        b.spectralButton.setTooltip ("Spectral: Nur die Frequenzen im Band, die den Threshold ueberschreiten, "
                                     "werden geregelt. Der Rest des Bands bleibt unberuehrt. "
                                     "Bringt ca. 43 ms Latenz (gleicht die DAW automatisch aus).");
        b.spectralButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffb99bff));
        addChildComponent (b.spectralButton);
        b.spectralAtt = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "spectral"), b.spectralButton);

        // Range-Modus: weicher Uebergang (statt Typ-Auswahl)
        b.smoothButton.setButtonText ("Smooth");
        b.smoothButton.setClickingTogglesState (true);
        b.smoothButton.getProperties().set ("led", true);
        b.smoothButton.setTooltip ("Smooth: weicher Uebergang zu den Nachbarbereichen (6 statt 24 dB/Oktave). "
                                   "Hilft, wenn benachbarte Bereiche sehr verschiedenen Gain haben.");
        b.smoothButton.setColour (juce::TextButton::buttonOnColourId, colour);
        addChildComponent (b.smoothButton);
        b.smoothAtt = std::make_unique<ButtonAttachment> (apvts, paramId (stage, i, "smooth"), b.smoothButton);

        setupKnob (b.gain,    b.gainLabel,    "Gain", colour, true);
        b.gain.setName ("gain");   // fuer die automatischen Tests
        setupKnob (b.thresh,  b.threshLabel,  "Thresh", Theme::dynamics, false);
        setupKnob (b.range,   b.rangeLabel,   "Range", Theme::dynamics, true);
        setupKnob (b.attack,  b.attackLabel,  "Attack", Theme::dynamics, false);
        setupKnob (b.release, b.releaseLabel, "Release", Theme::dynamics, false);

        b.gainAtt    = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "gain"),    b.gain);
        b.threshAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "thresh"),  b.thresh);
        b.rangeAtt   = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "range"),   b.range);
        b.attackAtt  = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "attack"),  b.attack);
        b.releaseAtt = std::make_unique<SliderAttachment> (apvts, paramId (stage, i, "release"), b.release);

        resettable.insert (resettable.end(), { { &b.gain, "gain" }, { &b.thresh, "thresh" }, { &b.range, "range" },
                                               { &b.attack, "attack" }, { &b.release, "release" } });

        b.range.onValueChange = [this, i] { updateBandEnablement (i); };
    }

    b.slope.textFromValueFunction = [] (double v)
    {
        const int index = juce::jlimit (0, numSlopes - 1, juce::roundToInt (v));
        return juce::String (6 * slopeOrders[(size_t) index]) + " dB/oct";
    };
    b.slope.updateText();

    // Doppelklick setzt jeden Regler auf seinen Standardwert zurueck (Range z. B. auf "Off")
    for (auto [slider, suffix] : resettable)
        if (auto* param = apvts.getParameter (paramId (stage, i, suffix)))
            slider->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    b.slope.onValueChange = [this, i] { updateBandEnablement (i); };
    updateBandEnablement (i);

    // LFO-Modulation: Ringe zeigen die Modulation an den Reglern (Zuweisung per Drag & Drop aus dem
    // LFO-Feld, Staerke ueber den Amount des LFOs, Rechtsklick auf den Regler = entfernen)
    b.modRings = std::make_unique<ModRingOverlay> (audioProcessor, stage, i);
    b.modRings->sliders = { &b.freq, cut ? nullptr : &b.gain, &b.q, cut ? nullptr : &b.thresh, cut ? nullptr : &b.range };
    addChildComponent (*b.modRings);

    // Rechtsklick auf einen Regler (Menue fuer die LFO-Modulation)
    for (auto* s : { &b.freq, &b.gain, &b.q, &b.thresh, &b.range })
        s->addMouseListener (this, true);
}

void EditorContent::setupKnob (juce::Slider& slider, juce::Label& label, const juce::String& labelText, juce::Colour colour, bool bipolar)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setColour (juce::Slider::rotarySliderFillColourId, colour);
    slider.getProperties().set ("bipolar", bipolar);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 100, 20);
    addChildComponent (slider);

    label.setText (labelText.toUpperCase(), juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    label.setColour (juce::Label::textColourId, Theme::textDim);
    label.setInterceptsMouseClicks (false, false);
    addChildComponent (label);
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

namespace
{
    // Regler fuer die Tiefe eines Makros direkt im Rechtsklick-Menue
    struct DepthMenuItem : public juce::PopupMenu::CustomComponent
    {
        DepthMenuItem (EQAudioProcessor& p, const juce::String& depthParamId, juce::Colour colour)
            : juce::PopupMenu::CustomComponent (false), processor (p), paramID (depthParamId)
        {
            label.setText ("Tiefe", juce::dontSendNotification);
            label.setFont (juce::FontOptions (12.5f, juce::Font::bold));
            label.setColour (juce::Label::textColourId, Theme::textDim);
            label.setInterceptsMouseClicks (false, false);
            addAndMakeVisible (label);

            slider.setSliderStyle (juce::Slider::LinearBar);
            slider.setRange (-100.0, 100.0, 1.0);
            slider.getProperties().set ("bipolar", true);
            slider.setColour (juce::Slider::trackColourId, colour);
            slider.textFromValueFunction = [] (double v) { return (v > 0.5 ? "+" : "") + juce::String (juce::roundToInt (v)) + " %"; };
            slider.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("-0123456789.").getDoubleValue(); };
            if (auto* v = processor.apvts.getRawParameterValue (paramID))
                slider.setValue (v->load(), juce::dontSendNotification);

            slider.setDoubleClickReturnValue (true, EQAudioProcessor::assignedDepth);
            slider.setTooltip ("Wie weit das Makro bei 100 % den Regler verschiebt (negativ = in die andere Richtung). "
                               "Doppelklick = +50 %");
            slider.onDragStart = [this] { gesture (true); };
            slider.onDragEnd   = [this] { gesture (false); };
            slider.onValueChange = [this] { apply(); };
            addAndMakeVisible (slider);
        }

        void getIdealSize (int& w, int& h) override  { w = 250; h = 34; }

        void resized() override
        {
            auto r = getLocalBounds().reduced (8, 5);
            label.setBounds (r.removeFromLeft (46));
            slider.setBounds (r);
        }

        void gesture (bool start)
        {
            if (auto* param = processor.apvts.getParameter (paramID))
            {
                if (start) param->beginChangeGesture();
                else       param->endChangeGesture();
            }
        }

        void apply()
        {
            if (auto* param = processor.apvts.getParameter (paramID))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) slider.getValue()));
        }

        EQAudioProcessor& processor;
        const juce::String paramID;
        juce::Label label;
        juce::Slider slider;
    };
}

bool EditorContent::showModMenu (const juce::MouseEvent& e)
{
    // Welcher Regler wurde angeklickt (auch Textkasten des Reglers)? Sichtbar ist nur das ausgewaehlte Band.
    const int slot = selectedBand;

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = getModTargetSlider (slot, t);

        if (s == nullptr || (e.eventComponent != s && ! s->isParentOf (e.eventComponent)))
            continue;

        const auto mod = audioProcessor.getBandMod (stage, slot);
        const int source = mod.lfo[(size_t) t];

        if (source < 0)
            return false;

        static const char* names[] { "Freq", "Gain", "Q", "Thresh", "Range" };
        const juce::String name = isCutSlot (slot) && t == modQ ? juce::String ("Reso") : juce::String (names[t]);
        auto sourceName = [this] (int src)
        {
            return isMacroSource (src) ? audioProcessor.getMacroName (src - numLfos) : lfoName (src);
        };

        juce::PopupMenu menu;
        menu.addSectionHeader (sourceName (source) + " > " + name);

        // Makros: Tiefe pro Regler direkt hier einstellen (LFOs: Amount am LFO)
        if (isMacroSource (source))
            menu.addCustomItem (2, std::make_unique<DepthMenuItem> (audioProcessor, modDepthId (stage, slot, t), modSourceColour (source)), nullptr);

        menu.addItem (1, "Modulation entfernen");
        menu.addSeparator();

        for (int l = 0; l < numModSources; ++l)
        {
            if (l == numLfos)
                menu.addSeparator();

            menu.addItem (10 + l, "Auf " + sourceName (l) + " umstellen", l != source, l == source);
        }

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

    return false;
}

void EditorContent::showLfoModMenu (int target, juce::Slider& s)
{
    const int lfo = lfoPanel.getShownLfo();
    const auto mod = audioProcessor.getLfoTargetMod (lfo, target);

    if (mod.source < 0)
        return;

    auto sourceName = [this] (int src)
    {
        return isMacroSource (src) ? audioProcessor.getMacroName (src - numLfos) : lfoName (src);
    };

    const juce::String name = (target == lfoModRate && ! lfoPanel.getTargetSlider (lfoModRate)->isVisible()) ? juce::String ("Rate")
                            : lfoModTargetName (target);

    juce::PopupMenu menu;
    menu.addSectionHeader (sourceName (mod.source) + " > " + lfoName (lfo) + " " + name);

    // Makros: Tiefe hier einstellen. LFOs: Staerke ueber den Amount des modulierenden LFOs.
    if (isMacroSource (mod.source))
        menu.addCustomItem (2, std::make_unique<DepthMenuItem> (audioProcessor, lfoModDepthId (lfo, target), modSourceColour (mod.source)), nullptr);

    menu.addItem (1, "Modulation entfernen");
    menu.addSeparator();

    for (int l = 0; l < numModSources; ++l)
    {
        if (l == numLfos)
            menu.addSeparator();

        // Ein LFO kann sich nicht selbst modulieren
        if (! EQAudioProcessor::canModulateLfo (l, lfo))
            continue;

        menu.addItem (10 + l, "Auf " + sourceName (l) + " umstellen", l != mod.source, l == mod.source);
    }

    juce::Component::SafePointer<EditorContent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&s), [safe, lfo, target] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == 1)
            safe->audioProcessor.removeLfoTargetMod (lfo, target);
        else if (result >= 10)
            safe->audioProcessor.assignLfoTargetMod (lfo, target, result - 10);
    });
}

juce::Rectangle<int> EditorContent::areaOf (const juce::Component& c) const
{
    return getLocalArea (c.getParentComponent(), c.getBounds());
}

EditorContent::ModTargetHit EditorContent::findModTarget (juce::Point<int> pos)
{
    const int slot = selectedBand;

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = getModTargetSlider (slot, t);

        if (s == nullptr || ! s->isShowing())
            continue;

        if (areaOf (*s).contains (pos))
            return { slot, t, s };
    }

    // Regler des angezeigten LFOs (nicht, wenn gerade dieser LFO gezogen wird)
    const int lfo = lfoPanel.getShownLfo();

    if (EQAudioProcessor::canModulateLfo (dragOverlay.lfo, lfo))
    {
        for (int t = 0; t < numLfoModTargets; ++t)
        {
            auto* s = lfoPanel.getTargetSlider (t);

            if (s != nullptr && s->isVisible() && areaOf (*s).contains (pos))
                return { -1, t, s, lfo };
        }
    }

    return {};
}

void EditorContent::handleModDrag (int lfo, const juce::MouseEvent& e, bool released)   // lfo = Quelle (LFO oder Makro)
{
    const auto pos = e.getEventRelativeTo (this).getPosition();
    dragOverlay.lfo = lfo;

    if (released)
    {
        const auto hit = findModTarget (pos);
        dragOverlay.setVisible (false);
        dragOverlay.lfo = -1;

        if (hit.slot >= 0)
            audioProcessor.assignLfo (stage, hit.slot, hit.target, lfo);
        else if (hit.lfo >= 0)
            audioProcessor.assignLfoTargetMod (hit.lfo, hit.target, lfo);

        return;
    }

    // Ueber einem LFO-Reiter: diesen LFO zeigen, damit man auf seine Regler ziehen kann
    const auto inPanel = lfoPanel.getLocalPoint (this, pos);
    const int tab = lfoPanel.tabAt (inPanel);

    if (tab >= 0 && tab != lfoPanel.getShownLfo())
        lfoPanel.showLfo (tab);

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

    const auto colour = modSourceColour (lfo);
    auto& o = owner;

    auto mark = [&] (juce::Rectangle<int> r, bool isHit)
    {
        const auto area = r.toFloat().reduced (1.0f);
        g.setColour (colour.withAlpha (isHit ? 0.22f : 0.06f));
        g.fillRect (area);
        g.setColour (colour.withAlpha (isHit ? 1.0f : 0.35f));
        g.drawRect (area, isHit ? 2.0f : 1.0f);
    };

    // Alle moeglichen Ziele dezent markieren, das Ziel unter der Maus deutlich
    for (int t = 0; t < numModTargets; ++t)
    {
        auto* s = o.getModTargetSlider (o.selectedBand, t);

        if (s == nullptr || ! s->isShowing())
            continue;

        mark (o.areaOf (*s), o.selectedBand == hit.slot && t == hit.target);
    }

    // Regler des angezeigten LFOs (ausser beim LFO selbst) und Reiter der anderen LFOs
    const int shown = o.lfoPanel.getShownLfo();

    if (EQAudioProcessor::canModulateLfo (lfo, shown))
    {
        for (int t = 0; t < numLfoModTargets; ++t)
            if (auto* s = o.lfoPanel.getTargetSlider (t); s != nullptr && s->isVisible())
                mark (o.areaOf (*s), hit.lfo == shown && t == hit.target);
    }

    for (int l = 0; l < numLfos; ++l)
    {
        if (l == shown || ! EQAudioProcessor::canModulateLfo (lfo, l))
            continue;

        const auto tab = o.getLocalArea (&o.lfoPanel, o.lfoPanel.getTabBounds (l)).toFloat().reduced (1.0f);
        g.setColour (colour.withAlpha (0.5f));
        g.drawRect (tab, 1.0f);
    }

    // Am Mauszeiger: Kaestchen in der Farbe der Quelle mit Nummer (Makros: "M1" ...)
    const auto m = mouse.toFloat();
    const float bw = isMacroSource (lfo) ? 26.0f : 18.0f;
    const auto box = juce::Rectangle<float> (m.x - bw * 0.5f, m.y - 9.0f, bw, 18.0f);
    g.setColour (colour);
    g.fillRect (box);
    g.setColour (juce::Colours::black);
    g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
    g.drawText (modSourceShortName (lfo), box, juce::Justification::centred);
}

void EditorContent::syncTypeBox (int band)
{
    // Auswahlliste an den Parameter anpassen (Preset, Automation, Rechtsklick-Menue im Analyzer).
    // Jedes Band kann Peak, Shelf, Low Cut (Hochpass) oder High Cut (Tiefpass) sein.
    auto& box = bands[(size_t) band].typeBox;
    const int type = audioProcessor.getBandSettings (stage, band).type;

    juce::ScopedValueSetter<bool> svs (syncingType, true);

    if (box.getNumItems() == 0)
    {
        const auto names = bandTypeNames();

        for (int t = 0; t < (int) numTypes; ++t)
            box.addItem (names[t], t + 1);
    }

    if (box.getSelectedId() != type + 1)
    {
        box.setSelectedId (type + 1, juce::dontSendNotification);
        updateBandEnablement (band);
    }
}

void EditorContent::mouseDown (const juce::MouseEvent& e)
{
    // Rechtsklick auf einen Regler mit LFO: Menue zum Entfernen / Umstellen
    if (e.mods.isPopupMenu())
        showModMenu (e);
}

void EditorContent::selectBand (int band)
{
    if (! audioProcessor.isBandUsed (stage, band))
        return;

    if (band == selectedBand && bands[(size_t) band].onButton.isVisible())
        return;

    selectedBand = band;
    analyzer.setSelectedBand (band);   // ruft onBandSelected erneut auf, endet aber oben
    updatePanel();
    bandBar.repaint();
}

void EditorContent::toggleBandOn (int slot)
{
    if (auto* param = audioProcessor.apvts.getParameter (paramId (stage, slot, "on")))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->getValue() > 0.5f ? 0.0f : 1.0f);
        param->endChangeGesture();
    }

    bandBar.repaint();
    analyzer.repaint();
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
        updateBands();

    if (! isCutSlot (selectedBand))
        syncTypeBox (selectedBand);

    if (rangeView)
        updateRangeEdges();

    bands[(size_t) selectedBand].modRings->refresh();
    updateSidechainButton();

    bandBar.repaint();
    repaint (meterArea.expanded (4, 24));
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
        ui.onButton.setButtonText (bandTitle (b));
        ui.freqLabel.setText (rangeView ? "AB" : "FREQ", juce::dontSendNotification);
        ui.freq.setEnabled (true);
    }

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
        bands[(size_t) b].freqLabel.setText (lowest ? "AB 20 HZ" : "AB", juce::dontSendNotification);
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
    b.qLabel.setText (cut ? "RESO" : "Q", juce::dontSendNotification);
    b.q.setEnabled (! (cut && slopeOrders[(size_t) slope] == 1));

    if (band == selectedBand)
        repaint (dynamicsArea);
}

//==============================================================================
void EditorContent::updateSidechainButton()
{
    juce::String text;
    const int slot = selectedBand;

    if (! isCutSlot (slot))
    {
        if (const auto link = audioProcessor.getSidechainLink (stage, slot))
        {
            text = "Sidechain:  ";

            if (auto* src = InstanceRegistry::get().findByUid (link->sourceUid))
            {
                text << InstanceRegistry::get().getDisplayName (*src) << juce::String::fromUTF8 (" \xc2\xb7 ");

                if (src->getNumStages() > 1)
                    text << "EQ " << (link->sourceStage + 1) << juce::String::fromUTF8 (" \xc2\xb7 ");

                text << "Band " << (link->sourceBand + 1);
            }
            else
            {
                text << "Quelle nicht gefunden";
            }
        }
        else
        {
            text = "Sidechain: keine";
        }
    }

    if (text != sidechainText)
    {
        sidechainText = text;
        sidechainButton.setButtonText (text);
        const bool linked = text.isNotEmpty() && ! text.endsWith ("keine");
        sidechainButton.setColour (juce::TextButton::textColourOffId, linked ? Theme::dynamics : Theme::textDim);
        sidechainButton.setTooltip (linked ? "Klick: Sidechain trennen"
                                           : "Sidechain verbinden: im Vergleich mit der rechten Maustaste vom Quell-Band auf dieses Band ziehen");
    }
}

void EditorContent::showSidechainMenu()
{
    const int slot = selectedBand;

    if (isCutSlot (slot) || ! audioProcessor.getSidechainLink (stage, slot).has_value())
        return;

    juce::PopupMenu menu;
    menu.addItem (1, "Sidechain trennen");

    juce::Component::SafePointer<EditorContent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sidechainButton), [safe, slot] (int result)
    {
        if (safe != nullptr && result == 1)
            safe->audioProcessor.setSidechainLink (safe->stage, slot, std::nullopt);
    });
}

//==============================================================================
std::vector<EditorContent::BandBar::Chip> EditorContent::BandBar::chips() const
{
    std::vector<Chip> result;
    auto& o = owner;
    constexpr int gap = 6, cutW = 104, addW = 84;
    const int w = getWidth(), h = getHeight();

    result.push_back ({ lowCutSlot, { 0, 0, cutW, h } });

    std::vector<int> used;
    for (int b : o.columnOrder)
        if (o.usedState[(size_t) b])
            used.push_back (b);

    const bool canAdd = (int) used.size() < maxBands;
    const int avail = w - 2 * (cutW + gap) - (canAdd ? addW + gap : 0);
    const int chipW = used.empty() ? 0 : juce::jmin (150, (avail - gap * ((int) used.size() - 1)) / (int) used.size());
    int x = cutW + gap;

    for (int b : used)
    {
        result.push_back ({ b, { x, 0, chipW, h } });
        x += chipW + gap;
    }

    if (canAdd)
        result.push_back ({ -1, { x, 0, addW, h } });

    result.push_back ({ highCutSlot, { w - cutW, 0, cutW, h } });
    return result;
}

void EditorContent::BandBar::paint (juce::Graphics& g)
{
    auto& o = owner;
    static const juce::StringArray typeNames { "Peak", "Low Shelf", "High Shelf", "Low Cut", "High Cut" };

    for (const auto& chip : chips())
    {
        const auto r = chip.bounds.toFloat().reduced (0.5f);
        const bool isHover = hover == chip.slot;

        if (chip.slot < 0)
        {
            g.setColour (Theme::control.brighter (isHover ? 0.15f : 0.0f));
            g.fillRect (r);
            g.setColour (Theme::controlBorder);
            g.drawRect (r, 1.0f);
            g.setColour (Theme::text);
            g.setFont (juce::FontOptions (13.0f));
            g.drawText (o.rangeView ? "+ Bereich" : "+ Band", chip.bounds, juce::Justification::centred);
            continue;
        }

        const int slot = chip.slot;
        const auto colour = bandColour (slot);
        const bool selected = slot == o.selectedBand;
        const bool on = o.audioProcessor.apvts.getRawParameterValue (paramId (o.stage, slot, "on"))->load() > 0.5f;
        const auto s = o.audioProcessor.getBandSettings (o.stage, slot);

        g.setColour (selected ? colour.withAlpha (0.14f).overlaidWith (juce::Colours::transparentBlack) : Theme::control.brighter (isHover ? 0.12f : 0.0f));
        g.fillRect (r);
        g.setColour (selected ? colour : Theme::controlBorder);
        g.drawRect (r, selected ? 1.5f : 1.0f);

        // Leuchtendes Kaestchen: Klick schaltet das Band ein/aus
        const auto led = ledArea (chip.bounds).toFloat();
        Theme::drawLed (g, juce::Rectangle<float> (10.0f, 10.0f).withCentre (led.getCentre()), colour, on);

        auto text = chip.bounds.withTrimmedLeft (led.getWidth() > 0 ? (int) led.getWidth() : 0).withTrimmedRight (6);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.setColour (on ? colour : colour.withAlpha (0.5f));

        if (isCutSlot (slot))
        {
            const juce::String freq = s.freq >= 1000.0f ? juce::String (s.freq / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (s.freq)) + " Hz";
            g.drawText (slotLabel (slot), text.removeFromLeft (26), juce::Justification::centredLeft);
            g.setFont (juce::FontOptions (12.5f));
            g.setColour (Theme::text.withAlpha (on ? 0.9f : 0.45f));
            g.drawText (freq, text, juce::Justification::centredLeft);
            continue;
        }

        const juce::String number = juce::String (slot + 1);
        g.drawText (number, text.removeFromLeft (number.length() > 1 ? 20 : 12), juce::Justification::centredLeft);
        text.removeFromLeft (6);

        if (text.getWidth() < 24)
            continue;

        juce::String info = o.rangeView ? juce::String ("Bereich") : typeNames[s.type];

        if (hasDynamics (s))
            info << (s.externalKey ? "  SC" : "") << (s.spectral ? "  SPEC" : "  DYN");

        g.setFont (juce::FontOptions (12.5f));
        g.setColour (Theme::text.withAlpha (on ? 0.9f : 0.45f));
        g.drawFittedText (info, text, juce::Justification::centredLeft, 1, 0.8f);
    }
}

void EditorContent::BandBar::mouseDown (const juce::MouseEvent& e)
{
    auto& o = owner;

    for (const auto& chip : chips())
    {
        if (! chip.bounds.contains (e.getPosition()))
            continue;

        if (chip.slot < 0)
        {
            o.addBandFromButton();
            return;
        }

        if (e.mods.isPopupMenu() && ! isCutSlot (chip.slot))
        {
            juce::PopupMenu menu;
            menu.addSectionHeader (o.bandTitle (chip.slot));
            menu.addItem (1, "Ein / Aus");
            menu.addItem (2, o.rangeView ? "Bereich entfernen" : "Band entfernen");
            const int slot = chip.slot;
            juce::Component::SafePointer<EditorContent> safe (&o);
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe, slot] (int result)
            {
                if (safe == nullptr)
                    return;

                if (result == 1) safe->toggleBandOn (slot);
                if (result == 2) safe->analyzer.removeBand (slot);
            });
            return;
        }

        if (ledArea (chip.bounds).contains (e.getPosition()))
            o.toggleBandOn (chip.slot);

        o.selectBand (chip.slot);
        return;
    }
}

void EditorContent::BandBar::mouseMove (const juce::MouseEvent& e)
{
    int h = -2;

    for (const auto& chip : chips())
        if (chip.bounds.contains (e.getPosition()))
            h = chip.slot;

    if (h != hover)
    {
        hover = h;
        setTooltip (h == -2 ? juce::String()
                    : h < 0 ? juce::String ("Neues Band hinzufuegen (oder Doppelklick in den Analyzer)")
                            : juce::String ("Klick = Band auswaehlen, Kaestchen = ein/aus, Rechtsklick = Menue"));
        repaint();
    }
}

void EditorContent::BandBar::mouseExit (const juce::MouseEvent&)
{
    hover = -2;
    repaint();
}

//==============================================================================
void EditorContent::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);

    // Titel
    {
        juce::GlyphArrangement ga;
        const juce::FontOptions font (20.0f, juce::Font::bold);
        g.setFont (font);
        const juce::String para ("E Q "), eq ("T");
        const float w1 = juce::GlyphArrangement::getStringWidth (font, para);
        const float w2 = juce::GlyphArrangement::getStringWidth (font, eq);
        const float x = ((float) getWidth() - w1 - w2) * 0.5f;
        g.setColour (Theme::text);
        g.drawText (para, juce::Rectangle<float> (x, 8.0f, w1 + 2.0f, 26.0f), juce::Justification::centredLeft);
        g.setColour (Theme::accent);
        g.drawText (eq, juce::Rectangle<float> (x + w1, 8.0f, w2 + 2.0f, 26.0f), juce::Justification::centredLeft);
    }

    const int slot = selectedBand;
    const bool cut = isCutSlot (slot);

    Theme::drawPanel (g, filterArea, bandColour (slot), "FILTER");
    Theme::drawPanel (g, dynamicsArea, Theme::dynamics, "DYNAMIK");
    Theme::drawPanel (g, lfoArea, lfoColour (juce::jlimit (0, numLfos - 1, audioProcessor.editorLfo.load())), {});
    Theme::drawPanel (g, macroArea, juce::Colour (0xffd9dde3), {});

    if (cut)
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (13.0f));
        g.drawFittedText ("Low Cut und High Cut haben keine Dynamik.\nFuer Dynamik ein normales Band waehlen.",
                          dynamicsArea.reduced (30, 0), juce::Justification::centred, 3);
        return;
    }

    if (! usedState[(size_t) slot])
        return;

    // Pegelanzeige: GR = momentane Gain-Aenderung der Dynamik, Pegel = erkannter Pegel mit Threshold-Strich
    const auto s = audioProcessor.getBandSettings (stage, slot);
    const bool dynamic = hasDynamics (s);
    const auto grBar = juce::Rectangle<int> (meterArea.getX(), meterArea.getY(), 16, meterArea.getHeight());
    const auto lvBar = juce::Rectangle<int> (meterArea.getRight() - 16, meterArea.getY(), 16, meterArea.getHeight());

    for (auto bar : { grBar, lvBar })
    {
        g.setColour (juce::Colour (0xff08090b));
        g.fillRect (bar);
        g.setColour (Theme::panelBorder);
        g.drawRect (bar, 1);
    }

    g.setColour (Theme::textDim);
    g.setFont (juce::FontOptions (10.5f));
    g.drawText ("GR", grBar.withY (grBar.getBottom() + 4).withHeight (14).expanded (8, 0), juce::Justification::centred);
    g.drawText ("Pegel", lvBar.withY (lvBar.getBottom() + 4).withHeight (14).expanded (12, 0), juce::Justification::centred);

    const auto inner = [] (juce::Rectangle<int> bar) { return bar.reduced (3).toFloat(); };

    // Gain-Aenderung: von der Mitte (0 dB) nach oben (Anhebung) oder unten (Absenkung), Skala +-18 dB
    const float gr = dynamic ? audioProcessor.getDynamicGainDb (stage, slot) : 0.0f;
    {
        const auto r = inner (grBar);
        const float mid = r.getCentreY();
        const float y = mid - juce::jlimit (-1.0f, 1.0f, gr / 18.0f) * r.getHeight() * 0.5f;
        g.setColour (Theme::dynamics);
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (r.getX(), juce::jmin (mid, y), r.getRight(), juce::jmax (mid, y)));
        g.setColour (Theme::textDim.withAlpha (0.6f));
        g.drawHorizontalLine (juce::roundToInt (mid), r.getX() - 2.0f, r.getRight() + 2.0f);
    }

    // Erkannter Pegel (-60..0 dBFS) mit Threshold
    {
        const auto r = inner (lvBar);
        auto yOf = [&r] (float db) { return r.getBottom() - juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f) * r.getHeight(); };
        const float level = audioProcessor.getDetectedLevelDb (stage, slot);
        g.setColour (Theme::accent.withAlpha (0.85f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (r.getX(), yOf (level), r.getRight(), r.getBottom()));
        g.setColour (Theme::dynamics);
        g.fillRect (juce::Rectangle<float> (r.getX() - 4.0f, yOf (s.thresh) - 1.0f, r.getWidth() + 8.0f, 2.0f));
    }

    g.setColour (dynamic ? Theme::dynamics : Theme::textDim);
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    g.drawText (dynamic ? juce::String (gr, 1) : juce::String ("--"), grBar.withY (grBar.getY() - 20).withHeight (16).expanded (12, 0),
                juce::Justification::centred);
}

void EditorContent::layoutSelected (int slot)
{
    auto& b = bands[(size_t) slot];
    const bool cut = isCutSlot (slot);

    // Feld: Beschriftung oben, Regler, Wert unten
    auto place = [] (juce::Slider& slider, juce::Label& label, juce::Point<int> centre, int size, float valueFont)
    {
        const int textH = size >= midKnob ? 22 : 18;
        auto cell = juce::Rectangle<int> (size, size + 16 + textH).withCentre (centre);
        label.setBounds (cell.removeFromTop (16));
        slider.getProperties().set ("valueFontSize", valueFont);
        slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, size, textH);
        slider.setBounds (cell);
    };

    // ---- Kopf des Filter-Felds: Band an/aus, Typ (bzw. Smooth), Entfernen ----
    const int headY = filterArea.getY() + 30;
    b.onButton.setBounds (filterArea.getX() + 14, headY, 150, 28);

    if (! cut)
    {
        b.typeBox.setBounds (filterArea.getX() + 172, headY + 1, 160, 26);
        b.smoothButton.setBounds (b.typeBox.getBounds());
        b.removeButton.setBounds (filterArea.getRight() - 14 - 96, headY + 1, 96, 26);
    }

    // ---- Filter: drei grosse Regler, Order klein darunter ----
    const int row1 = filterArea.getY() + 144;
    const int colX[] { filterArea.getX() + 82, filterArea.getX() + 235, filterArea.getX() + 388 };

    if (cut)
    {
        place (b.freq,  b.freqLabel,  { colX[0], row1 }, bigKnob, 15.0f);
        place (b.slope, b.slopeLabel, { colX[1], row1 }, bigKnob, 15.0f);
        place (b.q,     b.qLabel,     { colX[2], row1 }, bigKnob, 15.0f);
    }
    else
    {
        place (b.freq, b.freqLabel, { colX[0], row1 }, bigKnob, 15.0f);
        place (b.gain, b.gainLabel, { colX[1], row1 }, bigKnob, 15.0f);
        place (b.q,    b.qLabel,    { colX[2], row1 }, bigKnob, 15.0f);
        place (b.slope, b.slopeLabel, { colX[0], filterArea.getY() + 300 }, smallKnob - 6, 12.5f);

        // ---- Dynamik ----
        const int dx = dynamicsArea.getX();
        const int dy = dynamicsArea.getY();
        b.spectralButton.setBounds (dx + 14, headY + 1, 96, 26);
        place (b.thresh,  b.threshLabel,  { dx + 75,  dy + 146 }, midKnob, 14.0f);
        place (b.range,   b.rangeLabel,   { dx + 205, dy + 146 }, midKnob, 14.0f);
        place (b.attack,  b.attackLabel,  { dx + 75,  dy + 296 }, smallKnob - 4, 12.5f);
        place (b.release, b.releaseLabel, { dx + 205, dy + 296 }, smallKnob - 4, 12.5f);
        sidechainButton.setBounds (dx + 118, headY + 1, dynamicsArea.getWidth() - 132, 26);
    }

    b.modRings->setBounds (getLocalBounds());
    b.modRings->toFront (false);
}

void EditorContent::updatePanel()
{
    const int sel = selectedBand;

    for (int slot = 0; slot < numSlots; ++slot)
    {
        auto& ui = bands[(size_t) slot];
        const bool cut = isCutSlot (slot);
        const bool shown = slot == sel && (cut || usedState[(size_t) slot]);
        const bool node = ! rangeView;

        ui.onButton.setVisible (shown);
        ui.modRings->setVisible (shown);

        for (juce::Component* c : std::initializer_list<juce::Component*> { &ui.freq, &ui.freqLabel })
            c->setVisible (shown);

        // Q und Ordnung: nicht bei Bereichen im Range-Modus
        for (juce::Component* c : std::initializer_list<juce::Component*> { &ui.q, &ui.qLabel, &ui.slope, &ui.slopeLabel })
            c->setVisible (shown && (cut || node));

        if (! cut)
        {
            ui.typeBox.setVisible (shown && node);
            ui.smoothButton.setVisible (shown && ! node);
            ui.removeButton.setVisible (shown);

            for (juce::Component* c : std::initializer_list<juce::Component*> {
                     &ui.gain, &ui.gainLabel, &ui.spectralButton, &ui.thresh, &ui.threshLabel, &ui.range, &ui.rangeLabel,
                     &ui.attack, &ui.attackLabel, &ui.release, &ui.releaseLabel })
                c->setVisible (shown);
        }

        if (shown)
            layoutSelected (slot);
    }

    sidechainButton.setVisible (! isCutSlot (sel) && usedState[(size_t) sel]);
    sidechainText = {};
    updateSidechainButton();
    dragOverlay.toFront (false);
    repaint();
}

void EditorContent::updateBands()
{
    columnOrder = computeColumnOrder();

    for (int b = 0; b < maxBands; ++b)
        usedState[(size_t) b] = audioProcessor.isBandUsed (stage, b);

    applyMode();

    // Ausgewaehltes Band wurde entfernt (z. B. durch Undo oder ein Preset): anderes waehlen
    if (! isCutSlot (selectedBand) && ! usedState[(size_t) selectedBand])
    {
        int next = lowCutSlot;

        for (int b : columnOrder)
            if (usedState[(size_t) b])
            {
                next = b;
                break;
            }

        selectedBand = next;
        analyzer.setSelectedBand (next);
    }

    for (int b = 0; b < maxBands; ++b)
        if (usedState[(size_t) b])
            syncTypeBox (b);

    updatePanel();
    bandBar.repaint();
}

void EditorContent::resized()
{
    analyzer.setBounds (12, analyzerTop, baseWidth - 24, analyzerHeight);
    bandBar.setBounds (12, bandBarTop, baseWidth - 24, bandBarHeight);
    outGain.setBounds (baseWidth - 12 - 116, 8, 116, 28);
    lfoPanel.setBounds (lfoArea.reduced (1).withTrimmedTop (2));
    macroPanel.setBounds (macroArea.reduced (1).withTrimmedTop (2));
    updatePanel();
}

//==============================================================================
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

    // Letztes offenes Fenster: Standard-Aussehen wieder freigeben, bevor es geloescht wird
    content.reset();

    if (--openEditors == 0 && &juce::LookAndFeel::getDefaultLookAndFeel() == &*lookAndFeel)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

int EQAudioProcessorEditor::openEditors = 0;

bool EQAudioProcessorEditor::installLookAndFeel()
{
    ++openEditors;   // nur Message-Thread
    juce::LookAndFeel::setDefaultLookAndFeel (&*lookAndFeel);
    return true;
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
    // Die Oberflaeche bleibt intern immer in der Grundgroesse (baseWidth x baseHeight) und wird als Ganzes skaliert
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
    instanceBar.setBounds (10, 6, EditorContent::baseWidth - 20 - 124, 30);   // rechts daneben: Output

    stageTabs.setTransform (juce::AffineTransform::scale (scale));
    stageTabs.setBounds (10, EditorContent::tabsTop, EditorContent::baseWidth - 20, EditorContent::tabsHeight);

    overview.setTransform (juce::AffineTransform::scale (scale));
    overview.setBounds (0, 40, EditorContent::baseWidth, EditorContent::baseHeight - 40);

    if (! restoringSize)
        audioProcessor.editorWidth.store (getWidth());
}
