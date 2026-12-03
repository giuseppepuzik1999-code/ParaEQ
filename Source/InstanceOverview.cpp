#include "InstanceOverview.h"
#include "StageTabs.h"

namespace
{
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

        currentTap().addReader();
        spectrumDb.fill (specMinDb);
        eqDb.fill (0.0f);
        for (auto& c : stageDb)
            c.fill (0.0f);
        numShownStages = processor.getNumStages();
        refresh();
    }

    ~Row() override
    {
        currentTap().removeReader();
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

    void refresh()
    {
        auto& registry = InstanceRegistry::get();
        name = registry.getDisplayName (processor);
        trackColour = registry.getTrackColour (processor);
        hidden = registry.isHidden (processor);
        visibleToggle.setToggleState (! hidden, juce::dontSendNotification);
        repaint();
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

            repaint();
        }

        updateSpectrum (fft);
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

    void mouseDoubleClick (const juce::MouseEvent&) override { open(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = 0; i <= numShownStages; ++i)
            if (chipBounds (i).contains (e.getPosition()))
                setViewStage (i - 1);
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

        paintSpectrum (g, accent);
        paintSidechainInfo (g);
    }

    // Punkt eines Bands im Spektrum (Zeilen-Koordinaten): Frequenz und momentaner Gain
    std::optional<juce::Point<float>> bandPoint (int stage, int band) const
    {
        if (hidden || stage >= processor.getNumStages() || ! processor.isBandUsed (stage, band))
            return std::nullopt;

        const auto area = spectrumArea().toFloat();
        const auto s = processor.getBandSettings (stage, band);
        const float db = juce::jlimit (-eqRangeDb, eqRangeDb, s.gain + processor.getDynamicGainDb (stage, band));
        const float x = area.getX() + freqToX (juce::jlimit (minFreq, maxFreq, s.freq), area.getWidth());
        return juce::Point<float> (x, juce::jmap (db, -eqRangeDb, eqRangeDb, area.getBottom() - 2.0f, area.getY() + 2.0f));
    }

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

    void updateSpectrum (juce::dsp::FFT& fft)
    {
        auto& tap = currentTap();
        const auto written = tap.getSamplesWritten();
        const bool gotNew = written != lastWritten;
        lastWritten = written;

        if (! gotNew)
        {
            // Kein Audio (DAW gestoppt): Spektrum langsam abklingen lassen
            for (auto& v : spectrumDb)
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
            auto& s = spectrumDb[(size_t) i];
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
            std::array<BandSettings, numSlots> settings;
            processor.getStageSettings (k, settings);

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
    std::array<float, (size_t) numPoints> eqDb {};
    std::array<std::array<float, (size_t) numPoints>, maxEqStages> stageDb {};
    juce::uint32 lastWritten = 0;
    int viewStage = -1;        // -1 = alle EQs zusammen
    int numShownStages = 1;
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
                    const auto pt = targetRow->bandPoint (k, b);

                    if (sourceRow == nullptr || ! pt.has_value())
                        continue;

                    const auto ps = sourceRow->bandPoint (link->sourceStage, link->sourceBand);

                    if (! ps.has_value())
                        continue;

                    const auto a = *ps + sourceRow->getPosition().toFloat();
                    const auto t = *pt + targetRow->getPosition().toFloat();
                    const bool active = std::abs (target.getDynamicGainDb (k, b)) > 0.1f;

                    // Bogen nach rechts, damit er sich von der Kurve abhebt
                    juce::Path path;
                    path.startNewSubPath (a);
                    const float bulge = juce::jlimit (30.0f, 120.0f, std::abs (t.y - a.y) * 0.3f);
                    path.cubicTo (a.translated (bulge, (t.y - a.y) * 0.25f), t.translated (bulge, (a.y - t.y) * 0.25f), t);

                    g.setColour (sidechainColour.withAlpha (active ? 0.95f : 0.55f));
                    juce::Path dashed;
                    const float dashes[] = { 6.0f, 4.0f };
                    juce::PathStrokeType (1.6f).createDashedStroke (dashed, path, dashes, 2);
                    g.fillPath (dashed);

                    // Quelle: Ring, Ziel: gefuellter Punkt (heller, wenn die Dynamik gerade arbeitet)
                    g.drawEllipse (juce::Rectangle<float> (10.0f, 10.0f).withCentre (a), 2.0f);
                    g.setColour (sidechainColour.withAlpha (active ? 1.0f : 0.6f));
                    g.fillEllipse (juce::Rectangle<float> (active ? 11.0f : 9.0f, active ? 11.0f : 9.0f).withCentre (t));
                }
            }
        }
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

void InstanceOverview::timerCallback()
{
    for (auto& r : rows)
        r->update (fft);

    linkLayer->repaint();
}

void InstanceOverview::resized()
{
    auto area = getLocalBounds().reduced (10, 6);
    auto buttons = area.removeFromTop (28);

    sortButton.setBounds (buttons.removeFromLeft (150));
    buttons.removeFromLeft (8);
    showAllButton.setBounds (buttons.removeFromLeft (120));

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
        const int h = r->isHiddenRow() ? hiddenRowHeight : visibleHeight;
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
    g.drawText (juce::String::fromUTF8 ("Spektrum nach dem EQ  \xc2\xb7  wei\xc3\x9f" "e Linie = EQ-Kurve (\xc2\xb1" "24 dB)  \xc2\xb7  farbig = einzelne EQs  \xc2\xb7  orange = Sidechain"),
                juce::Rectangle<int> (vp.getRight() - 700, vp.getY() - 48, 690, 18), juce::Justification::centredRight);
}
