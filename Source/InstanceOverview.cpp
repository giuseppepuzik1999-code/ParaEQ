#include "InstanceOverview.h"
#include "StageTabs.h"
#include "AnalyzerComponent.h"   // bandColour

namespace
{
    // Bearbeiten im Vergleich: Griffe im Spektrum und Regler-Feld links neben dem Spektrum
    constexpr float nodeHitRadius = 10.0f;   // Punkt anfassen
    constexpr float edgeGrab = 5.0f;         // Range-Modus: Grenze anfassen
    constexpr float rangeGrab = 18.0f;       // Range-Modus: Bereich nahe an seiner Gain-Linie anfassen
    constexpr int editorHeight = 108;        // Regler-Feld (Titel, Beschriftung, Regler)

    juce::RangedAudioParameter* bandParam (EQAudioProcessor& p, int stage, int slot, const char* suffix)
    {
        return p.apvts.getParameter (paramId (stage, slot, suffix));
    }

    void setParam (juce::RangedAudioParameter* p, float value)
    {
        if (p != nullptr)
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    }

    // Sidechain-Linie mit Signalrichtung: duenne Linie, darauf kleine Pfeile (Chevrons), die
    // langsam von der Quelle zum Ziel wandern, und eine Pfeilspitze am Ziel
    void drawFlowPath (juce::Graphics& g, const juce::Path& path, juce::Colour colour, bool active, float fade = 1.0f)
    {
        g.setColour (colour.withAlpha ((active ? 0.6f : 0.35f) * fade));
        g.strokePath (path, juce::PathStrokeType (1.4f));

        const float length = path.getLength();

        if (length < 4.0f)
            return;

        constexpr float spacing = 24.0f;
        const float speed = active ? 60.0f : 30.0f;   // Pixel pro Sekunde
        const float phase = std::fmod ((float) (juce::Time::getMillisecondCounterHiRes() * 0.001) * speed, spacing);

        auto chevron = [&] (float d, float size, float thickness)
        {
            const auto p  = path.getPointAlongPath (d);
            const auto p2 = path.getPointAlongPath (juce::jmin (length, d + 2.0f));
            const auto p1 = path.getPointAlongPath (juce::jmax (0.0f, d - 2.0f));
            const float angle = std::atan2 (p2.y - p1.y, p2.x - p1.x);

            juce::Path c;
            c.startNewSubPath (-size, -size * 0.8f);
            c.lineTo (0.0f, 0.0f);
            c.lineTo (-size, size * 0.8f);
            c.applyTransform (juce::AffineTransform::rotation (angle).translated (p));
            g.strokePath (c, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };

        g.setColour (colour.withAlpha ((active ? 1.0f : 0.75f) * fade));

        for (float d = phase + 10.0f; d < length - 16.0f; d += spacing)
            chevron (d, 4.0f, 1.8f);

        // Pfeilspitze kurz vor dem Ziel-Punkt
        const float tipD = juce::jmax (0.0f, length - 7.0f);
        const auto tip  = path.getPointAlongPath (tipD);
        const auto back = path.getPointAlongPath (juce::jmax (0.0f, tipD - 3.0f));
        const float angle = std::atan2 (tip.y - back.y, tip.x - back.x);

        juce::Path head;
        head.addTriangle (0.0f, 0.0f, -10.0f, -5.5f, -10.0f, 5.5f);
        head.applyTransform (juce::AffineTransform::rotation (angle).translated (tip));
        g.fillPath (head);
    }

    juce::String slotName (int slot)
    {
        if (slot == lowCutSlot)  return "Low Cut";
        if (slot == highCutSlot) return "High Cut";
        return "B" + juce::String (slot + 1);
    }

    constexpr float minFreq = 20.0f, maxFreq = 20000.0f;
    constexpr float specMinDb = -90.0f, specMaxDb = 0.0f;   // Spektrum (dBFS)
    constexpr float eqRangeDb = 24.0f;                       // EQ-Kurve: +-24 dB
    constexpr int numPoints = 240;                           // Punkte pro Kurve
    constexpr int hiddenRowHeight = 34;
    constexpr int headerHeight = 58;                         // Knoepfe + Frequenzbeschriftung

    const juce::Colour ownColour { 0xff5ec8ff };
    const juce::Colour sidechainColour { 0xffffa040 };

    juce::String formatFreq (float f)
    {
        return f < 1000.0f ? juce::String (juce::roundToInt (f)) + " Hz"
                           : juce::String (f / 1000.0f, f < 10000.0f ? 1 : 0) + " kHz";
    }

    // "Band 2 (Peak, 80 Hz)"
    juce::String bandText (const EQAudioProcessor& p, int stage, int band)
    {
        static const juce::StringArray types { "Peak", "Low Shelf", "High Shelf", "Low Cut", "High Cut" };
        const auto s = p.getBandSettings (stage, band);
        const auto type = p.isRangeMode (stage) ? juce::String ("Bereich ab") : types[s.type];
        return "Band " + juce::String (band + 1) + "  (" + type + " " + formatFreq (s.freq) + ")";
    }

    // Kurzform fuer die Anzeige: "Kick \xc2\xb7 B1" bzw. "Kick \xc2\xb7 EQ 2 \xc2\xb7 B1"
    juce::String shortBandName (const EQAudioProcessor& p, int stage, int band, bool withInstance)
    {
        juce::String t;

        if (withInstance)
            t << InstanceRegistry::get().getDisplayName (p) << juce::String::fromUTF8 (" \xc2\xb7 ");

        if (p.getNumStages() > 1)
            t << stageName (stage) << juce::String::fromUTF8 (" \xc2\xb7 ");

        return t + "B" + juce::String (band + 1);
    }

    bool sameLink (const std::optional<EQAudioProcessor::SidechainLink>& l, const juce::String& uid, int stage, int band)
    {
        return l.has_value() && l->sourceUid == uid && l->sourceStage == stage && l->sourceBand == band;
    }

    // Wirkt das Band als Hoch-/Tiefpass? Feste Low/High-Cut-Slots und normale Baender mit
    // Typ Low Cut / High Cut (im Range-Modus sind normale Baender immer Bereiche).
    bool actsAsCut (const EQAudioProcessor& p, int stage, int slot)
    {
        if (isCutSlot (slot))
            return true;

        return slot >= 0 && ! p.isRangeMode (stage) && isCutType (p.getBandSettings (stage, slot).type);
    }
}

float InstanceOverview::freqToX (float freq, float width)
{
    return width * std::log (freq / minFreq) / std::log (maxFreq / minFreq);
}

//==============================================================================
// Eine Zeile: links Name und Knoepfe, rechts Spektrum + EQ-Kurve der Instanz
class InstanceOverview::Row : public juce::Component
{
public:
    Row (InstanceOverview& o, EQAudioProcessor& p, bool isOwn)
        : overview (o), processor (p), own (isOwn)
    {
        setComponentID ("overviewRow");   // fuer die automatischen Tests
        visibleToggle.setTooltip ("Im Vergleich anzeigen / ausblenden");
        visibleToggle.onClick = [this]
        {
            InstanceRegistry::get().setHidden (processor, ! visibleToggle.getToggleState());
        };
        addAndMakeVisible (visibleToggle);

        upButton.setTooltip ("Nach oben");
        downButton.setTooltip ("Nach unten");
        upButton.onClick   = [this] { InstanceRegistry::get().move (processor, -1); };
        downButton.onClick = [this] { InstanceRegistry::get().move (processor, +1); };
        addAndMakeVisible (upButton);
        addAndMakeVisible (downButton);

        sidechainButton.setTooltip (juce::String::fromUTF8 ("Ein Band dieser Instanz auf den Pegel eines Bands einer anderen Instanz reagieren lassen (Sidechain)"));
        sidechainButton.setColour (juce::TextButton::textColourOffId, sidechainColour);
        sidechainButton.onClick = [this] { showSidechainMenu(); };
        addAndMakeVisible (sidechainButton);

        openButton.setTooltip ("In diesem Fenster bearbeiten");
        openButton.onClick = [this] { open(); };
        addAndMakeVisible (openButton);

        // Regler fuer das ausgewaehlte Band (erscheinen erst nach Klick auf ein Band im Spektrum)
        for (auto* k : { &freqKnob, &qKnob })
        {
            k->setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 16);
            k->setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colours::white.withAlpha (0.18f));
            addChildComponent (*k);
        }

        copyFreqButton.setColour (juce::TextButton::textColourOffId, sidechainColour);
        copyFreqButton.onClick = [this] { copySourceFreq(); };
        addChildComponent (copyFreqButton);

        closeEditButton.setTooltip ("Auswahl aufheben");
        closeEditButton.onClick = [this] { selectBand (-1, -1); };
        addChildComponent (closeEditButton);

