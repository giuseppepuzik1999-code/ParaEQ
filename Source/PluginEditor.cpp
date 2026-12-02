#include "PluginEditor.h"

EditorContent::EditorContent (EQAudioProcessor& p)
    : audioProcessor (p), analyzer (p)
{
    addAndMakeVisible (analyzer);
    analyzer.onBandSelected = [this] (int band) { selectBand (band); };

    auto& apvts = audioProcessor.apvts;

    for (int i = 0; i < numBands; ++i)
    {
        auto& b = bands[(size_t) i];

        b.onButton.setButtonText ("Band " + juce::String (i + 1));
        addAndMakeVisible (b.onButton);

        b.typeBox.addItemList (apvts.getParameter (paramId (i, "type"))->getAllValueStrings(), 1);
        addAndMakeVisible (b.typeBox);

        setupKnob (b.freq,  b.freqLabel,  "Freq");
        setupKnob (b.slope, b.slopeLabel, "Order");
        setupKnob (b.gain,  b.gainLabel,  "Gain");
        setupKnob (b.q,     b.qLabel,     "Q");
        setupKnob (b.thresh, b.threshLabel, "Thresh");
        setupKnob (b.range,  b.rangeLabel,  "Range");
        setupKnob (b.attack,  b.attackLabel,  "Att");
        setupKnob (b.release, b.releaseLabel, "Rel");

        // Gain als schmaler, senkrechter Fader
        b.gain.setSliderStyle (juce::Slider::LinearVertical);

        // Attack/Release sind dem Threshold untergeordnet: kleiner und in gedaempfter Schrift
        for (auto* l : { &b.attackLabel, &b.releaseLabel })
        {
            l->setFont (juce::FontOptions (11.0f));
            l->setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.6f));
        }

        b.onAtt     = std::make_unique<ButtonAttachment>   (apvts, paramId (i, "on"),      b.onButton);
        b.typeAtt   = std::make_unique<ComboBoxAttachment> (apvts, paramId (i, "type"),    b.typeBox);
        b.slopeAtt  = std::make_unique<SliderAttachment>   (apvts, paramId (i, "slope"),   b.slope);
        b.freqAtt   = std::make_unique<SliderAttachment>   (apvts, paramId (i, "freq"),    b.freq);
        b.gainAtt   = std::make_unique<SliderAttachment>   (apvts, paramId (i, "gain"),    b.gain);
        b.qAtt      = std::make_unique<SliderAttachment>   (apvts, paramId (i, "q"),       b.q);
        b.threshAtt = std::make_unique<SliderAttachment>   (apvts, paramId (i, "thresh"),  b.thresh);
        b.rangeAtt  = std::make_unique<SliderAttachment>   (apvts, paramId (i, "range"),   b.range);
        b.attackAtt  = std::make_unique<SliderAttachment>  (apvts, paramId (i, "attack"),  b.attack);
        b.releaseAtt = std::make_unique<SliderAttachment>  (apvts, paramId (i, "release"), b.release);

        // Kurze Anzeige der Filterordnung, damit sie in den schmalen Textkasten passt
        b.slope.textFromValueFunction = [] (double v)
        {
            const int index = juce::jlimit (0, numSlopes - 1, juce::roundToInt (v));
            return juce::String (6 * slopeOrders[(size_t) index]) + " dB";
        };
        b.slope.updateText();

        // Doppelklick setzt jeden Regler auf seinen Standardwert zurueck (Range z. B. auf "Off")
        for (auto [slider, suffix] : { std::pair<juce::Slider*, const char*> { &b.freq, "freq" }, { &b.slope, "slope" },
                                       { &b.gain, "gain" }, { &b.q, "q" }, { &b.thresh, "thresh" },
                                       { &b.range, "range" }, { &b.attack, "attack" }, { &b.release, "release" } })
            if (auto* param = apvts.getParameter (paramId (i, suffix)))
                slider->setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

        // Gain bei Cut-Filtern und Ordnung bei Peak-Filtern sind ohne Wirkung -> ausgrauen
        b.typeBox.onChange    = [this, i] { updateBandEnablement (i); };
        b.slope.onValueChange = [this, i] { updateBandEnablement (i); };
        b.range.onValueChange = [this, i] { updateBandEnablement (i); };
        updateBandEnablement (i);

        for (juce::Component* c : std::initializer_list<juce::Component*> {
                 &b.onButton, &b.typeBox, &b.freq, &b.slope, &b.gain, &b.q, &b.thresh, &b.range, &b.attack, &b.release,
                 &b.freqLabel, &b.slopeLabel, &b.gainLabel, &b.qLabel, &b.threshLabel, &b.rangeLabel,
                 &b.attackLabel, &b.releaseLabel })
            registerForSelection (*c, i);

        typeParams[(size_t) i] = apvts.getParameter (paramId (i, "type"));
        typeParams[(size_t) i]->addListener (this);
        qBeforeCut[(size_t) i] = -1.0f;
    }

    setupKnob (outGain, outGainLabel, "Output");
    outGainAtt = std::make_unique<SliderAttachment> (apvts, ParamIDs::outGain, outGain);

    setSize (baseWidth, baseHeight);
}

