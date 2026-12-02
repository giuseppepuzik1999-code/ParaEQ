#include "AnalyzerComponent.h"

namespace
{
    constexpr float minFreq   = 20.0f;
    constexpr float maxFreq   = 20000.0f;
    constexpr float minSpecDb = -90.0f;   // Skala des Spektrums (dBFS)
    constexpr float maxSpecDb = 0.0f;
    constexpr float eqRangeDb = 18.0f;    // Skala der Filterkurve (+/- dB)
    constexpr int   timerHz   = 30;
    constexpr float nodeHitRadius = 12.0f;

    const juce::Colour preColour   (0xff4dd0e1);
    const juce::Colour postColour  (0xff9ccc65);
    const juce::Colour curveColour (0xffffa94d);

    juce::String formatFreq (float f)
    {
        if (f >= 1000.0f)
            return juce::String (f / 1000.0f, 2) + " kHz";

        return juce::String (juce::roundToInt (f)) + " Hz";
    }

    void setParamValue (juce::RangedAudioParameter* p, float value)
    {
        if (p != nullptr)
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    }
}

//==============================================================================
AnalyzerComponent::AnalyzerComponent (EQAudioProcessor& p)
    : audioProcessor (p)
{
    rtaPre  = audioProcessor.apvts.getRawParameterValue (ParamIDs::rtaPre);
    rtaPost = audioProcessor.apvts.getRawParameterValue (ParamIDs::rtaPost);
    viewLinear = audioProcessor.apvts.getRawParameterValue (ParamIDs::viewLinear);

    preTrack.smoothedDb.fill (minSpecDb);
    postTrack.smoothedDb.fill (minSpecDb);
    responseDb.fill (0.0f);

    startTimerHz (timerHz);
}

AnalyzerComponent::~AnalyzerComponent()
{
    stopTimer();
}

void AnalyzerComponent::resized()
{
    plot = getLocalBounds().toFloat();
    plot.removeFromLeft (40.0f);
    plot.removeFromRight (36.0f);
    plot.removeFromTop (38.0f);      // Platz fuer die Band-Infos (Q, Flankensteilheit)
    plot.removeFromBottom (20.0f);
}

//==============================================================================
double AnalyzerComponent::getSampleRate() const
{
    const double sr = audioProcessor.getSampleRate();
    return sr > 0.0 ? sr : 44100.0;
}

bool AnalyzerComponent::isLinearView() const
{
    return viewLinear->load() > 0.5f;
}

float AnalyzerComponent::freqToX (float freq) const
{
    const float norm = isLinearView() ? (freq - minFreq) / (maxFreq - minFreq)
                                      : std::log (freq / minFreq) / std::log (maxFreq / minFreq);
    return plot.getX() + plot.getWidth() * norm;
}

float AnalyzerComponent::freqAtX (float x) const
{
    const float norm = (x - plot.getX()) / plot.getWidth();

    if (isLinearView())
        return minFreq + norm * (maxFreq - minFreq);

    return minFreq * std::exp (norm * std::log (maxFreq / minFreq));
}

void AnalyzerComponent::setSelectedBand (int band)
{
    if (band == selectedBand)
        return;

    selectedBand = juce::jlimit (0, numBands - 1, band);
    repaint();

    if (onBandSelected)
        onBandSelected (selectedBand);
}

juce::Rectangle<float> AnalyzerComponent::chipBounds (int band) const
{
    const float chipWidth = plot.getWidth() / (float) numBands;
    return { plot.getX() + chipWidth * (float) band + 2.0f, 3.0f, chipWidth - 4.0f, 31.0f };
}

int AnalyzerComponent::findChipAt (juce::Point<float> position) const
{
    for (int b = 0; b < numBands; ++b)
        if (chipBounds (b).contains (position))
            return b;

    return -1;
}

float AnalyzerComponent::eqDbToY (float db) const
{
    return juce::jmap (db, -eqRangeDb, eqRangeDb, plot.getBottom(), plot.getY());
}