        currentTap().addReader();
        processor.getCompareTap().addReader();   // Ausgang fuer den Master-RTA
        spectrumDb.fill (specMinDb);
        outputDb.fill (specMinDb);
        eqDb.fill (0.0f);
        for (auto& c : stageDb)
            c.fill (0.0f);
        numShownStages = processor.getNumStages();
        refresh();
    }

    ~Row() override
    {
        if (overview.linkDrag.source == &processor)
            overview.linkDrag = {};

        endDrag();
        freqAtt.reset();
        qAtt.reset();
        currentTap().removeReader();
        processor.getCompareTap().removeReader();
    }

    // Welcher EQ in dieser Zeile gezeigt wird: -1 = alle zusammen (Ausgang des Plugins)
    void setViewStage (int stage)
    {
        if (stage == viewStage)
            return;

        currentTap().removeReader();
        viewStage = stage;
        currentTap().addReader();
        lastWritten = 0;
        repaint();
    }

    EQAudioProcessor& getProcessor() const { return processor; }
    bool isHiddenRow() const { return hidden; }

    // Fuer den Master-RTA: Spektrum am Ausgang der Instanz (dBFS je Bildpunkt) und ihre Farbe
    const std::array<float, (size_t) numPoints>& getOutputSpectrum() const { return outputDb; }
    juce::Colour getAccent() const { return trackColour.value_or (own ? ownColour : juce::Colours::grey); }

    void refresh()
    {
        auto& registry = InstanceRegistry::get();
        name = registry.getDisplayName (processor);
        trackColour = registry.getTrackColour (processor);
        hidden = registry.isHidden (processor);
        visibleToggle.setToggleState (! hidden, juce::dontSendNotification);

        if (hidden)
            selectBand (-1, -1);

        repaint();
    }

    // Mindesthoehe der Zeile (mit Regler-Feld hoeher), 0 = keine Vorgabe
    int getMinHeight() const
    {
        return (selStage >= 0 && ! hidden) ? editorTop() + editorHeight + 8 : 0;
    }

    // Neue Daten holen (30x pro Sekunde, nur fuer sichtbare Zeilen)
    void update (juce::dsp::FFT& fft)
    {
        if (hidden)
            return;

        // Anzahl der EQs kann sich jederzeit aendern
        const int n = processor.getNumStages();

        if (n != numShownStages)
        {
            numShownStages = n;

            if (viewStage >= n || n < 2)
                setViewStage (-1);

            // Regler-Feld rutscht mit den EQ-Knoepfen nach unten bzw. oben
            resized();
            overview.layoutRows();
            repaint();
        }

        // Ausgewaehltes Band entfernt, EQ ausgeblendet usw.: Auswahl aufheben
        if (selStage >= 0 && ! dragging
            && (selStage >= n || ! stageVisible (selStage) || ! handlePos (selStage, selSlot, false).has_value()))
            selectBand (-1, -1);

        updateEditorState();
        updateSpectrum (fft, currentTap(), lastWritten, spectrumDb);

        // Ausgang des Plugins fuer den Master-RTA (bei "Alle" ist das schon das Zeilen-Spektrum)
        if (viewStage < 0)
            outputDb = spectrumDb;
        else
            updateSpectrum (fft, processor.getCompareTap(), lastWrittenOutput, outputDb);

        updateEqCurve();
        repaint (spectrumArea());
    }

    void open()
    {
        // Gewaehlten EQ direkt im Fenster zeigen
        if (viewStage >= 0)
            processor.editorStage.store (viewStage);

        if (overview.onOpenInstance)
            overview.onOpenInstance (processor);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        // Doppelklick auf ein Band soll nicht das Fenster umschalten
        if (findHit (e.position).slot < 0)
            open();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = 0; i <= numShownStages; ++i)
        {
            if (chipBounds (i).contains (e.getPosition()))
            {
                setViewStage (i - 1);
                return;
            }
        }

        if (hidden || ! spectrumArea().toFloat().expanded (4.0f).contains (e.position))
            return;

        const auto hit = findHit (e.position);

        // Rechtsklick auf ein Band und ziehen: Sidechain von diesem Band (Quelle) zu einem anderen (Ziel)
        if (e.mods.isPopupMenu())
        {
            if (hit.slot >= 0 && ! actsAsCut (processor, hit.stage, hit.slot))
            {
                linkDragging = true;
                linkHit = hit;
                overview.linkDrag = { true, &processor, hit.stage, hit.slot, toHolder (e) };
                overview.repaintLinks();
            }

            return;
        }

        // Klick auf eine freie Stelle hebt die Auswahl auf
        if (hit.slot < 0)
        {
            selectBand (-1, -1);
            return;
        }

        selectBand (hit.stage, hit.slot);

        // Ziehen wie im normalen Fenster: Punkte frei (Cuts nur Frequenz), Bereiche nur Gain,
        // Grenzen zwischen Bereichen nur Frequenz (nicht ueber die Nachbargrenzen hinaus)
        drag = hit;
        dragging = true;

        if (hit.edge)
        {
            const auto ranges = getRanges (hit.stage);

            for (size_t i = 0; i < ranges.size(); ++i)
            {
                if (ranges[i].slot != hit.slot)
                    continue;

                edgeLimitLo = i > 0 ? ranges[i - 1].lo : minFreq;
                edgeLimitHi = ranges[i].hi;
            }

            dragFreq = true;
            dragGain = false;
        }
        else
        {
            dragOffset = handlePos (hit.stage, hit.slot, false).value_or (e.position) - e.position;
            dragFreq = ! (processor.isRangeMode (hit.stage) && ! isCutSlot (hit.slot));
            dragGain = ! actsAsCut (processor, hit.stage, hit.slot);
        }

        if (dragFreq)
            if (auto* p = bandParam (processor, drag.stage, drag.slot, "freq"))
                p->beginChangeGesture();

        if (dragGain)
            if (auto* p = bandParam (processor, drag.stage, drag.slot, "gain"))
                p->beginChangeGesture();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (linkDragging)
        {
            overview.linkDrag.to = toHolder (e);
            overview.repaintLinks();

            // Am Rand der Liste automatisch weiterscrollen
            const auto vpPos = e.getEventRelativeTo (&overview.viewport).getPosition();
            overview.viewport.autoScroll (vpPos.x, vpPos.y, 30, 12);
            return;
        }

        if (! dragging)
            return;

        if (drag.edge)
        {
            const float f = juce::jlimit (edgeLimitLo * 1.03f, edgeLimitHi / 1.03f, freqAtX (e.position.x));
            setParam (bandParam (processor, drag.stage, drag.slot, "freq"), f);
        }
        else
        {
            const auto pos = e.position + dragOffset;

            if (dragFreq)
                setParam (bandParam (processor, drag.stage, drag.slot, "freq"), freqAtX (pos.x));

            if (dragGain)
            {
                const auto area = spectrumArea().toFloat();
                float db = juce::jmap (pos.y, area.getBottom() - 2.0f, area.getY() + 2.0f, -eqRangeDb, eqRangeDb);
                db = std::round (db * 10.0f) / 10.0f;
                setParam (bandParam (processor, drag.stage, drag.slot, "gain"), db);
            }
        }

        repaint (spectrumArea());
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (linkDragging)
        {
            linkDragging = false;
            overview.linkDrag.active = false;
            overview.repaintLinks();

            if (e.getDistanceFromDragStart() < 6)
                showBandMenu (linkHit);   // nur geklickt: Menue des Bands
            else
                finishLinkDrag (toHolder (e));

            return;
        }

        endDrag();
        mouseMove (e);
    }

    // Ziel unter einem Punkt (Koordinaten von rowHolder): normales Band in irgendeiner Zeile
    static bool findLinkTarget (InstanceOverview& o, juce::Point<float> holderPos, Row*& row, int& stage, int& slot)
    {
        for (auto& r : o.rows)
        {
            if (! r->getBounds().toFloat().contains (holderPos))
                continue;

            const auto hit = r->findHit (holderPos - r->getPosition().toFloat());

            if (hit.slot < 0 || actsAsCut (r->processor, hit.stage, hit.slot))
                return false;

            row = r.get();
            stage = hit.stage;
            slot = hit.slot;
            return true;
        }

        return false;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto hit = hidden ? Hit {} : findHit (e.position);

        if (hit.stage != hover.stage || hit.slot != hover.slot || hit.edge != hover.edge)
        {
            hover = hit;
            repaint (spectrumArea());
        }

        if (hit.slot < 0)
            setMouseCursor (juce::MouseCursor::NormalCursor);
        else if (hit.edge || actsAsCut (processor, hit.stage, hit.slot))
            setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
        else if (processor.isRangeMode (hit.stage))
            setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        else
            setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hover.slot >= 0)
        {
            hover = {};
            repaint (spectrumArea());
        }
    }

    void resized() override
    {
        auto left = getLocalBounds().removeFromLeft (listWidth).reduced (8, 4);
        auto top = left.removeFromTop (26);

        visibleToggle.setBounds (top.removeFromLeft (26));

        if (hidden)
        {
            // Eingeklappt: alles in einer Zeile
            openButton.setBounds (top.removeFromRight (64).reduced (0, 2));
            top.removeFromRight (4);
            downButton.setBounds (top.removeFromRight (26).reduced (0, 2));
            upButton.setBounds (top.removeFromRight (26).reduced (0, 2));
        }
        else
        {
            left.removeFromTop (4);
            auto buttons = left.removeFromTop (26);
            buttons.removeFromLeft (26);
            upButton.setBounds (buttons.removeFromLeft (30));
            buttons.removeFromLeft (4);
            downButton.setBounds (buttons.removeFromLeft (30));
            buttons.removeFromLeft (10);
            openButton.setBounds (buttons.removeFromLeft (84));
            buttons.removeFromLeft (6);
            sidechainButton.setBounds (buttons.removeFromLeft (84));
        }

        sidechainButton.setVisible (! hidden);

        // Regler-Feld: Titel mit "x", darunter Frequenz, Q und ggf. "Frequenz der Quelle"
        const bool showEditor = selStage >= 0 && ! hidden;
        freqKnob.setVisible (showEditor);
        qKnob.setVisible (showEditor);
        closeEditButton.setVisible (showEditor);

        if (showEditor)
        {
            auto panel = editorBounds().reduced (4, 2);
            auto title = panel.removeFromTop (18);
            closeEditButton.setBounds (title.removeFromRight (20));
            panel.removeFromTop (14);   // Beschriftung der Regler
            freqKnob.setBounds (panel.removeFromLeft (70));
            qKnob.setBounds (panel.removeFromLeft (70));
            panel.removeFromLeft (6);
            copyFreqButton.setBounds (panel.removeFromTop (26).withTrimmedTop (2));
        }

        updateEditorState();
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds();
        const auto accent = trackColour.value_or (own ? ownColour : juce::Colours::grey);

        // Hintergrund und Farbstreifen (Spurfarbe aus der DAW, falls bekannt)
        g.setColour (juce::Colours::white.withAlpha (hidden ? 0.02f : 0.04f));
        g.fillRoundedRectangle (bounds.toFloat().reduced (2.0f, 2.0f), 5.0f);
        g.setColour (accent.withAlpha (hidden ? 0.35f : 0.9f));
        g.fillRoundedRectangle (4.0f, 4.0f, 4.0f, (float) getHeight() - 8.0f, 2.0f);

        // Name
        auto nameArea = juce::Rectangle<int> (42, 4, listWidth - 50, 26);

        if (hidden)
            nameArea.setRight (listWidth - 130);

        g.setColour (juce::Colours::white.withAlpha (hidden ? 0.4f : 1.0f));
        g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
        g.drawFittedText (name, nameArea, juce::Justification::centredLeft, 1);

        if (hidden)
        {
            g.setColour (juce::Colours::white.withAlpha (0.3f));
            g.setFont (juce::FontOptions (12.0f));
            g.drawText ("ausgeblendet", juce::Rectangle<int> (listWidth, 0, getWidth() - listWidth - 10, getHeight()),
                        juce::Justification::centredLeft);
            return;
        }

        // Kurzinfo: welche Baender aktiv sind (im gewaehlten EQ bzw. in allen)
        int active = 0, dynamic = 0;
        const int n = processor.getNumStages();

        for (int k = 0; k < n; ++k)
        {
            if (viewStage >= 0 && k != viewStage)
                continue;

            for (int b = 0; b < numSlots; ++b)
            {
                const auto s = processor.getBandSettings (k, b);
                active  += s.on ? 1 : 0;
                dynamic += hasDynamics (s) ? 1 : 0;
            }
        }

        juce::String info;

        if (n > 1)
            info << (viewStage < 0 ? juce::String (n) + " EQs: " : stageName (viewStage) + ": ");

        info << active << (active == 1 ? " Band aktiv" : juce::String::fromUTF8 (" B\xc3\xa4nder aktiv"));
        if (dynamic > 0)
            info << ", " << dynamic << " dynamisch";
        if (own)
            info << "\n(dieses Fenster)";

        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.setFont (juce::FontOptions (12.0f));
        g.drawFittedText (info, juce::Rectangle<int> (42, 66, listWidth - 50, 34), juce::Justification::topLeft, 2);

        // Auswahl des EQs: "Alle" oder ein einzelner EQ der Instanz
        if (numShownStages > 1)
        {
            for (int i = 0; i <= numShownStages; ++i)
            {
                const auto r = chipBounds (i).toFloat();
                const bool sel = (i - 1 == viewStage);
                const auto c = i == 0 ? juce::Colours::white : stageColour (i - 1);
                const bool off = i > 0 && ! processor.isStageOn (i - 1);

                g.setColour (c.withAlpha (sel ? 0.3f : 0.06f));
                g.fillRoundedRectangle (r, 4.0f);
                g.setColour (c.withAlpha (sel ? 0.9f : 0.35f));
                g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
                g.setColour (juce::Colours::white.withAlpha (off ? 0.35f : (sel ? 1.0f : 0.7f)));
                g.setFont (juce::FontOptions (11.5f, sel ? juce::Font::bold : juce::Font::plain));
                g.drawText (i == 0 ? juce::String ("Alle") : stageName (i - 1), r, juce::Justification::centred);
            }
        }

        paintEditor (g);
        paintSpectrum (g, accent);
        paintHandles (g);
        paintSidechainInfo (g);
    }

    // Punkt eines Bands im Spektrum (Zeilen-Koordinaten) mit momentanem Gain (fuer die Sidechain-Linien)
    std::optional<juce::Point<float>> bandPoint (int stage, int band) const
    {
        return handlePos (stage, band, true);
    }

    // Wird das Band in dieser Zeile gerade gezeigt? (Zeile eingeblendet und sein EQ ausgewaehlt bzw. "Alle")
    bool isBandShown (int stage) const
    {
        return ! hidden && stageVisible (stage);
    }

    // Wo das Band laege, auch wenn es gerade nicht gezeigt wird (ausgeblendete Zeile: im schmalen
    // Streifen bei seiner Frequenz). Fuer Sidechain-Linien, deren anderes Ende sichtbar ist.
    std::optional<juce::Point<float>> linkPoint (int stage, int band) const
    {
        return handlePos (stage, band, true, true);
    }

    //--------------------------------------------------------------------------
    // Band zum Bearbeiten auswaehlen (-1 = keins): Regler mit den Parametern der Instanz verbinden.
    // Die Regler setzen die Parameter wie das Plugin-Fenster der Instanz (mit Host-Benachrichtigung).
    void selectBand (int stage, int slot)
    {
        if (stage == selStage && slot == selSlot)
            return;

        freqAtt.reset();
        qAtt.reset();
        selStage = stage;
        selSlot = slot;

        if (selStage >= 0)
        {
            auto attach = [this] (juce::Slider& knob, const char* suffix, std::unique_ptr<juce::SliderParameterAttachment>& att)
            {
                if (auto* p = bandParam (processor, selStage, selSlot, suffix))
                {
                    att = std::make_unique<juce::SliderParameterAttachment> (*p, knob, nullptr);
                    knob.setDoubleClickReturnValue (true, p->convertFrom0to1 (p->getDefaultValue()));
                }
            };

            attach (freqKnob, "freq", freqAtt);
            attach (qKnob, "q", qAtt);

            const auto c = stageColour (selStage);   // Farbe des EQs, zu dem das Band gehoert
            for (auto* k : { &freqKnob, &qKnob })
            {
                k->setColour (juce::Slider::rotarySliderFillColourId, c);
                k->setColour (juce::Slider::thumbColourId, c.brighter (0.3f));
            }
        }

        resized();
        overview.layoutRows();
        repaint();
    }

    int getSelectedStage() const { return selStage; }
    int getSelectedSlot() const { return selSlot; }

    //--------------------------------------------------------------------------
    // Sidechain-Menue: zuerst das Band dieser Instanz, das reagieren soll (Ziel),
    // dann Instanz -> (EQ) -> Band, dessen Pegel es steuert (Quelle)
    void showSidechainMenu()
    {
        auto& registry = InstanceRegistry::get();
        const auto instances = registry.getInstances();
        const auto targetUid = registry.getUid (processor);

        juce::PopupMenu menu;
        menu.addSectionHeader (juce::String::fromUTF8 ("Welches Band soll reagieren? (Threshold/Range dieses Bands)"));

        const int n = processor.getNumStages();
        bool anyBand = false, anyLink = false;

        for (int k = 0; k < n; ++k)
        {
            juce::PopupMenu stageMenu;

            for (int b = 0; b < maxBands; ++b)
            {
                if (! processor.isBandUsed (k, b))
                    continue;

                const auto link = processor.getSidechainLink (k, b);
                auto text = bandText (processor, k, b);

                if (link.has_value())
                {
                    text << juce::String::fromUTF8 ("   \xe2\x97\x80 ") << linkSourceText (*link);
                    anyLink = true;
                }

                stageMenu.addSubMenu (text, buildSourceMenu (targetUid, k, b, link, instances), true, nullptr, link.has_value());
                anyBand = true;
            }

            if (n > 1)
                menu.addSubMenu (stageName (k), stageMenu, stageMenu.getNumItems() > 0);
            else
                for (juce::PopupMenu::MenuItemIterator it (stageMenu); it.next();)
                    menu.addItem (it.getItem());
        }

        if (! anyBand)
            menu.addItem (juce::String::fromUTF8 ("Keine B\xc3\xa4nder vorhanden"), false, false, nullptr);

        if (anyLink)
        {
            menu.addSeparator();
            menu.addItem ("Alle Sidechains dieser Instanz trennen", [targetUid]
            {
                if (auto* t = InstanceRegistry::get().findByUid (targetUid))
                    for (int k = 0; k < maxEqStages; ++k)
                        for (int b = 0; b < maxBands; ++b)
                            t->setSidechainLink (k, b, std::nullopt);
            });
        }

        menu.addSeparator();
        menu.addItem (juce::String::fromUTF8 ("Hinweis: \"Bridged\" bzw. in eigenem Prozess laufende Instanzen sind nicht erreichbar"),
                      false, false, nullptr);

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&sidechainButton));
    }

    juce::PopupMenu buildSourceMenu (const juce::String& targetUid, int targetStage, int targetBand,
                                     const std::optional<EQAudioProcessor::SidechainLink>& current,
                                     const std::vector<EQAudioProcessor*>& instances) const
    {
        auto& registry = InstanceRegistry::get();
        juce::PopupMenu menu;
        menu.addSectionHeader ("Reagiert auf den Pegel von ...");

        for (auto* p : instances)
        {
            const auto sourceUid = registry.getUid (*p);
            const int ns = p->getNumStages();
            juce::PopupMenu instMenu;
            bool instTicked = false;

            for (int k = 0; k < ns; ++k)
            {
                juce::PopupMenu stageMenu;
                bool stageTicked = false;

                for (int b = 0; b < maxBands; ++b)
                {
                    if (! p->isBandUsed (k, b) || (p == &processor && k == targetStage && b == targetBand))
                        continue;

                    const bool ticked = sameLink (current, sourceUid, k, b);
                    stageTicked = stageTicked || ticked;

                    stageMenu.addItem (bandText (*p, k, b), true, ticked, [targetUid, targetStage, targetBand, sourceUid, k, b]
                    {
                        // Ziel ueber die Kennung suchen: die Instanz koennte inzwischen geloescht sein
                        if (auto* t = InstanceRegistry::get().findByUid (targetUid))
                            t->connectSidechain (targetStage, targetBand, { sourceUid, k, b });
                    });
                }

                instTicked = instTicked || stageTicked;

                if (ns > 1)
                    instMenu.addSubMenu (stageName (k), stageMenu, stageMenu.getNumItems() > 0, nullptr, stageTicked);
                else
                    for (juce::PopupMenu::MenuItemIterator it (stageMenu); it.next();)
                        instMenu.addItem (it.getItem());
            }

            auto name = registry.getDisplayName (*p);
            if (p == &processor)
                name << " (diese Instanz)";

            menu.addSubMenu (name, instMenu, instMenu.getNumItems() > 0, nullptr, instTicked);
        }

        if (instances.size() < 2)
            menu.addItem (juce::String::fromUTF8 ("Keine weitere ParaEQ-Instanz gefunden"), false, false, nullptr);

        if (current.has_value())
        {
            menu.addSeparator();
            menu.addItem ("Sidechain trennen", [targetUid, targetStage, targetBand]
            {
                if (auto* t = InstanceRegistry::get().findByUid (targetUid))
                    t->setSidechainLink (targetStage, targetBand, std::nullopt);
            });
        }

        return menu;
    }

    static juce::String linkSourceText (const EQAudioProcessor::SidechainLink& link)
    {
        if (auto* src = InstanceRegistry::get().findByUid (link.sourceUid))
            return shortBandName (*src, link.sourceStage, link.sourceBand, true);

        return "Quelle nicht gefunden";
    }