void EditorContent::registerForSelection (juce::Component& c, int band)
{
    c.getProperties().set ("band", band);
    c.addMouseListener (this, true);
}

void EditorContent::mouseDown (const juce::MouseEvent& e)
{
    // Bedienelement eines Bands (auch verschachtelte Teile wie der Textkasten eines Reglers)
    for (auto* c = e.eventComponent; c != nullptr && c != this; c = c->getParentComponent())
    {
        if (c->getProperties().contains ("band"))
        {
            selectBand ((int) c->getProperties()["band"]);
            return;
        }
    }

    // Klick auf eine freie Stelle einer Band-Spalte
    const auto pos = e.getEventRelativeTo (this).getPosition();

    for (int b = 0; b < numBands; ++b)
        if (columnBounds[(size_t) b].contains (pos))
            selectBand (b);
}

void EditorContent::selectBand (int band)
{
    if (band == selectedBand)
        return;

    selectedBand = band;
    analyzer.setSelectedBand (band);   // ruft onBandSelected erneut auf, endet aber oben
    repaint();
}

EditorContent::~EditorContent()
{
    for (auto* p : typeParams)
        if (p != nullptr)
            p->removeListener (this);
}

void EditorContent::updateBandEnablement (int band)
{
    auto& b = bands[(size_t) band];
    const int type  = juce::jmax (0, b.typeBox.getSelectedItemIndex());
    const int slope = juce::jlimit (0, numSlopes - 1, juce::roundToInt (b.slope.getValue()));
    const bool cut  = isCutType (type);

    b.gain.setEnabled (! cut);
    b.thresh.setEnabled (! cut);   // Cut-Filter haben keinen Gain -> keine Dynamik
    b.range.setEnabled (! cut);

    // Attack/Release wirken nur, wenn die Dynamik aktiv ist (Range nicht "Off")
    const bool dynamic = ! cut && std::abs ((float) b.range.getValue()) >= 0.05f;
    b.attack.setEnabled (dynamic);
    b.release.setEnabled (dynamic);
    repaint();
    b.slope.setEnabled (type != typePeak);

    // Bei Cut-Filtern steuert der Q-Regler die Resonanz an der Grenzfrequenz.
    // Ein Cut mit 6 dB/oct (1. Ordnung) kann keine Resonanz haben.
    b.qLabel.setText (cut ? "Reso" : "Q", juce::dontSendNotification);
    b.q.setEnabled (! (cut && slopeOrders[(size_t) slope] == 1));
}

void EditorContent::parameterGestureChanged (int parameterIndex, bool gestureIsStarting)
{
    // Die ComboBox-Attachments setzen den Typ als komplette Geste (Beginn, Wert, Ende) auf dem
    // Message-Thread. Host-Automation und Preset-Laden erzeugen keine Gesten.
    if (! juce::MessageManager::existsAndIsCurrentThread())
        return;

    for (int b = 0; b < numBands; ++b)
    {
        auto* p = typeParams[(size_t) b];

        if (p == nullptr || p->getParameterIndex() != parameterIndex)
            continue;

        const int type = audioProcessor.getBandSettings (b).type;

        if (gestureIsStarting)
            typeAtGestureStart[(size_t) b] = type;
        else if (type != typeAtGestureStart[(size_t) b])
            handleUserTypeChange (b, typeAtGestureStart[(size_t) b], type);

        return;
    }
}

void EditorContent::handleUserTypeChange (int band, int oldType, int newType)
{
    // Ein Peak-Band hat typischerweise Q = 1.0. Als Cut-Filter wuerde das eine Resonanzspitze
    // von gut +1 dB ergeben, hoehere Q-Werte entsprechend mehr. Deshalb beim Wechsel auf einen
    // Cut-Filter immer flach (Butterworth) starten und den alten Q-Wert merken.
    auto& savedQ = qBeforeCut[(size_t) band];

    if (! isCutType (oldType) && isCutType (newType))
    {
        savedQ = audioProcessor.getBandSettings (band).q;
        setQ (band, flatCutQ);
    }
    else if (isCutType (oldType) && ! isCutType (newType))
    {
        // Zurueck zu Peak/Shelf: vorherigen Q-Wert wiederherstellen, sonst den Standardwert
        setQ (band, savedQ > 0.0f ? savedQ : (newType == typePeak ? 1.0f : flatCutQ));
        savedQ = -1.0f;
    }
}