float AnalyzerComponent::specDbToY (float db) const
{
    return juce::jmap (db, minSpecDb, maxSpecDb, plot.getBottom(), plot.getY());
}

juce::RangedAudioParameter* AnalyzerComponent::getParam (int band, const char* suffix) const
{
    return audioProcessor.apvts.getParameter (paramId (band, suffix));
}

//==============================================================================
float AnalyzerComponent::trackDbBetween (const Track& t, float xLo, float xHi) const
{
    const float binWidth = (float) (getSampleRate() / (double) fftSize);
    const float b0 = freqAtX (xLo) / binWidth;
    const float b1 = freqAtX (xHi) / binWidth;

    if (b1 - b0 < 1.0f)
    {
        // Wenige Bins pro Pixel (tiefe Frequenzen): interpolieren
        const float pos = juce::jlimit (0.0f, (float) (numBins - 2), 0.5f * (b0 + b1));
        const int i = (int) pos;
        const float frac = pos - (float) i;
        const float a = t.smoothedDb[(size_t) i];
        const float c = t.smoothedDb[(size_t) i + 1];
        return a + frac * (c - a);
    }

    // Viele Bins pro Pixel (hohe Frequenzen): Maximum nehmen
    const int i0 = juce::jlimit (0, numBins - 1, (int) b0);
    const int i1 = juce::jlimit (0, numBins - 1, (int) b1);
    float m = minSpecDb;

    for (int i = i0; i <= i1; ++i)
        m = juce::jmax (m, t.smoothedDb[(size_t) i]);

    return m;
}

void AnalyzerComponent::timerCallback()
{
    updateTrack (preTrack,  audioProcessor.getPreFifo(),  isTrackVisible (legendPre));
    updateTrack (postTrack, audioProcessor.getPostFifo(), isTrackVisible (legendPost));
    updateResponse();
    repaint();
}

void AnalyzerComponent::updateTrack (Track& t, SampleFifo& fifo, bool active)
{
    // Neue Samples aus dem Audio-Thread holen
    std::array<float, 1024> chunk {};
    bool gotNew = false;

    for (;;)
    {
        const int n = fifo.pull (chunk.data(), (int) chunk.size());
        if (n <= 0)
            break;

        gotNew = true;

        if (active)
            for (int i = 0; i < n; ++i)
            {
                t.history[(size_t) t.writePos] = chunk[(size_t) i];
                t.writePos = (t.writePos + 1) % fftSize;
            }
    }

    if (! active)
    {
        // Kurve ausgeblendet: alten Verlauf verwerfen, damit beim Einblenden nichts Veraltetes
        // auftaucht. Die FFT wird in diesem Zustand gar nicht berechnet.
        if (t.wasActive)
        {
            t.history.fill (0.0f);
            t.smoothedDb.fill (minSpecDb);
            t.wasActive = false;
        }

        return;
    }

    t.wasActive = true;

    if (! gotNew)
    {
        // Kein Audio (DAW gestoppt): Nullen einschieben, damit das Spektrum abklingt
        const int zeros = (int) (getSampleRate() / (double) timerHz);

        for (int i = 0; i < zeros; ++i)
        {
            t.history[(size_t) t.writePos] = 0.0f;
            t.writePos = (t.writePos + 1) % fftSize;
        }
    }

    // Die letzten fftSize Samples in richtiger Reihenfolge kopieren
    std::fill (fftData.begin(), fftData.end(), 0.0f);

    for (int i = 0; i < fftSize; ++i)
        fftData[(size_t) i] = t.history[(size_t) ((t.writePos + i) % fftSize)];

    window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
    fft.performFrequencyOnlyForwardTransform (fftData.data());

    // Normierung: Sinus mit Amplitude 1.0 ergibt mit Hann-Fenster 0 dBFS
    const float scale = 4.0f / (float) fftSize;

    for (int i = 0; i < numBins; ++i)
    {
        const float db = juce::jlimit (minSpecDb, maxSpecDb + 20.0f,
                                       juce::Decibels::gainToDecibels (fftData[(size_t) i] * scale, minSpecDb));

        auto& s = t.smoothedDb[(size_t) i];
        const float coeff = db > s ? 0.5f : 0.15f;   // schneller Anstieg, langsamer Abfall
        s += (db - s) * coeff;
    }
}