private:
    // Angefasstes Band: stage/slot (-1 = nichts), edge = Grenze zwischen zwei Bereichen (Range-Modus)
    struct Hit
    {
        int stage = -1, slot = -1;
        bool edge = false;
    };

    // Range-Modus: Bereiche eines EQs von tief nach hoch
    struct RangeSpan
    {
        int slot;
        float lo, hi;     // sichtbare Grenzen (unterster/oberster bis 20 Hz/20 kHz)
        bool lowest;      // unterster Bereich: keine verschiebbare untere Grenze
        bool enabled;
    };

    std::vector<RangeSpan> getRanges (int stage) const
    {
        std::array<BandSettings, numSlots> settings;
        processor.getStageSettings (stage, settings);

        std::array<int, maxBands> order {};
        const int n = sortRanges (settings, order);
        std::vector<RangeSpan> result;

        for (int i = 0; i < n; ++i)
        {
            const int slot = order[(size_t) i];
            const auto& s = settings[(size_t) slot];
            result.push_back ({ slot, s.rangeLo > 0.0f ? s.rangeLo : minFreq, s.rangeHi > 0.0f ? s.rangeHi : maxFreq,
                                i == 0, processor.getBandSettings (stage, slot).on });
        }

        return result;
    }

    // Werden die Baender dieses EQs in der Zeile gezeigt? ("Alle" = alle EQs)
    bool stageVisible (int stage) const
    {
        return stage >= 0 && stage < processor.getNumStages() && (viewStage < 0 || viewStage == stage);
    }

    float xAtFreq (float f) const
    {
        const auto area = spectrumArea().toFloat();
        return area.getX() + freqToX (juce::jlimit (minFreq, maxFreq, f), area.getWidth());
    }

    float freqAtX (float x) const
    {
        const auto area = spectrumArea().toFloat();
        const float rel = juce::jlimit (0.0f, 1.0f, (x - area.getX()) / juce::jmax (1.0f, area.getWidth()));
        return minFreq * std::pow (maxFreq / minFreq, rel);
    }

    float yAtGain (float db) const
    {
        const auto area = spectrumArea().toFloat();
        return juce::jmap (juce::jlimit (-eqRangeDb, eqRangeDb, db), -eqRangeDb, eqRangeDb, area.getBottom() - 2.0f, area.getY() + 2.0f);
    }

    // Griff eines Bands im Spektrum: Punkt (Node-Modus, Cuts auf der 0-dB-Linie) bzw. Mitte des
    // Bereichs (Range-Modus). withDynamics: momentane Gain-Aenderung der Dynamik dazu.
    std::optional<juce::Point<float>> handlePos (int stage, int slot, bool withDynamics, bool evenIfHidden = false) const
    {
        if ((hidden && ! evenIfHidden) || stage < 0 || stage >= processor.getNumStages() || slot < 0 || slot >= numSlots
            || ! processor.isBandUsed (stage, slot))
            return std::nullopt;

        const auto s = processor.getBandSettings (stage, slot);

        if (actsAsCut (processor, stage, slot))
        {
            if (! s.on)
                return std::nullopt;   // ausgeschaltete Cuts haben keinen Griff

            return juce::Point<float> (xAtFreq (s.freq), yAtGain (0.0f));
        }

        if (processor.isRangeMode (stage))
        {
            for (const auto& r : getRanges (stage))
            {
                if (r.slot != slot)
                    continue;

                const float x = 0.5f * (xAtFreq (r.lo) + xAtFreq (r.hi));
                float db = r.enabled ? s.gain : 0.0f;

                if (withDynamics && r.enabled)
                    db += processor.getDynamicGainDb (stage, slot);

                return juce::Point<float> (x, yAtGain (db));
            }

            return std::nullopt;
        }

        const float db = s.gain + (withDynamics ? processor.getDynamicGainDb (stage, slot) : 0.0f);
        return juce::Point<float> (xAtFreq (s.freq), yAtGain (db));
    }

    // Was liegt unter der Maus? Zuerst Punkte, dann Grenzen, dann Bereiche (wie im Haupt-Analyzer)
    Hit findHit (juce::Point<float> pos) const
    {
        const auto area = spectrumArea().toFloat();

        if (hidden || ! area.expanded (4.0f).contains (pos))
            return {};

        const int n = processor.getNumStages();
        Hit best;
        float bestDistance = nodeHitRadius;

        for (int k = 0; k < n; ++k)
        {
            if (! stageVisible (k))
                continue;

            for (int slot = 0; slot < numSlots; ++slot)
            {
                if (processor.isRangeMode (k) && ! isCutSlot (slot))
                    continue;

                if (const auto p = handlePos (k, slot, false))
                {
                    const float d = p->getDistanceFrom (pos);

                    if (d <= bestDistance)
                    {
                        bestDistance = d;
                        best = { k, slot, false };
                    }
                }
            }
        }

        if (best.slot >= 0)
            return best;

        for (int k = 0; k < n; ++k)
        {
            if (! stageVisible (k) || ! processor.isRangeMode (k))
                continue;

            const auto ranges = getRanges (k);

            for (const auto& r : ranges)
                if (! r.lowest && std::abs (pos.x - xAtFreq (r.lo)) <= edgeGrab)
                    return { k, r.slot, true };

            for (const auto& r : ranges)
            {
                if (pos.x < xAtFreq (r.lo) || pos.x >= xAtFreq (r.hi))
                    continue;

                if (const auto h = handlePos (k, r.slot, false); h.has_value() && std::abs (pos.y - h->y) <= rangeGrab)
                    return { k, r.slot, false };
            }
        }

        return {};
    }

    juce::Point<float> toHolder (const juce::MouseEvent& e) const
    {
        return e.getEventRelativeTo (&overview.rowHolder).position;
    }

    // Rechtsklick-Ziehen beendet: Ziel-Band reagiert ab jetzt auf den Pegel des Quell-Bands
    void finishLinkDrag (juce::Point<float> holderPos)
    {
        Row* targetRow = nullptr;
        int stage = 0, slot = 0;

        if (! findLinkTarget (overview, holderPos, targetRow, stage, slot))
            return;

        auto& target = targetRow->getProcessor();

        if (&target == &processor && stage == linkHit.stage && slot == linkHit.slot)
            return;   // auf sich selbst

        target.connectSidechain (stage, slot, { InstanceRegistry::get().getUid (processor), linkHit.stage, linkHit.slot });
        targetRow->selectBand (stage, slot);
        targetRow->updateEditorState();
        targetRow->repaint();
    }

    // Rechtsklick (ohne Ziehen) auf ein Band
    void showBandMenu (Hit hit)
    {
        const auto uid = InstanceRegistry::get().getUid (processor);
        const int stage = hit.stage, slot = hit.slot;
        const auto link = processor.getSidechainLink (stage, slot);

        juce::PopupMenu menu;
        menu.addSectionHeader (shortBandName (processor, stage, slot, true));
        menu.addItem ("Bearbeiten", [this, stage, slot] { selectBand (stage, slot); });

        if (link.has_value())
            menu.addItem ("Sidechain trennen (Quelle: " + linkSourceText (*link) + ")", [uid, stage, slot]
            {
                if (auto* t = InstanceRegistry::get().findByUid (uid))
                    t->setSidechainLink (stage, slot, std::nullopt);
            });

        menu.addSeparator();
        menu.addItem (juce::String::fromUTF8 ("Tipp: Rechtsklick halten und auf ein anderes Band ziehen = Sidechain (dieses Band ist die Quelle)"),
                      false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
    }

    void endDrag()
    {
        if (! dragging)
            return;

        if (dragFreq)
            if (auto* p = bandParam (processor, drag.stage, drag.slot, "freq"))
                p->endChangeGesture();

        if (dragGain)
            if (auto* p = bandParam (processor, drag.stage, drag.slot, "gain"))
                p->endChangeGesture();

        dragging = false;
        dragFreq = dragGain = false;
        drag = {};
    }

    // Sidechain-Quelle des ausgewaehlten Bands (nur normale Baender koennen Ziel sein)
    std::optional<EQAudioProcessor::SidechainLink> selectedLink() const
    {
        if (selStage < 0 || isCutSlot (selSlot))
            return std::nullopt;

        return processor.getSidechainLink (selStage, selSlot);
    }

    EQAudioProcessor* linkSource (const EQAudioProcessor::SidechainLink& link) const
    {
        auto* src = InstanceRegistry::get().findByUid (link.sourceUid);

        if (src == nullptr || link.sourceStage >= src->getNumStages() || ! src->isBandUsed (link.sourceStage, link.sourceBand))
            return nullptr;

        return src;
    }

    // Knopf "Frequenz der Quelle": Frequenz des Quell-Bands auf das ausgewaehlte Band kopieren
    void copySourceFreq()
    {
        const auto link = selectedLink();

        if (! link.has_value())
            return;

        if (auto* src = linkSource (*link))
        {
            const float f = src->getBandSettings (link->sourceStage, link->sourceBand).freq;

            if (auto* p = bandParam (processor, selStage, selSlot, "freq"))
            {
                p->beginChangeGesture();
                setParam (p, f);
                p->endChangeGesture();
            }
        }
    }

    // Sichtbarkeit/Beschriftung im Regler-Feld (Sidechain kann sich jederzeit aendern)
    void updateEditorState()
    {
        const bool showEditor = selStage >= 0 && ! hidden;
        const auto link = showEditor ? selectedLink() : std::nullopt;
        auto* src = link.has_value() ? linkSource (*link) : nullptr;

        copyFreqButton.setVisible (link.has_value());
        copyFreqButton.setEnabled (src != nullptr);

        if (src != nullptr)
        {
            const float f = src->getBandSettings (link->sourceStage, link->sourceBand).freq;
            copyFreqButton.setTooltip (juce::String::fromUTF8 ("Frequenz des Sidechain-Quell-Bands (")
                                       + shortBandName (*src, link->sourceStage, link->sourceBand, true) + ", " + formatFreq (f)
                                       + juce::String::fromUTF8 (") auf dieses Band \xc3\xbc" "bernehmen"));
        }

        // Q: bei Bereichen (Range-Modus) ohne Wirkung
        const bool rangeBand = showEditor && processor.isRangeMode (selStage) && ! isCutSlot (selSlot);
        qKnob.setEnabled (! rangeBand);
    }

    int editorTop() const { return numShownStages > 1 ? 126 : 104; }

    juce::Rectangle<int> editorBounds() const
    {
        return { 38, editorTop(), listWidth - 46, editorHeight };
    }

    void paintEditor (juce::Graphics& g) const
    {
        if (selStage < 0 || hidden)
            return;

        const auto panel = editorBounds();
        const auto c = stageColour (selStage);

        g.setColour (juce::Colours::black.withAlpha (0.3f));
        g.fillRoundedRectangle (panel.toFloat(), 5.0f);
        g.setColour (c.withAlpha (0.6f));
        g.drawRoundedRectangle (panel.toFloat().reduced (0.5f), 5.0f, 1.0f);

        auto inner = panel.reduced (4, 2);
        auto title = inner.removeFromTop (18);
        title.removeFromRight (22);

        static const juce::StringArray types { "Peak", "Low Shelf", "High Shelf", "Low Cut", "High Cut" };
        const auto s = processor.getBandSettings (selStage, selSlot);
        const bool rangeBand = processor.isRangeMode (selStage) && ! isCutSlot (selSlot);

        juce::String t;
        if (processor.getNumStages() > 1)
            t << stageName (selStage) << juce::String::fromUTF8 (" \xc2\xb7 ");
        t << slotName (selSlot);
        if (! isCutSlot (selSlot))
            t << juce::String::fromUTF8 (" \xc2\xb7 ") << (rangeBand ? juce::String ("Bereich") : types[s.type]);
        if (! rangeBand && ! actsAsCut (processor, selStage, selSlot))
            t << juce::String::fromUTF8 (" \xc2\xb7 ") << juce::String (s.gain, 1) << " dB";

        g.setColour (c);
        g.setFont (juce::FontOptions (12.5f, juce::Font::bold));
        g.drawFittedText (t, title.withTrimmedLeft (2), juce::Justification::centredLeft, 1);

        // Beschriftung ueber den Reglern
        auto labels = inner.removeFromTop (14);
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.setFont (juce::FontOptions (11.0f));
        g.drawText (rangeBand ? "Frequenz (ab)" : "Frequenz", labels.removeFromLeft (70), juce::Justification::centred);
        g.drawText (actsAsCut (processor, selStage, selSlot) ? "Reso" : "Q", labels.removeFromLeft (70), juce::Justification::centred);

        // Quelle der Sidechain unter dem Knopf
        if (const auto link = selectedLink())
        {
            auto area = inner.withTrimmedLeft (146).withTrimmedTop (28);
            juce::String info;

            if (auto* src = linkSource (*link))
                info << "Quelle: " << shortBandName (*src, link->sourceStage, link->sourceBand, true)
                     << "\n" << formatFreq (src->getBandSettings (link->sourceStage, link->sourceBand).freq)
                     << juce::String::fromUTF8 (" \xe2\x86\x92 ") << formatFreq (s.freq);
            else
                info << "Quelle nicht gefunden";

            g.setColour (sidechainColour.withAlpha (0.85f));
            g.setFont (juce::FontOptions (11.0f));
            g.drawFittedText (info, area, juce::Justification::topLeft, 3);
        }
    }

    // Griffe der Baender im Spektrum: Punkte, Bereiche (Range-Modus) und deren Grenzen
    void paintHandles (juce::Graphics& g) const
    {
        const auto area = spectrumArea().toFloat();
        const int n = processor.getNumStages();
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (spectrumArea().expanded (6));

        auto isActive = [this] (int k, int slot, bool edge)
        {
            return (dragging && drag.stage == k && drag.slot == slot && drag.edge == edge)
                || (hover.stage == k && hover.slot == slot && hover.edge == edge);
        };

        for (int k = 0; k < n; ++k)
        {
            if (! stageVisible (k))
                continue;

            const float stageAlpha = processor.isStageOn (k) ? 1.0f : 0.45f;

            if (processor.isRangeMode (k))
            {
                for (const auto& r : getRanges (k))
                {
                    const auto c = stageColour (k);   // alle Griffe in der Farbe ihres EQs
                    const bool sel = (k == selStage && r.slot == selSlot);
                    const float x0 = xAtFreq (r.lo), x1 = xAtFreq (r.hi);

                    // Grenze (verschiebbar, ausser beim untersten Bereich)
                    if (! r.lowest)
                    {
                        const bool act = isActive (k, r.slot, true);
                        g.setColour (stageColour (k).withAlpha ((act ? 0.9f : 0.3f) * stageAlpha));
                        g.drawLine (x0, area.getY() + 2.0f, x0, area.getBottom() - 2.0f, act ? 2.0f : 1.0f);
                    }

                    // Gain-Linie des Bereichs mit Griff in der Mitte
                    if (const auto h = handlePos (k, r.slot, false))
                    {
                        const bool act = sel || isActive (k, r.slot, false);
                        g.setColour (c.withAlpha ((r.enabled ? (act ? 0.8f : 0.45f) : 0.2f) * stageAlpha));
                        g.drawLine (x0 + 3.0f, h->y, x1 - 3.0f, h->y, act ? 2.0f : 1.2f);

                        const auto pill = juce::Rectangle<float> (act ? 22.0f : 18.0f, act ? 9.0f : 7.0f).withCentre (*h);
                        g.setColour (c.withAlpha ((r.enabled ? 0.95f : 0.35f) * stageAlpha));
                        g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);

                        if (sel)
                        {
                            g.setColour (juce::Colours::white);
                            g.drawRoundedRectangle (pill.expanded (2.0f), pill.getHeight() * 0.5f + 2.0f, 1.5f);
                        }
                    }
                }
            }

            for (int slot = 0; slot < numSlots; ++slot)
            {
                if (processor.isRangeMode (k) && ! isCutSlot (slot))
                    continue;

                const auto p = handlePos (k, slot, false);

                if (! p.has_value())
                    continue;

                const auto s = processor.getBandSettings (k, slot);
                const auto c = stageColour (k);
                const bool sel = (k == selStage && slot == selSlot);
                const bool act = isActive (k, slot, false);
                const float r = sel ? 6.5f : (act ? 5.5f : 4.5f);

                g.setColour (c.withAlpha ((s.on ? 0.95f : 0.3f) * stageAlpha));
                g.fillEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (*p));

                if (sel || act)
                {
                    g.setColour (juce::Colours::white.withAlpha (sel ? 1.0f : 0.6f));
                    g.drawEllipse (juce::Rectangle<float> (2.0f * r + 4.0f, 2.0f * r + 4.0f).withCentre (*p), 1.5f);
                }
            }
        }

        // Name des ausgewaehlten Bands ueber dem Griff
        if (selStage >= 0)
        {
            if (const auto p = handlePos (selStage, selSlot, false))
            {
                const auto s = processor.getBandSettings (selStage, selSlot);
                const auto text = slotName (selSlot) + "  " + formatFreq (s.freq);
                auto box = juce::Rectangle<float> (92.0f, 16.0f).withCentre (p->translated (0.0f, p->y < area.getY() + 26.0f ? 18.0f : -18.0f));
                box = box.constrainedWithin (area);

                g.setColour (juce::Colours::black.withAlpha (0.6f));
                g.fillRoundedRectangle (box, 3.0f);
                g.setColour (stageColour (selStage));
                g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
                g.drawText (text, box, juce::Justification::centred);
            }
        }
    }

    // Liste der Sidechains oben links im Spektrum: als Ziel (reagiert auf ...) und als Quelle
    void paintSidechainInfo (juce::Graphics& g) const
    {
        juce::StringArray lines;
        std::vector<bool> problem;

        for (int k = 0; k < processor.getNumStages(); ++k)
        {
            for (int b = 0; b < maxBands; ++b)
            {
                const auto link = processor.getSidechainLink (k, b);

                if (! link.has_value() || ! processor.isBandUsed (k, b))
                    continue;

                const auto s = processor.getBandSettings (k, b);
                juce::String line = shortBandName (processor, k, b, false)
                                  + juce::String::fromUTF8 (" \xe2\x97\x80 ") + linkSourceText (*link);
                const bool resolved = processor.isSidechainResolved (k, b);

                if (! hasDynamics (s))
                    line << "   (Range = 0, ohne Wirkung)";
                else if (resolved)
                    line << "   " << juce::String (processor.getDynamicGainDb (k, b), 1) << " dB";

                lines.add (line);
                problem.push_back (! resolved || ! hasDynamics (s));
            }
        }

        // Als Quelle: welche Baender anderer Instanzen auf diese hoeren
        auto& registry = InstanceRegistry::get();
        const auto uid = registry.getUid (processor);

        for (auto* p : registry.getInstances())
        {
            for (int k = 0; k < p->getNumStages(); ++k)
            {
                for (int b = 0; b < maxBands; ++b)
                {
                    const auto link = p->getSidechainLink (k, b);

                    if (! link.has_value() || link->sourceUid != uid || ! p->isBandUsed (k, b))
                        continue;

                    lines.add (shortBandName (processor, link->sourceStage, link->sourceBand, false)
                               + juce::String::fromUTF8 (" \xe2\x96\xb6 ") + shortBandName (*p, k, b, p != &processor));
                    problem.push_back (! processor.isBandUsed (link->sourceStage, link->sourceBand));
                }
            }
        }

        if (lines.isEmpty())
            return;

        const auto area = spectrumArea().reduced (6, 4);
        const int lineH = 15;
        const int maxLines = juce::jmax (1, area.getHeight() / lineH - 1);
        auto box = juce::Rectangle<int> (area.getX(), area.getY(), 300, lineH * juce::jmin (maxLines, lines.size()) + 6);

        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillRoundedRectangle (box.toFloat(), 4.0f);
        g.setFont (juce::FontOptions (11.5f));

        for (int i = 0; i < lines.size() && i < maxLines; ++i)
        {
            g.setColour (problem[(size_t) i] ? juce::Colours::white.withAlpha (0.45f) : sidechainColour);
            g.drawText ("SC  " + lines[i], box.getX() + 6, box.getY() + 3 + i * lineH, box.getWidth() - 10, lineH,
                        juce::Justification::centredLeft, true);
        }
    }

    SpectrumTap& currentTap() { return viewStage < 0 ? processor.getCompareTap() : processor.getStageTap (viewStage); }

    // Knopf i: 0 = "Alle", 1.. = EQ 1..
    juce::Rectangle<int> chipBounds (int i) const
    {
        if (hidden || numShownStages < 2)
            return {};

        const int w = i == 0 ? 40 : 46;
        const int x = 42 + (i == 0 ? 0 : 44 + (i - 1) * 50);
        return { x, 100, w, 20 };
    }

    juce::Rectangle<int> spectrumArea() const
    {
        return getLocalBounds().withTrimmedLeft (listWidth).withTrimmedRight (10).reduced (0, 6);
    }

    void updateSpectrum (juce::dsp::FFT& fft, SpectrumTap& tap, juce::uint32& lastW,
                         std::array<float, (size_t) numPoints>& dest)
    {
        const auto written = tap.getSamplesWritten();
        const bool gotNew = written != lastW;
        lastW = written;

        if (! gotNew)
        {
            // Kein Audio (DAW gestoppt): Spektrum langsam abklingen lassen
            for (auto& v : dest)
                v = juce::jmax (specMinDb, v - 1.5f);
            return;
        }

        tap.read (samples);

        std::fill (fftData.begin(), fftData.end(), 0.0f);
        for (int i = 0; i < SpectrumTap::size; ++i)
        {
            // Hann-Fenster
            const float w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (SpectrumTap::size - 1));
            fftData[(size_t) i] = samples[(size_t) i] * w;
        }

        fft.performFrequencyOnlyForwardTransform (fftData.data());

        const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 44100.0;
        const int numBins = SpectrumTap::size / 2;
        const float scale = 4.0f / (float) SpectrumTap::size;   // Sinus mit Amplitude 1 = 0 dBFS

        for (int i = 0; i < numPoints; ++i)
        {
            // Bereich der FFT-Bins, die zu diesem Bildpunkt gehoeren (Maximum)
            const float f0 = pointFreq ((float) i - 0.5f), f1 = pointFreq ((float) i + 0.5f);
            int b0 = juce::jlimit (1, numBins - 1, (int) std::floor (f0 / sr * SpectrumTap::size));
            int b1 = juce::jlimit (b0, numBins - 1, (int) std::ceil (f1 / sr * SpectrumTap::size));

            float m = 0.0f;
            for (int b = b0; b <= b1; ++b)
                m = juce::jmax (m, fftData[(size_t) b]);

            const float db = juce::jlimit (specMinDb, specMaxDb + 12.0f, juce::Decibels::gainToDecibels (m * scale, specMinDb));
            auto& s = dest[(size_t) i];
            s += (db - s) * (db > s ? 0.5f : 0.15f);   // schneller Anstieg, langsamer Abfall
        }
    }

    void updateEqCurve()
    {
        const double sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 44100.0;
        const int n = processor.getNumStages();

        // Kurve jedes EQs einzeln, die Gesamtkurve ist die Summe aller eingeschalteten EQs
        for (auto& c : stageDb)
            c.fill (0.0f);

        for (int k = 0; k < n; ++k)
        {
            // Kurve mit der momentanen LFO-Modulation (wie im Haupt-Analyzer)
            std::array<BandSettings, numSlots> settings;
            processor.getModulatedStageSettings (k, settings);

            std::array<float, numSlots> dyn {};
            std::array<bool, numSlots> active {};

            for (int b = 0; b < numSlots; ++b)
            {
                const auto& s = settings[(size_t) b];
                active[(size_t) b] = s.on;

                if (s.on && hasDynamics (s) && ! s.spectral)
                    dyn[(size_t) b] = processor.getDynamicGainDb (k, b);
            }

            std::array<BandStages, numSlots> stages;
            computeStageFilters (settings, dyn, sr, stages);

            for (int i = 0; i < numPoints; ++i)
            {
                const double f = pointFreq ((float) i);
                double mag = 1.0;

                for (int b = 0; b < numSlots; ++b)
                    if (active[(size_t) b])
                        mag *= stages[(size_t) b].getMagnitudeForFrequency (f, sr);

                // Spectral-Modus: Gain-Aenderung genau bei dieser Frequenz dazu
                stageDb[(size_t) k][(size_t) i] = (float) juce::Decibels::gainToDecibels (mag, -100.0)
                                                  + processor.getSpectralGainDb (k, f);
            }
        }

        for (int i = 0; i < numPoints; ++i)
        {
            if (viewStage >= 0)
            {
                eqDb[(size_t) i] = stageDb[(size_t) viewStage][(size_t) i];
                continue;
            }

            float sum = 0.0f;

            for (int k = 0; k < n; ++k)
                if (processor.isStageOn (k))
                    sum += stageDb[(size_t) k][(size_t) i];

            eqDb[(size_t) i] = sum;
        }
    }

    static float pointFreq (float index)
    {
        return minFreq * std::pow (maxFreq / minFreq, index / (float) (numPoints - 1));
    }

    void paintSpectrum (juce::Graphics& g, juce::Colour accent) const
    {
        const auto area = spectrumArea().toFloat();

        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (area, 4.0f);

        // Raster: gleiche Frequenzen wie in der Kopfzeile
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        {
            const float x = area.getX() + freqToX (f, area.getWidth());
            g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
        }

        const float zeroY = area.getCentreY();
        g.drawHorizontalLine ((int) zeroY, area.getX(), area.getRight());

        auto xAt = [&] (int i) { return area.getX() + area.getWidth() * (float) i / (float) (numPoints - 1); };

        // Spektrum (gefuellt)
        juce::Path spec;
        spec.startNewSubPath (area.getX(), area.getBottom());

        for (int i = 0; i < numPoints; ++i)
        {
            const float db = juce::jlimit (specMinDb, specMaxDb, spectrumDb[(size_t) i]);
            spec.lineTo (xAt (i), juce::jmap (db, specMinDb, specMaxDb, area.getBottom(), area.getY()));
        }

        spec.lineTo (area.getRight(), area.getBottom());
        spec.closeSubPath();

        g.setColour (accent.withAlpha (0.28f));
        g.fillPath (spec);
        g.setColour (accent.withAlpha (0.7f));
        g.strokePath (spec, juce::PathStrokeType (1.0f));

        // EQ-Kurve (+-24 dB um die Mittellinie)
        auto curvePath = [&] (const std::array<float, (size_t) numPoints>& values)
        {
            juce::Path eq;

            for (int i = 0; i < numPoints; ++i)
            {
                const float db = juce::jlimit (-eqRangeDb, eqRangeDb, values[(size_t) i]);
                const float y = juce::jmap (db, -eqRangeDb, eqRangeDb, area.getBottom() - 2.0f, area.getY() + 2.0f);

                if (i == 0) eq.startNewSubPath (xAt (i), y);
                else        eq.lineTo (xAt (i), y);
            }

            return eq;
        };

        // Bei "Alle" mit mehreren EQs: jeder EQ duenn in seiner Farbe, weiss = Summe
        if (viewStage < 0 && numShownStages > 1)
        {
            for (int k = 0; k < numShownStages; ++k)
            {
                const bool on = processor.isStageOn (k);
                g.setColour (stageColour (k).withAlpha (on ? 0.75f : 0.25f));
                g.strokePath (curvePath (stageDb[(size_t) k]), juce::PathStrokeType (1.2f));
            }
        }

        g.setColour (juce::Colours::white.withAlpha (viewStage >= 0 && ! processor.isStageOn (viewStage) ? 0.35f : 0.9f));
        g.strokePath (curvePath (eqDb), juce::PathStrokeType (1.8f));
    }

    InstanceOverview& overview;
    EQAudioProcessor& processor;
    const bool own;

    juce::String name;
    std::optional<juce::Colour> trackColour;
    bool hidden = false;

    juce::ToggleButton visibleToggle;
    juce::TextButton upButton { juce::String::fromUTF8 ("\xe2\x96\xb2") };
    juce::TextButton downButton { juce::String::fromUTF8 ("\xe2\x96\xbc") };
    juce::TextButton openButton { juce::String::fromUTF8 ("\xc3\x96" "ffnen") };
    juce::TextButton sidechainButton { "Sidechain" };

    std::array<float, (size_t) SpectrumTap::size> samples {};
    std::array<float, (size_t) SpectrumTap::size * 2> fftData {};
    std::array<float, (size_t) numPoints> spectrumDb {};
    std::array<float, (size_t) numPoints> outputDb {};   // Ausgang des Plugins (Master-RTA)
    juce::uint32 lastWrittenOutput = 0;
    std::array<float, (size_t) numPoints> eqDb {};
    std::array<std::array<float, (size_t) numPoints>, maxEqStages> stageDb {};
    juce::uint32 lastWritten = 0;
    int viewStage = -1;        // -1 = alle EQs zusammen
    int numShownStages = 1;

    // Bearbeiten im Vergleich
    int selStage = -1, selSlot = -1;          // ausgewaehltes Band (Regler-Feld)
    juce::Slider freqKnob, qKnob;
    std::unique_ptr<juce::SliderParameterAttachment> freqAtt, qAtt;
    juce::TextButton copyFreqButton { juce::String::fromUTF8 ("\xe2\x97\x80 Freq. der Quelle") };
    juce::TextButton closeEditButton { juce::String::fromUTF8 ("\xc3\x97") };

    Hit hover, drag, linkHit;
    bool dragging = false, dragFreq = false, dragGain = false;
    bool linkDragging = false;
    juce::Point<float> dragOffset;
    float edgeLimitLo = minFreq, edgeLimitHi = maxFreq;
};