void EditorContent::setQ (int band, float q)
{
    if (auto* p = audioProcessor.apvts.getParameter (paramId (band, "q")))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (q));
        p->endChangeGesture();
    }
}

void EditorContent::setupKnob (juce::Slider& slider, juce::Label& label, const juce::String& labelText)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    addAndMakeVisible (slider);

    label.setText (labelText, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (label);
}

void EditorContent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    g.drawText ("ParaEQ", getLocalBounds().removeFromTop (40), juce::Justification::centred);

    for (int i = 0; i < numBands; ++i)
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

        g.setColour (colour.withAlpha (selected ? 1.0f : 0.5f));
        g.fillRoundedRectangle (col.getX() + 6.0f, col.getY() + 1.0f, col.getWidth() - 12.0f, 3.0f, 1.5f);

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
}

void EditorContent::resized()
{
    auto area = getLocalBounds().reduced (10);
    area.removeFromTop (30);

    analyzer.setBounds (area.removeFromTop (310));
    area.removeFromTop (8);

    // Rechte Spalte: Output Gain (die RTA-Kurven werden ueber die Legende im Analyzer geschaltet)
    auto rightPanel = area.removeFromRight (120).reduced (8, 4);

    rightPanel.removeFromTop (54);   // auf Hoehe der Freq-Regler
    outGainLabel.setBounds (rightPanel.removeFromTop (18));
    outGain.setBounds (rightPanel.removeFromTop (130));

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

    // Die acht Band-Spalten:
    //   Band an/aus, Typ
    //   Freq | Order
    //   Gain-Fader | Q
    //   Thresh | Range
    //   darunter kleiner und dem Threshold untergeordnet: Attack | Release
    const int columnWidth = area.getWidth() / numBands;

    for (int i = 0; i < numBands; ++i)
    {
        auto& b = bands[(size_t) i];
        auto colArea = area.removeFromLeft (columnWidth).reduced (2, 0);
        columnBounds[(size_t) i] = colArea;

        auto col = colArea.reduced (4, 6);

        b.onButton.setBounds (col.removeFromTop (24));
        col.removeFromTop (2);
        b.typeBox.setBounds (col.removeFromTop (24));
        col.removeFromTop (4);

        auto subRow = col.removeFromBottom (80);
        col.removeFromBottom (6);   // Platz fuer die Verbindungslinie von Thresh

        auto row = col.removeFromTop (96);
        layoutCell (row.removeFromLeft (row.getWidth() / 2), b.freqLabel, b.freq);
        layoutCell (row, b.slopeLabel, b.slope);

        auto dynRow = col.removeFromBottom (96);

        // Gain-Fader nimmt die ganze restliche Hoehe ein, Q steht daneben
        row = col;
        layoutCell (row.removeFromLeft (row.getWidth() / 2), b.gainLabel, b.gain);
        layoutCell (row.removeFromTop (96), b.qLabel, b.q);

        layoutCell (dynRow.removeFromLeft (dynRow.getWidth() / 2), b.threshLabel, b.thresh);
        layoutCell (dynRow, b.rangeLabel, b.range);

        subRow.removeFromLeft (8);   // leicht eingerueckt
        layoutSmallCell (subRow.removeFromLeft (subRow.getWidth() / 2), b.attackLabel, b.attack);
        layoutSmallCell (subRow, b.releaseLabel, b.release);
    }
}

//==============================================================================
EQAudioProcessorEditor::EQAudioProcessorEditor (EQAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), instanceBar (p), overview (p)
{
    showInstance (p);
    addChildComponent (overview);
    addAndMakeVisible (instanceBar);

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
    if (viewed == &target && content != nullptr)
        return;

    content.reset();   // alte Oberflaeche (und ihre Verbindungen zur alten Instanz) zuerst loesen
    viewed = &target;
    content = std::make_unique<EditorContent> (target);
    addAndMakeVisible (*content);
    content->setVisible (! overview.isVisible());
    content->toBack();   // Instanzen-Leiste bleibt darueber

    instanceBar.setViewedInstance (target);
    resized();
}

void EQAudioProcessorEditor::setOverviewShown (bool shown)
{
    overview.setVisible (shown);
    instanceBar.setOverviewShown (shown);

    if (content != nullptr)
        content->setVisible (! shown);   // spart auch die Rechenzeit des Haupt-Analyzers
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

    overview.setTransform (juce::AffineTransform::scale (scale));
    overview.setBounds (0, 40, EditorContent::baseWidth, EditorContent::baseHeight - 40);

    if (! restoringSize)
        audioProcessor.editorWidth.store (getWidth());
}