void AnalyzerComponent::updateResponse()
{
    const double sr = getSampleRate();

    std::array<BandStages, numBands> dynamicStages, staticStages;
    std::array<bool, numBands> active {}, dynamic {};
    anyDynamicActive = false;

    for (int b = 0; b < numBands; ++b)
    {
        const auto s = audioProcessor.getBandSettings (b);
        active[(size_t) b] = s.on;

        if (! s.on)
            continue;

        computeBandStages (s, sr, staticStages[(size_t) b]);

        // Bei aktiver Dynamik zusaetzlich die Kurve mit der momentanen Gain-Aenderung
        // (im Spectral-Modus kommt die Dynamik weiter unten pro Frequenz dazu)
        const float dynDb = hasDynamics (s) && ! s.spectral ? audioProcessor.getDynamicGainDb (b) : 0.0f;
        dynamic[(size_t) b] = std::abs (dynDb) > 0.01f;

        if (dynamic[(size_t) b])
        {
            computeBandStages (s, sr, dynamicStages[(size_t) b], dynDb);
            anyDynamicActive = true;
        }
    }

    for (int i = 0; i < numCurvePoints; ++i)
    {
        // Gleichmaessig ueber die x-Achse verteilt, passt so fuer Log- und Lin-Darstellung
        const float norm = (float) i / (float) (numCurvePoints - 1);
        const double f = (double) freqAtX (plot.getX() + plot.getWidth() * norm);

        double magnitude = 1.0, staticMagnitude = 1.0;

        for (size_t b = 0; b < (size_t) numBands; ++b)
        {
            if (! active[b])
                continue;

            const double m = staticStages[b].getMagnitudeForFrequency (f, sr);
            staticMagnitude *= m;
            magnitude *= dynamic[b] ? dynamicStages[b].getMagnitudeForFrequency (f, sr) : m;
        }

        // Spectral-Modus: Gain-Aenderung genau bei dieser Frequenz
        const float spectralDb = audioProcessor.getSpectralGainDb (f);

        if (std::abs (spectralDb) > 0.01f)
            anyDynamicActive = true;

        responseDb[(size_t) i]       = juce::Decibels::gainToDecibels ((float) magnitude) + spectralDb;
        staticResponseDb[(size_t) i] = juce::Decibels::gainToDecibels ((float) staticMagnitude);
    }
}

//==============================================================================
void AnalyzerComponent::drawTrack (juce::Graphics& g, const Track& t,
                                   juce::Colour colour, bool emphasised) const
{
    juce::Path path;
    const int w = (int) plot.getWidth();
    bool started = false;

    for (int px = 0; px <= w; px += 2)
    {
        const float x = plot.getX() + (float) px;
        const float y = specDbToY (trackDbBetween (t, x, x + 2.0f));

        if (! started)
        {
            path.startNewSubPath (x, plot.getBottom());
            path.lineTo (x, y);
            started = true;
        }
        else
        {
            path.lineTo (x, y);
        }
    }

    if (emphasised)
    {
        juce::Path fill (path);
        fill.lineTo (plot.getRight(), plot.getBottom());
        fill.closeSubPath();

        g.setColour (colour.withAlpha (0.18f));
        g.fillPath (fill);
    }

    g.setColour (colour.withAlpha (emphasised ? 0.95f : 0.55f));
    g.strokePath (path, juce::PathStrokeType (emphasised ? 1.4f : 1.0f));
}