//==============================================================================
// Linien von der Quelle (Band einer Instanz) zum Ziel (Band einer anderen Instanz),
// ueber den Zeilen gezeichnet
class InstanceOverview::LinkLayer : public juce::Component
{
public:
    explicit LinkLayer (InstanceOverview& o) : overview (o)
    {
        setInterceptsMouseClicks (false, false);
    }

    void paint (juce::Graphics& g) override
    {
        auto& registry = InstanceRegistry::get();

        auto findRow = [this] (const EQAudioProcessor* p) -> Row*
        {
            for (auto& r : overview.rows)
                if (&r->getProcessor() == p)
                    return r.get();
            return nullptr;
        };

        for (auto& targetRow : overview.rows)
        {
            auto& target = targetRow->getProcessor();

            for (int k = 0; k < target.getNumStages(); ++k)
            {
                for (int b = 0; b < maxBands; ++b)
                {
                    const auto link = target.getSidechainLink (k, b);

                    if (! link.has_value())
                        continue;

                    auto* sourceRow = findRow (registry.findByUid (link->sourceUid));

                    if (sourceRow == nullptr)
                        continue;

                    // Linie nur, wenn mindestens einer der beiden beteiligten EQs angezeigt wird
                    // (Zeile eingeblendet und der EQ ausgewaehlt bzw. "Alle"). Ist nur einer zu sehen,
                    // fuehrt die Linie blass zur Stelle des anderen Bands (hohler, gestrichelter Ring).
                    const bool shownS = sourceRow->isBandShown (link->sourceStage);
                    const bool shownT = targetRow->isBandShown (k);

                    if (! shownS && ! shownT)
                        continue;

                    const auto ps = sourceRow->linkPoint (link->sourceStage, link->sourceBand);
                    const auto pt = targetRow->linkPoint (k, b);

                    if (! ps.has_value() || ! pt.has_value())
                        continue;

                    const auto a = *ps + sourceRow->getPosition().toFloat();
                    const auto t = *pt + targetRow->getPosition().toFloat();
                    const bool active = std::abs (target.getDynamicGainDb (k, b)) > 0.1f;
                    const bool partial = ! (shownS && shownT);
                    const float fade = partial ? 0.45f : 1.0f;

                    // Bogen nach rechts, damit er sich von der Kurve abhebt
                    juce::Path path;
                    path.startNewSubPath (a);
                    const float bulge = juce::jlimit (30.0f, 120.0f, std::abs (t.y - a.y) * 0.3f);
                    path.cubicTo (a.translated (bulge, (t.y - a.y) * 0.25f), t.translated (bulge, (a.y - t.y) * 0.25f), t);

                    drawFlowPath (g, path, sidechainColour, active, fade);

                    // Quelle: Ring, Ziel: Ring (heller, wenn die Dynamik gerade arbeitet).
                    // Nicht angezeigtes Ende: gestrichelter Ring
                    auto ring = [&] (juce::Point<float> c, float d, bool shown)
                    {
                        g.setColour (sidechainColour.withAlpha ((active ? 0.95f : 0.6f) * (shown ? 1.0f : 0.6f)));
                        const auto r = juce::Rectangle<float> (d, d).withCentre (c);

                        if (shown)
                        {
                            g.drawEllipse (r, 2.0f);
                            return;
                        }

                        juce::Path circle, dashed;
                        circle.addEllipse (r);
                        const float dashes[] = { 2.5f, 2.5f };
                        juce::PathStrokeType (1.5f).createDashedStroke (dashed, circle, dashes, 2);
                        g.fillPath (dashed);
                    };

                    ring (a, 13.0f, shownS);
                    ring (t, active ? 15.0f : 13.0f, shownT);
                }
            }
        }

        // Rechtsklick-Ziehen: Linie von der Quelle zur Maus, moegliches Ziel markiert
        const auto& ld = overview.linkDrag;

        if (ld.active)
        {
            if (auto* sourceRow = findRow (ld.source))
            {
                if (const auto ps = sourceRow->bandPoint (ld.stage, ld.slot))
                {
                    const auto a = *ps + sourceRow->getPosition().toFloat();
                    auto t = ld.to;

                    Row* targetRow = nullptr;
                    int stage = 0, slot = 0;
                    const bool valid = Row::findLinkTarget (overview, ld.to, targetRow, stage, slot)
                                       && ! (targetRow == sourceRow && stage == ld.stage && slot == ld.slot);

                    if (valid)
                        if (const auto pt = targetRow->bandPoint (stage, slot))
                            t = *pt + targetRow->getPosition().toFloat();

                    juce::Path path;
                    path.startNewSubPath (a);
                    path.lineTo (t);
                    drawFlowPath (g, path, sidechainColour, true);

                    g.setColour (sidechainColour);
                    g.drawEllipse (juce::Rectangle<float> (13.0f, 13.0f).withCentre (a), 2.0f);

                    if (valid)
                    {
                        g.fillEllipse (juce::Rectangle<float> (10.0f, 10.0f).withCentre (t));
                        g.drawEllipse (juce::Rectangle<float> (20.0f, 20.0f).withCentre (t), 1.5f);

                        const auto text = juce::String::fromUTF8 ("Sidechain: ") + shortBandName (*ld.source, ld.stage, ld.slot, true)
                                        + juce::String::fromUTF8 (" \xe2\x96\xb6 ") + shortBandName (targetRow->getProcessor(), stage, slot, true);
                        auto box = juce::Rectangle<float> (260.0f, 18.0f).withPosition (t.translated (14.0f, -26.0f));
                        box = box.constrainedWithin (getLocalBounds().toFloat());
                        g.setColour (juce::Colours::black.withAlpha (0.75f));
                        g.fillRoundedRectangle (box, 3.0f);
                        g.setColour (sidechainColour);
                        g.setFont (juce::FontOptions (11.5f, juce::Font::bold));
                        g.drawText (text, box.reduced (6.0f, 0.0f), juce::Justification::centredLeft, true);
                    }
                }
            }
        }
    }

private:
    InstanceOverview& overview;
};

//==============================================================================
// Kleiner Master-RTA ueber den Zeilen: Summe der Spektren aller eingeblendeten Instanzen
// (Ausgang jeder Instanz, Leistungen addiert), duenn darueber jede Instanz in ihrer Farbe.
// Nur Anzeige, keine Bedienung. Gleiche Frequenzachse wie die Zeilen.
class InstanceOverview::MasterRta : public juce::Component
{
public:
    explicit MasterRta (InstanceOverview& o) : overview (o)
    {
        setInterceptsMouseClicks (false, false);
    }

    juce::Rectangle<float> spectrumArea() const
    {
        const int w = getWidth() - overview.viewport.getScrollBarThickness();
        return getLocalBounds().withRight (w).withTrimmedLeft (listWidth).withTrimmedRight (10).reduced (0, 3).toFloat();
    }

    void paint (juce::Graphics& g) override
    {
        constexpr float topDb = 6.0f;   // Summe kann ueber 0 dBFS liegen
        const auto area = spectrumArea();

        // Beschriftung links
        std::vector<const Row*> shown;
        for (auto& r : overview.rows)
            if (! r->isHiddenRow())
                shown.push_back (r.get());

        g.setColour (juce::Colours::white.withAlpha (0.04f));
        g.fillRoundedRectangle (getLocalBounds().toFloat().withRight (area.getRight() + 8.0f).reduced (2.0f, 1.0f), 5.0f);

        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText ("Master", 42, 6, listWidth - 50, 20, juce::Justification::centredLeft);
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.setFont (juce::FontOptions (12.0f));
        g.drawFittedText (juce::String::fromUTF8 ("Summe aller eingeblendeten Instanzen (")
                              + juce::String ((int) shown.size()) + juce::String::fromUTF8 (")\nnur Anzeige \xc2\xb7 farbig = einzelne Instanzen"),
                          juce::Rectangle<int> (42, 28, listWidth - 50, 34), juce::Justification::topLeft, 2);

        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (area, 4.0f);

        // Raster: Frequenzen wie in den Zeilen, dazu 0 / -30 / -60 dBFS
        auto yAt = [&] (float db) { return juce::jmap (juce::jlimit (specMinDb, topDb, db), specMinDb, topDb, area.getBottom(), area.getY()); };
        auto xAt = [&] (int i) { return area.getX() + area.getWidth() * (float) i / (float) (numPoints - 1); };

        g.setColour (juce::Colours::white.withAlpha (0.08f));
        for (float f : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
            g.drawVerticalLine ((int) (area.getX() + freqToX (f, area.getWidth())), area.getY(), area.getBottom());

        g.setFont (juce::FontOptions (10.0f));
        for (float db : { 0.0f, -30.0f, -60.0f })
        {
            g.setColour (juce::Colours::white.withAlpha (0.08f));
            g.drawHorizontalLine ((int) yAt (db), area.getX(), area.getRight());
            g.setColour (juce::Colours::white.withAlpha (0.35f));
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (area.getX() + 3.0f, yAt (db) + 1.0f, 30.0f, 10.0f),
                        juce::Justification::centredLeft);
        }

        if (shown.empty())
            return;

        g.saveState();
        g.reduceClipRegion (area.toNearestInt());

        auto pathOf = [&] (auto&& dbAt, bool closed)
        {
            juce::Path p;

            if (closed)
                p.startNewSubPath (area.getX(), area.getBottom());

            for (int i = 0; i < numPoints; ++i)
            {
                const auto pt = juce::Point<float> (xAt (i), yAt (dbAt (i)));
                if (i == 0 && ! closed) p.startNewSubPath (pt);
                else                    p.lineTo (pt);
            }

            if (closed)
            {
                p.lineTo (area.getRight(), area.getBottom());
                p.closeSubPath();
            }

            return p;
        };

        // Summe: Leistungen addieren (unkorrelierte Signale)
        auto sumDb = [&] (int i)
        {
            double power = 0.0;
            for (auto* r : shown)
                power += std::pow (10.0, r->getOutputSpectrum()[(size_t) i] / 10.0);
            return (float) (10.0 * std::log10 (juce::jmax (power, 1.0e-12)));
        };

        const auto sum = pathOf (sumDb, true);
        g.setColour (juce::Colours::white.withAlpha (0.16f));
        g.fillPath (sum);
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.strokePath (sum, juce::PathStrokeType (1.3f));

        // Einzelne Instanzen duenn in ihrer Farbe (bei nur einer Instanz waere das dieselbe Linie)
        if (shown.size() > 1)
        {
            for (auto* r : shown)
            {
                const auto& spec = r->getOutputSpectrum();
                g.setColour (r->getAccent().withAlpha (0.6f));
                g.strokePath (pathOf ([&] (int i) { return spec[(size_t) i]; }, false), juce::PathStrokeType (1.0f));
            }
        }

        g.restoreState();
    }

private:
    InstanceOverview& overview;
};