void AnalyzerComponent::drawBandChips (juce::Graphics& g) const
{
    static const juce::StringArray typeNames = bandTypeNames();

    g.setFont (11.0f);

    for (int b = 0; b < numBands; ++b)
    {
        const auto s = audioProcessor.getBandSettings (b);
        const bool highlighted = (b == draggedBand || b == hoverBand || b == selectedBand);
        const auto chip = chipBounds (b);

        const float alpha = s.on ? 1.0f : 0.35f;

        g.setColour (bandColour (b).withAlpha ((highlighted ? 0.30f : 0.12f) * alpha));
        g.fillRoundedRectangle (chip, 4.0f);

        g.setColour (bandColour (b).withAlpha ((highlighted ? 1.0f : 0.45f) * alpha));
        g.drawRoundedRectangle (chip, 4.0f, 1.0f);

        // Peak ist immer 12 dB/Oktave, bei den anderen Typen gilt die eingestellte Ordnung
        const int order = (s.type == typePeak) ? 2 : slopeOrders[(size_t) s.slopeIndex];

        const juce::String line1 = juce::String (b + 1) + "  " + typeNames[s.type]
                                 + (hasDynamics (s) ? (s.spectral ? "  SPEC" : "  DYN") : "");
        // Bei Cut-Filtern wirkt Q als Resonanz: Anzeige der Ueberhoehung statt des Q-Werts
        juce::String qText;

        if (isCutType (s.type))
        {
            const float peakDb = resonancePeakDb (s.q);

            if (s.q < flatCutQ - 0.005f)  qText = "Reso soft";
            else if (peakDb < 0.05f)      qText = "Reso flat";
            else                          qText = "Reso +" + juce::String (peakDb, 1) + " dB";
        }
        else
        {
            qText = "Q " + juce::String (s.q, 2);
        }

        const juce::String line2 = qText + "  |  " + juce::String (6 * order) + " dB/oct";

        auto area = chip;
        g.setColour (juce::Colours::white.withAlpha (alpha));
        g.drawText (line1, area.removeFromTop (chip.getHeight() * 0.5f), juce::Justification::centred);

        g.setColour (juce::Colours::white.withAlpha (0.75f * alpha));
        g.drawText (line2, area, juce::Justification::centred);
    }
}

void AnalyzerComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff15181d));

    if (plot.isEmpty())
        return;

    g.setColour (juce::Colour (0xff1d2128));
    g.fillRect (plot);

    // ---- Raster: Frequenzen ----
    g.setFont (11.0f);

    static const std::vector<float> logGrid { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f };
    static const std::vector<float> linGrid { 20.0f, 2000.0f, 4000.0f, 6000.0f, 8000.0f, 10000.0f,
                                              12000.0f, 14000.0f, 16000.0f, 18000.0f, 20000.0f };

    for (float f : isLinearView() ? linGrid : logGrid)
    {
        const float x = freqToX (f);

        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());

        const juce::String text = f >= 1000.0f ? juce::String ((int) (f / 1000.0f)) + "k"
                                                : juce::String ((int) f);

        g.setColour (juce::Colours::grey);
        g.drawText (text, juce::Rectangle<float> (x - 20.0f, plot.getBottom() + 3.0f, 40.0f, 14.0f),
                    juce::Justification::centred);
    }

    // ---- Raster: EQ-Gain (rechte Skala) ----
    for (int db = -18; db <= 18; db += 6)
    {
        const float y = eqDbToY ((float) db);

        g.setColour (juce::Colours::white.withAlpha (db == 0 ? 0.25f : 0.08f));
        g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());

        g.setColour (curveColour);
        const juce::String text = (db > 0 ? "+" : "") + juce::String (db);
        g.drawText (text, juce::Rectangle<float> (plot.getRight() + 4.0f, y - 7.0f, 30.0f, 14.0f),
                    juce::Justification::centredLeft);
    }

    // ---- Skala des Spektrums (linke Seite, dBFS) ----
    g.setColour (preColour);

    for (int db : { 0, -20, -40, -60, -80 })
    {
        const float y = specDbToY ((float) db);
        g.drawText (juce::String (db),
                    juce::Rectangle<float> (0.0f, y - 7.0f, plot.getX() - 4.0f, 14.0f),
                    juce::Justification::centredRight);
    }

    // ---- Info-Felder pro Band (Typ, Q, Flankensteilheit) ----
    drawBandChips (g);

    juce::Graphics::ScopedSaveState clipState (g);
    g.reduceClipRegion (plot.toNearestInt());

    // ---- Spektren: Post EQ hervorgehoben, Pre EQ als duenne Referenzlinie.
    //      Ist nur eine Kurve sichtbar, wird diese hervorgehoben. ----
    const bool showPre  = isTrackVisible (legendPre);
    const bool showPost = isTrackVisible (legendPost);

    if (showPre)
        drawTrack (g, preTrack, preColour, ! showPost);

    if (showPost)
        drawTrack (g, postTrack, postColour, true);

    // ---- Filterkurve ----
    auto makeCurve = [this] (const std::array<float, (size_t) numCurvePoints>& db)
    {
        juce::Path p;

        for (int i = 0; i < numCurvePoints; ++i)
        {
            const float x = plot.getX() + plot.getWidth() * (float) i / (float) (numCurvePoints - 1);
            const float y = eqDbToY (juce::jlimit (-eqRangeDb * 2.0f, eqRangeDb * 2.0f, db[(size_t) i]));

            if (i == 0)
                p.startNewSubPath (x, y);
            else
                p.lineTo (x, y);
        }

        return p;
    };

    const juce::Path curve = makeCurve (responseDb);

    // Arbeitet die Dynamik gerade, wird die eingestellte (statische) Kurve gestrichelt dahinter gezeigt
    if (anyDynamicActive)
    {
        const float dashes[] { 4.0f, 3.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, makeCurve (staticResponseDb), dashes, 2);

        g.setColour (curveColour.withAlpha (0.5f));
        g.fillPath (dashed);
    }

    const float zeroY = eqDbToY (0.0f);

    juce::Path curveFill (curve);
    curveFill.lineTo (plot.getRight(), zeroY);
    curveFill.lineTo (plot.getX(), zeroY);
    curveFill.closeSubPath();

    g.setColour (curveColour.withAlpha (0.12f));
    g.fillPath (curveFill);

    g.setColour (curveColour);
    g.strokePath (curve, juce::PathStrokeType (2.0f));

    // ---- Band-Punkte (verschiebbar) ----
    g.setFont (10.0f);

    for (int b = 0; b < numBands; ++b)
    {
        const auto s = audioProcessor.getBandSettings (b);
        const auto pos = nodePosition (b);
        const bool highlighted = (b == draggedBand || b == hoverBand || b == selectedBand);

        const float radius = highlighted ? 10.0f : 8.0f;
        const float alpha = s.on ? 1.0f : 0.3f;

        // Dynamik: Balken vom eingestellten Gain bis Gain + Range, Strich = momentane Position
        if (hasDynamics (s))
        {
            const float yEnd = juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (s.gain + s.range));
            const float yNow = juce::jlimit (plot.getY(), plot.getBottom(),
                                             eqDbToY (s.gain + audioProcessor.getDynamicGainDb (b)));

            g.setColour (bandColour (b).withAlpha (0.35f));
            g.fillRoundedRectangle (juce::Rectangle<float> (pos.x - 2.0f, juce::jmin (pos.y, yEnd),
                                                            4.0f, std::abs (yEnd - pos.y)), 2.0f);

            g.setColour (bandColour (b));
            g.fillRoundedRectangle (pos.x - 7.0f, yNow - 1.5f, 14.0f, 3.0f, 1.5f);

            // Threshold-Anzeige nur fuer das ausgewaehlte Band, sonst wird es bei mehreren Baendern unuebersichtlich
            if (b == selectedBand)
                drawThreshold (g, b, pos);
        }

        g.setColour (bandColour (b).withAlpha (alpha));
        g.fillEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f);

        if (highlighted)
        {
            g.setColour (juce::Colours::white.withAlpha (alpha));
            g.drawEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f, 1.5f);
        }

        g.setColour (juce::Colours::black.withAlpha (alpha));
        g.drawText (juce::String (b + 1),
                    juce::Rectangle<float> (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f),
                    juce::Justification::centred);
    }

    // ---- Legende (anklickbar) ----
    drawLegend (g);

    // ---- Anzeige von Frequenz und Gain beim Anfassen ----
    const int active = draggedBand >= 0 ? draggedBand : hoverBand;

    if (active >= 0)
    {
        const auto s = audioProcessor.getBandSettings (active);
        const auto pos = nodePosition (active);

        juce::String text = formatFreq (s.freq);

        if (! isCutType (s.type))
            text << "   " << (s.gain > 0.0f ? "+" : "") << juce::String (s.gain, 1) << " dB";

        if (hasDynamics (s))
        {
            const float dyn = audioProcessor.getDynamicGainDb (active);
            text << "   Dyn " << (dyn > 0.0f ? "+" : "") << juce::String (dyn, 1) << " dB";

            // Erkannter Pegel im Band, hilft beim Einstellen des Thresholds
            const float level = audioProcessor.getDetectedLevelDb (active);
            text << "   Pegel " << (level <= -99.0f ? juce::String ("-inf") : juce::String (level, 1))
                 << " / Thr " << juce::String (s.thresh, 1) << " dB";
        }

        const float textWidth = juce::GlyphArrangement::getStringWidth (juce::FontOptions (11.0f), text);
        juce::Rectangle<float> box (0.0f, 0.0f, juce::jmax (132.0f, textWidth + 16.0f), 18.0f);
        box.setCentre (pos.x, pos.y - 24.0f);

        if (box.getY() < plot.getY() + 2.0f)
            box.setY (pos.y + 14.0f);

        box.setX (juce::jlimit (plot.getX() + 2.0f, plot.getRight() - box.getWidth() - 2.0f, box.getX()));

        g.setColour (juce::Colours::black.withAlpha (0.75f));
        g.fillRoundedRectangle (box, 4.0f);

        g.setColour (juce::Colours::white);
        g.setFont (11.0f);
        g.drawText (text, box, juce::Justification::centred);
    }
}