//==============================================================================
InstanceOverview::InstanceOverview (EQAudioProcessor& ownProcessor)
    : own (ownProcessor)
{
    sortButton.setTooltip ("Liste alphabetisch ordnen (danach mit den Pfeilen frei verschieben)");
    sortButton.onClick = [] { InstanceRegistry::get().sortByName(); };
    addAndMakeVisible (sortButton);

    showAllButton.onClick = []
    {
        auto& registry = InstanceRegistry::get();
        for (auto* p : registry.getInstances())
            registry.setHidden (*p, false);
    };
    addAndMakeVisible (showAllButton);

    masterToggle.setTooltip (juce::String::fromUTF8 ("Kleinen Master-RTA (Summe aller eingeblendeten Instanzen) zeigen"));
    masterToggle.setToggleState (true, juce::dontSendNotification);
    masterToggle.onClick = [this] { resized(); repaint(); };
    addAndMakeVisible (masterToggle);

    masterRta = std::make_unique<MasterRta> (*this);
    addAndMakeVisible (*masterRta);

    linkLayer = std::make_unique<LinkLayer> (*this);
    rowHolder.addAndMakeVisible (*linkLayer);

    viewport.setViewedComponent (&rowHolder, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    InstanceRegistry::get().addChangeListener (this);
    InstanceRegistry::get().addListener (this);
}

InstanceOverview::~InstanceOverview()
{
    InstanceRegistry::get().removeListener (this);
    InstanceRegistry::get().removeChangeListener (this);
    rows.clear();
    linkLayer.reset();
    masterRta.reset();
}

void InstanceOverview::visibilityChanged()
{
    // Nur arbeiten (und den Instanzen Spektrumdaten abverlangen), solange die Uebersicht sichtbar ist
    if (isVisible())
    {
        rebuildRows();
        startTimerHz (30);
    }
    else
    {
        stopTimer();
        rows.clear();
    }
}

void InstanceOverview::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (isVisible())
        rebuildRows();
}

void InstanceOverview::instanceAboutToBeRemoved (EQAudioProcessor& p)
{
    // Zeile sofort entfernen, solange die Instanz noch existiert
    if (isVisible())
        rebuildRows (&p);
}

void InstanceOverview::rebuildRows (const EQAudioProcessor* excluded)
{
    // Bestehende Zeilen wiederverwenden (behaelt die geglaetteten Spektren), Reihenfolge neu
    std::vector<std::unique_ptr<Row>> newRows;

    for (auto* p : InstanceRegistry::get().getInstances())
    {
        if (p == excluded)
            continue;

        auto it = std::find_if (rows.begin(), rows.end(), [p] (const auto& r) { return r != nullptr && &r->getProcessor() == p; });

        if (it != rows.end())
            newRows.push_back (std::move (*it));
        else
            newRows.push_back (std::make_unique<Row> (*this, *p, p == &own));

        newRows.back()->refresh();
        rowHolder.addAndMakeVisible (*newRows.back());
    }

    rows = std::move (newRows);   // uebrige (entfernte) Zeilen werden hier geloescht

    // Aus-/Einblenden aendert die Hoehe der Zeilen
    layoutRows();
    repaint();
}

void InstanceOverview::repaintLinks()
{
    if (linkLayer != nullptr)
        linkLayer->repaint();
}