//==============================================================================
juce::Rectangle<float> AnalyzerComponent::legendBounds (int item) const
{
    // Zwei Eintraege unten rechts im Plot: [Pre EQ] [Post EQ]
    const float w = 70.0f, h = 18.0f, gap = 4.0f;
    const float y = plot.getBottom() - h - 4.0f;
    const float xPost = plot.getRight() - w - 4.0f;

    if (item == legendScale)   // unten links: Umschalter Log/Lin
        return { plot.getX() + 4.0f, y, 74.0f, h };

    return { item == legendPre ? xPost - w - gap : xPost, y, w, h };
}

int AnalyzerComponent::findLegendAt (juce::Point<float> position) const
{
    for (int item : { legendPre, legendPost, legendScale })
        if (legendBounds (item).contains (position))
            return item;

    return legendNone;
}

bool AnalyzerComponent::isTrackVisible (int item) const
{
    const auto* p = (item == legendPre) ? rtaPre : rtaPost;
    return p->load() > 0.5f;
}

void AnalyzerComponent::toggleTrack (int item)
{
    const char* id = item == legendPre ? ParamIDs::rtaPre
                   : item == legendPost ? ParamIDs::rtaPost
                                        : ParamIDs::viewLinear;

    if (auto* p = audioProcessor.apvts.getParameter (id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f);
        p->endChangeGesture();
    }

    repaint();
}

void AnalyzerComponent::drawThreshold (juce::Graphics& g, int band, juce::Point<float> pos) const
{
    // Threshold auf der dBFS-Skala des Spektrums (linke Achse): waagerechter Strich neben dem
    // Bandpunkt, daneben ein schmaler Pegelbalken mit dem momentan erkannten Pegel im Band.
    // Liegt der Balken ueber dem Strich, arbeitet die Dynamik.
    const auto s = audioProcessor.getBandSettings (band);
    const float level = audioProcessor.getDetectedLevelDb (band);

    const float x  = pos.x + 13.0f;
    const float yT = juce::jlimit (plot.getY(), plot.getBottom(), specDbToY (s.thresh));
    const float yL = juce::jlimit (plot.getY(), plot.getBottom(), specDbToY (juce::jmax (minSpecDb, level)));
    const bool over = level > s.thresh;
    const auto colour = bandColour (band);

    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillRect (juce::Rectangle<float> (x - 2.0f, plot.getY(), 4.0f, plot.getHeight()));

    g.setColour (colour.withAlpha (over ? 0.9f : 0.45f));
    g.fillRect (juce::Rectangle<float> (x - 2.0f, yL, 4.0f, plot.getBottom() - yL));

    g.setColour (colour);
    g.fillRect (juce::Rectangle<float> (x - 7.0f, yT - 1.0f, 14.0f, 2.0f));

    g.setFont (9.0f);
    g.drawText ("T", juce::Rectangle<float> (x + 7.0f, yT - 6.0f, 10.0f, 12.0f), juce::Justification::centredLeft);
}