void InstanceOverview::timerCallback()
{
    for (auto& r : rows)
        r->update (fft);

    linkLayer->repaint();

    if (masterRta->isVisible())
        masterRta->repaint();
}

void InstanceOverview::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto buttons = area.removeFromTop (28);

    sortButton.setBounds (buttons.removeFromLeft (150));
    buttons.removeFromLeft (8);
    showAllButton.setBounds (buttons.removeFromLeft (120));
    buttons.removeFromLeft (8);
    masterToggle.setBounds (buttons.removeFromLeft (100));

    // Hinweise rechts neben den Knoepfen
    hintArea = buttons.withTrimmedLeft (12);

    // Master-RTA zwischen Knoepfen und Zeilen (gleiche Breite wie die Zeilen)
    const bool showMaster = masterToggle.getToggleState() && area.getHeight() > 260;
    masterRta->setVisible (showMaster);

    if (showMaster)
    {
        area.removeFromTop (4);
        masterRta->setBounds (area.removeFromTop (masterHeight));
    }

    area.removeFromTop (headerHeight - 28);
    viewport.setBounds (area);
    layoutRows();
}

void InstanceOverview::layoutRows()
{
    const int width = viewport.getWidth() - viewport.getScrollBarThickness();
    const int available = viewport.getHeight();

    int numVisible = 0, numHidden = 0;
    for (auto& r : rows)
        (r->isHiddenRow() ? numHidden : numVisible)++;

    // Sichtbare Zeilen teilen sich den Platz (mindestens 130, hoechstens 260 Pixel hoch)
    const int rest = available - numHidden * hiddenRowHeight;
    const int visibleHeight = numVisible > 0 ? juce::jlimit (130, 260, rest / numVisible) : 0;

    int y = 0;
    for (auto& r : rows)
    {
        // Zeilen mit Regler-Feld brauchen etwas mehr Platz
        const int h = r->isHiddenRow() ? hiddenRowHeight : juce::jmax (visibleHeight, r->getMinHeight());
        r->setBounds (0, y, width, h);
        y += h;
    }

    rowHolder.setSize (width, juce::jmax (y, 1));
    linkLayer->setBounds (rowHolder.getLocalBounds());
    linkLayer->toFront (false);
}

void InstanceOverview::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    // Frequenzbeschriftung ueber den Spektren (gleiche Achse fuer alle Zeilen)
    const auto vp = viewport.getBounds();
    const float x0 = (float) (vp.getX() + listWidth);
    const float w  = (float) (vp.getWidth() - viewport.getScrollBarThickness() - listWidth - 10);

    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.setFont (juce::FontOptions (11.0f));

    const std::pair<float, const char*> labels[] = { { 50.0f, "50" }, { 100.0f, "100" }, { 200.0f, "200" }, { 500.0f, "500" },
                                                     { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" } };
    for (auto& [f, text] : labels)
    {
        const float x = x0 + freqToX (f, w);
        g.drawText (text, juce::Rectangle<float> (x - 20.0f, (float) vp.getY() - 18.0f, 40.0f, 16.0f), juce::Justification::centred);
    }

    g.drawText ("Instanz", juce::Rectangle<int> (vp.getX() + 10, vp.getY() - 18, 200, 16), juce::Justification::centredLeft);
    auto hints = hintArea;
    g.drawFittedText (juce::String::fromUTF8 ("Spektrum nach dem EQ  \xc2\xb7  wei\xc3\x9f" "e Linie = EQ-Kurve (\xc2\xb1" "24 dB)  \xc2\xb7  Kurven und Punkte in der Farbe ihres EQs  \xc2\xb7  orange = Sidechain (Pfeile: Quelle \xe2\x86\x92 Ziel)"),
                      hints.removeFromTop (14), juce::Justification::centredRight, 1, 0.8f);
    g.drawFittedText (juce::String::fromUTF8 ("Band anklicken = Regler  \xc2\xb7  ziehen = bearbeiten  \xc2\xb7  Rechtsklick ziehen = Sidechain"),
                      hints, juce::Justification::centredRight, 1, 0.8f);
}