void AnalyzerComponent::drawLegend (juce::Graphics& g) const
{
    g.setFont (11.0f);

    // Umschalter Log/Lin
    {
        const auto box = legendBounds (legendScale);
        const bool hovered = (hoverLegend == legendScale);

        g.setColour (juce::Colours::black.withAlpha (hovered ? 0.55f : 0.35f));
        g.fillRoundedRectangle (box, 4.0f);

        if (hovered)
        {
            g.setColour (juce::Colours::white.withAlpha (0.4f));
            g.drawRoundedRectangle (box, 4.0f, 1.0f);
        }

        auto halves = box.reduced (3.0f, 2.0f);
        const auto logArea = halves.removeFromLeft (halves.getWidth() * 0.5f);
        const bool linear = isLinearView();

        g.setColour (juce::Colours::white.withAlpha (0.18f));
        g.fillRoundedRectangle (linear ? halves : logArea, 3.0f);

        g.setColour (juce::Colours::white.withAlpha (linear ? 0.5f : 1.0f));
        g.drawText ("Log", logArea, juce::Justification::centred);
        g.setColour (juce::Colours::white.withAlpha (linear ? 1.0f : 0.5f));
        g.drawText ("Lin", halves, juce::Justification::centred);
    }

    for (int item : { legendPre, legendPost })
    {
        const auto box = legendBounds (item);
        const bool visible = isTrackVisible (item);
        const bool hovered = (item == hoverLegend);
        const auto colour  = (item == legendPre) ? preColour : postColour;

        g.setColour (juce::Colours::black.withAlpha (hovered ? 0.55f : 0.35f));
        g.fillRoundedRectangle (box, 4.0f);

        if (hovered)
        {
            g.setColour (colour.withAlpha (0.6f));
            g.drawRoundedRectangle (box, 4.0f, 1.0f);
        }

        // Sichtbar: gefuellter Punkt, ausgeblendet: nur Ring und gedimmter, durchgestrichener Text
        const juce::Rectangle<float> dot (box.getX() + 7.0f, box.getCentreY() - 4.0f, 8.0f, 8.0f);
        g.setColour (colour.withAlpha (visible ? 1.0f : 0.45f));

        if (visible)
            g.fillEllipse (dot);
        else
            g.drawEllipse (dot, 1.2f);

        const auto textArea = box.withTrimmedLeft (20.0f);
        const juce::String text = (item == legendPre) ? "Pre EQ" : "Post EQ";
        g.drawText (text, textArea, juce::Justification::centredLeft);

        if (! visible)
        {
            const float textWidth = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), text);
            g.drawHorizontalLine ((int) box.getCentreY(), textArea.getX(), textArea.getX() + textWidth);
        }
    }
}

//==============================================================================
juce::Point<float> AnalyzerComponent::nodePosition (int band) const
{
    const auto s = audioProcessor.getBandSettings (band);

    const float x = juce::jlimit (plot.getX(), plot.getRight(), freqToX (s.freq));

    // Low Cut / High Cut haben keinen Gain: der Punkt sitzt auf der 0-dB-Linie
    const float y = isCutType (s.type)
                        ? eqDbToY (0.0f)
                        : juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (s.gain));

    return { x, y };
}

int AnalyzerComponent::findBandAt (juce::Point<float> position) const
{
    int best = -1;
    float bestDistance = nodeHitRadius;

    for (int b = 0; b < numBands; ++b)
    {
        const float d = position.getDistanceFrom (nodePosition (b));

        if (d <= bestDistance)
        {
            bestDistance = d;
            best = b;
        }
    }

    return best;
}

void AnalyzerComponent::mouseMove (const juce::MouseEvent& e)
{
    hoverBand   = findBandAt (e.position);
    hoverLegend = hoverBand < 0 ? findLegendAt (e.position) : (int) legendNone;
    setMouseCursor (hoverBand >= 0 || hoverLegend != legendNone ? juce::MouseCursor::PointingHandCursor
                                                                 : juce::MouseCursor::NormalCursor);
}

void AnalyzerComponent::mouseExit (const juce::MouseEvent&)
{
    hoverBand = -1;
    hoverLegend = legendNone;
}

void AnalyzerComponent::mouseDown (const juce::MouseEvent& e)
{
    draggedBand = findBandAt (e.position);

    if (draggedBand < 0)
    {
        // Klick auf die Legende: Kurve ein-/ausblenden bzw. Log/Lin umschalten (Band-Punkte haben Vorrang)
        const int item = findLegendAt (e.position);

        if (item != legendNone)
            toggleTrack (item);
        else if (const int chip = findChipAt (e.position); chip >= 0)
            setSelectedBand (chip);   // Klick auf ein Info-Feld waehlt das Band aus

        return;
    }

    setSelectedBand (draggedBand);

    const auto s = audioProcessor.getBandSettings (draggedBand);
    dragOffset = nodePosition (draggedBand) - e.position;

    if (auto* p = getParam (draggedBand, "freq"))
        p->beginChangeGesture();

    gainGestureActive = ! isCutType (s.type);

    if (gainGestureActive)
        if (auto* p = getParam (draggedBand, "gain"))
            p->beginChangeGesture();
}

void AnalyzerComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (draggedBand < 0)
        return;

    const auto pos = e.position + dragOffset;

    const float freq = juce::jlimit (minFreq, maxFreq, freqAtX (pos.x));
    setParamValue (getParam (draggedBand, "freq"), freq);

    if (gainGestureActive)
    {
        float db = juce::jmap (pos.y, plot.getBottom(), plot.getY(), -eqRangeDb, eqRangeDb);
        db = juce::jlimit (-eqRangeDb, eqRangeDb, std::round (db * 10.0f) / 10.0f);
        setParamValue (getParam (draggedBand, "gain"), db);
    }
}

void AnalyzerComponent::mouseUp (const juce::MouseEvent& e)
{
    if (draggedBand >= 0)
    {
        if (auto* p = getParam (draggedBand, "freq"))
            p->endChangeGesture();

        if (gainGestureActive)
            if (auto* p = getParam (draggedBand, "gain"))
                p->endChangeGesture();
    }

    draggedBand = -1;
    gainGestureActive = false;
    hoverBand = findBandAt (e.position);
    hoverLegend = hoverBand < 0 ? findLegendAt (e.position) : (int) legendNone;
}

void AnalyzerComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    // Doppelklick auf einen Punkt: Band ein-/ausschalten
    const int band = findBandAt (e.position);

    if (band < 0)
        return;

    if (auto* p = getParam (band, "on"))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->getValue() >= 0.5f ? 0.0f : 1.0f);
        p->endChangeGesture();
    }

    setSelectedBand (band);
}

void AnalyzerComponent::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    // Mausrad ueber einem Punkt: Q aendern
    const int band = findBandAt (e.position);

    if (band < 0)
        return;

    auto* p = getParam (band, "q");

    if (p == nullptr)
        return;

    float delta = wheel.deltaY;

    if (wheel.isReversed)
        delta = -delta;

    const float q = juce::jlimit (0.1f, 10.0f, audioProcessor.getBandSettings (band).q * std::exp (delta * 1.2f));

    p->beginChangeGesture();
    setParamValue (p, q);
    p->endChangeGesture();
}
