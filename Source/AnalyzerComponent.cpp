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

    // Zoom: kleinster sichtbarer Bereich
    constexpr float minZoomRatio = 1.5f;     // Log-Ansicht: hoechste/tiefste Frequenz mindestens 1.5
    constexpr float minZoomSpanHz = 100.0f;  // Lin-Ansicht: mindestens 100 Hz breit

    const juce::Colour preColour   (0xff4dd0e1);
    const juce::Colour postColour  (0xff9ccc65);
    const juce::Colour curveColour (0xffffa94d);

    juce::String formatFreq (float f)
    {
        if (f >= 1000.0f)
            return juce::String (f / 1000.0f, 2) + " kHz";

        return juce::String (juce::roundToInt (f)) + " Hz";
    }

    // Kurze Beschriftung der Frequenzachse: 50, 1.5k, 12k ...
    juce::String formatAxisFreq (float f)
    {
        if (f >= 1000.0f)
        {
            const float k = f / 1000.0f;
            const bool whole = std::abs (k - std::round (k)) < 0.001f;
            const bool tenth = std::abs (k * 10.0f - std::round (k * 10.0f)) < 0.01f;
            return juce::String (k, whole ? 0 : (tenth ? 1 : 2)) + "k";
        }

        if (f < 100.0f && std::abs (f - std::round (f)) > 0.01f)
            return juce::String (f, 1);

        return juce::String (juce::roundToInt (f));
    }

    void setParamValue (juce::RangedAudioParameter* p, float value)
    {
        if (p != nullptr)
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    }
}

//==============================================================================
AnalyzerComponent::AnalyzerComponent (EQAudioProcessor& p, int stageIndex)
    : audioProcessor (p), stage (stageIndex)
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

float AnalyzerComponent::getViewMinFreq() const
{
    return audioProcessor.zoomOn.load() ? juce::jlimit (minFreq, maxFreq, audioProcessor.zoomMinFreq.load()) : minFreq;
}

float AnalyzerComponent::getViewMaxFreq() const
{
    return audioProcessor.zoomOn.load() ? juce::jlimit (minFreq, maxFreq, audioProcessor.zoomMaxFreq.load()) : maxFreq;
}

float AnalyzerComponent::freqToX (float freq) const
{
    const float lo = getViewMinFreq(), hi = getViewMaxFreq();
    const float norm = isLinearView() ? (freq - lo) / (hi - lo)
                                      : std::log (freq / lo) / std::log (hi / lo);
    return plot.getX() + plot.getWidth() * norm;
}

float AnalyzerComponent::freqAtX (float x) const
{
    const float lo = getViewMinFreq(), hi = getViewMaxFreq();
    const float norm = (x - plot.getX()) / plot.getWidth();

    if (isLinearView())
        return lo + norm * (hi - lo);

    return lo * std::exp (norm * std::log (hi / lo));
}

//==============================================================================
// Zoom der Frequenzachse. Ein- und ausgeschaltet wird er mit dem Knopf "Zoom" unten im
// Analyzer. Ist er an, zoomt das Mausrad (ueber einer freien Stelle) um die Mausposition,
// Ziehen auf einer freien Stelle verschiebt den Ausschnitt. Ausschalten zeigt wieder den
// ganzen Bereich, der Ausschnitt bleibt aber fuer das naechste Einschalten gespeichert.
bool AnalyzerComponent::isZoomed() const
{
    return audioProcessor.zoomOn.load()
        && (getViewMinFreq() > minFreq * 1.001f || getViewMaxFreq() < maxFreq * 0.999f);
}

void AnalyzerComponent::setZoomRange (float lo, float hi)
{
    const bool linear = isLinearView();

    // Mindestbreite einhalten
    if (linear && hi - lo < minZoomSpanHz)
    {
        const float mid = 0.5f * (lo + hi);
        lo = mid - 0.5f * minZoomSpanHz;
        hi = mid + 0.5f * minZoomSpanHz;
    }
    else if (! linear && hi / lo < minZoomRatio)
    {
        const float mid = std::sqrt (lo * hi);
        lo = mid / std::sqrt (minZoomRatio);
        hi = mid * std::sqrt (minZoomRatio);
    }

    // Am Rand anstossen, ohne die Breite zu veraendern
    if (lo < minFreq)
    {
        hi = linear ? hi + (minFreq - lo) : hi * (minFreq / lo);
        lo = minFreq;
    }

    if (hi > maxFreq)
    {
        lo = linear ? lo - (hi - maxFreq) : lo / (hi / maxFreq);
        hi = maxFreq;
    }

    audioProcessor.zoomMinFreq.store (juce::jlimit (minFreq, maxFreq, lo));
    audioProcessor.zoomMaxFreq.store (juce::jlimit (minFreq, maxFreq, hi));
    updateResponse();
    repaint();
}

void AnalyzerComponent::zoomAround (float x, float factor)
{
    // factor < 1: hineinzoomen, > 1: herauszoomen. Die Frequenz unter der Maus bleibt stehen.
    const float lo = getViewMinFreq(), hi = getViewMaxFreq();
    const float anchor = freqAtX (x);

    if (isLinearView())
        setZoomRange (anchor - (anchor - lo) * factor, anchor + (hi - anchor) * factor);
    else
        setZoomRange (anchor * std::pow (lo / anchor, factor), anchor * std::pow (hi / anchor, factor));
}

std::vector<int> AnalyzerComponent::visibleSlots() const
{
    std::vector<int> slots { lowCutSlot };

    if (isRangeView())
    {
        // Bereiche von tief nach hoch
        for (const auto& r : getRanges())
            slots.push_back (r.slot);
    }
    else
    {
        for (int b = 0; b < maxBands; ++b)
            if (audioProcessor.isBandUsed (stage, b))
                slots.push_back (b);
    }

    slots.push_back (highCutSlot);
    return slots;
}

bool AnalyzerComponent::isNodeVisible (int slot) const
{
    if (! audioProcessor.isBandUsed (stage, slot))
        return false;

    // Punkte ausserhalb des gezoomten Bereichs werden nicht gezeigt
    const float f = audioProcessor.getBandSettings (stage, slot).freq;
    return f >= getViewMinFreq() * 0.999f && f <= getViewMaxFreq() * 1.001f;
}

bool AnalyzerComponent::isRangeView() const
{
    return audioProcessor.isRangeMode (stage);
}

std::vector<AnalyzerComponent::RangeInfo> AnalyzerComponent::getRanges() const
{
    std::array<BandSettings, numSlots> settings;
    audioProcessor.getStageSettings (stage, settings);

    std::array<int, maxBands> order {};
    const int n = sortRanges (settings, order);
    std::vector<RangeInfo> result;

    for (int p = 0; p < n; ++p)
    {
        const auto& s = settings[(size_t) order[(size_t) p]];
        const bool enabled = audioProcessor.getBandSettings (stage, order[(size_t) p]).on;
        result.push_back ({ order[(size_t) p], s.rangeLo > 0.0f ? s.rangeLo : minFreq,
                            s.rangeHi > 0.0f ? s.rangeHi : maxFreq, p == 0, enabled });
    }

    return result;
}

int AnalyzerComponent::findRangeEdgeAt (juce::Point<float> position) const
{
    if (! isRangeView() || ! plot.expanded (0.0f, 2.0f).contains (position))
        return -1;

    // Grenze = untere Kante eines Bereichs (nicht des untersten)
    int best = -1;
    float bestDistance = 6.0f;

    for (const auto& r : getRanges())
    {
        if (r.lowest)
            continue;

        const float d = std::abs (position.x - freqToX (r.lo));

        if (d <= bestDistance)
        {
            bestDistance = d;
            best = r.slot;
        }
    }

    return best;
}

void AnalyzerComponent::addBandAt (float freq, float gainDb)
{
    // Range-Modus: neuer Bereich teilt den vorhandenen an dieser Stelle und uebernimmt dessen
    // Gain, dadurch aendert sich der Klang beim Hinzufuegen nicht
    if (isRangeView())
        for (const auto& r : getRanges())
            if (freq >= r.lo && freq < r.hi)
                gainDb = audioProcessor.getBandSettings (stage, r.slot).gain;

    const int band = audioProcessor.addBand (stage, freq, std::round (gainDb * 10.0f) / 10.0f);

    if (band >= 0)
    {
        if (onBandsChanged)
            onBandsChanged();

        setSelectedBand (band);
    }

    repaint();
}

void AnalyzerComponent::removeBand (int slot)
{
    if (isCutSlot (slot))
        return;

    audioProcessor.removeBand (stage, slot);

    if (onBandsChanged)
        onBandsChanged();

    // Auswahl auf ein anderes vorhandenes Band legen
    if (slot == selectedBand)
    {
        int next = lowCutSlot;

        for (int b : visibleSlots())
            if (! isCutSlot (b))
            {
                next = b;
                if (b > slot)
                    break;
            }

        selectedBand = -1;
        setSelectedBand (next);
    }

    repaint();
}

void AnalyzerComponent::setSelectedBand (int band)
{
    if (band == selectedBand)
        return;

    selectedBand = juce::jlimit (0, numSlots - 1, band);
    repaint();

    if (onBandSelected)
        onBandSelected (selectedBand);
}

juce::Rectangle<float> AnalyzerComponent::chipBounds (int band) const
{
    // Ein Info-Feld pro sichtbarem Band, nebeneinander, hoechstens 150 px breit
    const auto slots = visibleSlots();
    const auto it = std::find (slots.begin(), slots.end(), band);

    if (it == slots.end())
        return {};

    const float chipWidth = juce::jmin (150.0f, plot.getWidth() / (float) slots.size());
    const float startX = plot.getCentreX() - 0.5f * chipWidth * (float) slots.size();
    return { startX + chipWidth * (float) (it - slots.begin()) + 2.0f, 3.0f, chipWidth - 4.0f, 31.0f };
}

int AnalyzerComponent::findChipAt (juce::Point<float> position) const
{
    for (int b : visibleSlots())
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
    return audioProcessor.apvts.getParameter (paramId (stage, band, suffix));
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

    // Gleiche Berechnung wie im Audio-Thread (Node- und Range-Modus)
    std::array<BandSettings, numSlots> settings, live;
    audioProcessor.getStageSettings (stage, settings);

    // LFO-Modulation: Kurve mit den momentanen (modulierten) Werten, eingestellte Kurve gestrichelt
    const bool modulated = audioProcessor.getModulatedStageSettings (stage, live);

    std::array<float, numSlots> noDyn {}, dyn {};
    anyDynamicActive = false;

    // Eigene Variable fuer die Filter-Dynamik: anyDynamicActive wird unten auch durch Spectral
    // gesetzt. Frueher wurde dann mitten in der Schleife auf die (nie berechneten) dynamischen
    // Filter umgeschaltet -> Low/High Cut und Gains fehlten in der Kurve, sobald Spectral regelte.
    bool filterDynamicActive = false;

    for (int b = 0; b < numSlots; ++b)
    {
        const auto& s = live[(size_t) b];

        // Bei aktiver Dynamik zusaetzlich die Kurve mit der momentanen Gain-Aenderung
        // (im Spectral-Modus kommt die Dynamik weiter unten pro Frequenz dazu)
        if (s.on && hasDynamics (s) && ! s.spectral)
        {
            dyn[(size_t) b] = audioProcessor.getDynamicGainDb (stage, b);
            filterDynamicActive = filterDynamicActive || std::abs (dyn[(size_t) b]) > 0.01f;
        }
    }

    std::array<BandStages, numSlots> dynamicStages, staticStages;
    computeStageFilters (settings, noDyn, sr, staticStages);

    filterDynamicActive = filterDynamicActive || modulated;

    if (filterDynamicActive)
        computeStageFilters (live, dyn, sr, dynamicStages);

    anyDynamicActive = filterDynamicActive;

    for (int i = 0; i < numCurvePoints; ++i)
    {
        // Gleichmaessig ueber die x-Achse verteilt, passt so fuer Log- und Lin-Darstellung
        const float norm = (float) i / (float) (numCurvePoints - 1);
        const double f = (double) freqAtX (plot.getX() + plot.getWidth() * norm);

        double magnitude = 1.0, staticMagnitude = 1.0;

        for (size_t b = 0; b < (size_t) numSlots; ++b)
        {
            if (! settings[b].on)
                continue;

            const double m = staticStages[b].getMagnitudeForFrequency (f, sr);
            staticMagnitude *= m;
            magnitude *= filterDynamicActive ? (live[b].on ? dynamicStages[b].getMagnitudeForFrequency (f, sr) : 1.0) : m;
        }

        // Spectral-Modus: Gain-Aenderung genau bei dieser Frequenz
        const float spectralDb = audioProcessor.getSpectralGainDb (stage, f);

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
    const bool rangeView = isRangeView();
    const auto ranges = rangeView ? getRanges() : std::vector<RangeInfo>();

    for (int b : visibleSlots())
    {
        const auto s = audioProcessor.getBandSettings (stage, b);
        const bool highlighted = (b == draggedBand || b == hoverBand || b == selectedBand);
        const auto chip = chipBounds (b);
        const bool narrow = chip.getWidth() < 110.0f;   // viele Baender: kuerzere Texte

        const float alpha = s.on ? 1.0f : 0.35f;

        g.setColour (bandColour (b).withAlpha ((highlighted ? 0.30f : 0.12f) * alpha));
        g.fillRoundedRectangle (chip, 4.0f);

        g.setColour (bandColour (b).withAlpha ((highlighted ? 1.0f : 0.45f) * alpha));
        g.drawRoundedRectangle (chip, 4.0f, 1.0f);

        // Peak ist immer 12 dB/Oktave, bei den anderen Typen gilt die eingestellte Ordnung
        const int order = (s.type == typePeak) ? 2 : slopeOrders[(size_t) s.slopeIndex];

        static const juce::StringArray shortNames { "Peak", "LShelf", "HShelf", "LCut", "HCut" };
        const juce::String name = isCutSlot (b) ? (b == lowCutSlot ? "Low Cut" : "High Cut")
                                                : (narrow ? shortNames[s.type] : typeNames[s.type]);
        juce::String line1 = (isCutSlot (b) ? juce::String() : slotLabel (b) + "  ") + name
                                 + (hasDynamics (s) ? (s.externalKey ? (s.spectral ? (narrow ? " SCS" : "  SC SPEC") : (narrow ? " SC" : "  SC"))
                                                    : s.spectral ? (narrow ? " S" : "  SPEC")
                                                                  : (narrow ? " D" : "  DYN")) : "");
        // Bei Cut-Filtern wirkt Q als Resonanz: Anzeige der Ueberhoehung statt des Q-Werts
        juce::String qText;

        if (isCutType (s.type))
        {
            const float peakDb = resonancePeakDb (s.q);

            const juce::String reso = narrow ? "R " : "Reso ";

            if (s.q < flatCutQ - 0.005f)  qText = reso + "soft";
            else if (peakDb < 0.05f)      qText = reso + "flat";
            else                          qText = reso + "+" + juce::String (peakDb, 1) + (narrow ? "" : " dB");
        }
        else
        {
            qText = "Q " + juce::String (s.q, 2);
        }

        juce::String line2 = narrow ? qText + " | " + juce::String (6 * order)
                                    : qText + "  |  " + juce::String (6 * order) + " dB/oct";

        if (rangeView && ! isCutSlot (b))
        {
            // Range-Modus: Bereich von ... bis ...
            line1 = slotLabel (b) + (narrow ? "  " : "  Range")
                  + (hasDynamics (s) ? (s.externalKey ? (s.spectral ? (narrow ? " SCS" : "  SC SPEC") : (narrow ? " SC" : "  SC"))
                                    : s.spectral ? (narrow ? " S" : "  SPEC") : (narrow ? " D" : "  DYN")) : "")
                  + (rangeSmooth (b) ? (narrow ? " ~" : "  ~") : "");

            for (const auto& r : ranges)
                if (r.slot == b)
                    line2 = formatAxisFreq (r.lo) + juce::String::fromUTF8 (" \xe2\x80\x93 ") + formatAxisFreq (r.hi);
        }

        auto area = chip;
        g.setColour (juce::Colours::white.withAlpha (alpha));
        g.drawText (line1, area.removeFromTop (chip.getHeight() * 0.5f), juce::Justification::centred);

        g.setColour (juce::Colours::white.withAlpha (0.75f * alpha));
        g.drawText (line2, area, juce::Justification::centred);
    }
}

void AnalyzerComponent::drawFrequencyGrid (juce::Graphics& g) const
{
    // Rasterlinien passend zum sichtbaren Bereich (auch beim Zoomen).
    // Wichtige Linien (z. B. 100, 200, 500 Hz) sind heller und werden zuerst beschriftet,
    // die uebrigen nur, wenn Platz ist.
    const float lo = getViewMinFreq(), hi = getViewMaxFreq();

    struct Line { float freq; bool major; };
    std::vector<Line> lines;

    if (! isLinearView() && hi / lo >= 4.0f)
    {
        // Log: 1, 2, 3 ... 9 pro Dekade
        for (float decade = 10.0f; decade <= 10000.0f; decade *= 10.0f)
            for (int m = 1; m <= 9; ++m)
            {
                const float f = decade * (float) m;

                if (f >= lo * 0.999f && f <= hi * 1.001f && f >= minFreq && f <= maxFreq)
                    lines.push_back ({ f, m == 1 || m == 2 || m == 5 });
            }

        if (lo <= minFreq * 1.001f)
            lines.push_back ({ minFreq, true });
        if (hi >= maxFreq * 0.999f)
            lines.push_back ({ maxFreq, true });
    }
    else
    {
        // Linear (oder stark gezoomt): "runde" Schrittweite 1, 2, 5 x 10^n, ca. 10 Linien
        const float rough = (hi - lo) / 10.0f;
        const float magnitude = std::pow (10.0f, std::floor (std::log10 (rough)));
        float step = magnitude;

        for (float m : { 1.0f, 2.0f, 5.0f, 10.0f })
            if (magnitude * m >= rough)
            {
                step = magnitude * m;
                break;
            }

        for (float f = std::ceil (lo / step) * step; f <= hi * 1.0001f; f += step)
        {
            const float rounded = std::round (f / step) * step;
            lines.push_back ({ rounded, std::abs (std::fmod (rounded, step * 2.0f)) < step * 0.01f });
        }
    }

    g.setFont (11.0f);

    for (const auto& line : lines)
    {
        g.setColour (juce::Colours::white.withAlpha (line.major ? 0.09f : 0.04f));
        g.drawVerticalLine (juce::roundToInt (freqToX (line.freq)), plot.getY(), plot.getBottom());
    }

    // Beschriftung: erst die wichtigen Linien, dann die anderen, ohne Ueberlappung
    std::vector<juce::Rectangle<float>> used;
    g.setColour (juce::Colours::grey);

    for (bool majorPass : { true, false })
        for (const auto& line : lines)
        {
            if (line.major != majorPass)
                continue;

            const juce::String text = formatAxisFreq (line.freq);
            const float w = juce::GlyphArrangement::getStringWidth (juce::FontOptions (11.0f), text) + 8.0f;
            const float x = freqToX (line.freq);
            juce::Rectangle<float> box (x - w * 0.5f, plot.getBottom() + 3.0f, w, 14.0f);
            box.setX (juce::jlimit (plot.getX() - 20.0f, plot.getRight() + 20.0f - w, box.getX()));

            bool overlaps = false;

            for (const auto& u : used)
                overlaps = overlaps || u.expanded (3.0f, 0.0f).intersects (box);

            if (overlaps)
                continue;

            used.push_back (box);
            g.drawText (text, box, juce::Justification::centred);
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
    drawFrequencyGrid (g);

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

    // ---- Range-Modus: Flaechen der Bereiche und Low/High Cut UNTER der Filterkurve,
    //      damit die Kurve (inkl. Cuts) immer sichtbar bleibt ----
    if (isRangeView())
    {
        drawRanges (g, false);
        drawCutShading (g);
    }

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
        // Etwas kraeftiger, damit Low/High Cut auch bei unruhiger (Spectral-)Dynamik gut zu sehen sind
        const float dashes[] { 5.0f, 3.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.5f).createDashedStroke (dashed, makeCurve (staticResponseDb), dashes, 2);

        g.setColour (curveColour.brighter (0.4f).withAlpha (0.85f));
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

    // ---- Range-Modus: Gain-Linien, Griffe und Grenzen ueber der Kurve ----
    if (isRangeView())
        drawRanges (g, true);

    // ---- Band-Punkte (verschiebbar) ----
    g.setFont (10.0f);

    const bool rangeView = isRangeView();

    for (int b : visibleSlots())
    {
        if (! isNodeVisible (b) || (rangeView && ! isCutSlot (b)))
            continue;

        const auto s = audioProcessor.getBandSettings (stage, b);
        const auto pos = nodePosition (b);
        const bool highlighted = (b == draggedBand || b == hoverBand || b == selectedBand);

        const float radius = highlighted ? 10.0f : 8.0f;
        const float alpha = s.on ? 1.0f : 0.3f;

        // Dynamik: Balken vom eingestellten Gain bis Gain + Range, Strich = momentane Position
        if (hasDynamics (s))
        {
            const float yEnd = juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (s.gain + s.range));
            const float yNow = juce::jlimit (plot.getY(), plot.getBottom(),
                                             eqDbToY (s.gain + audioProcessor.getDynamicGainDb (stage, b)));

            g.setColour (bandColour (b).withAlpha (0.35f));
            g.fillRoundedRectangle (juce::Rectangle<float> (pos.x - 2.0f, juce::jmin (pos.y, yEnd),
                                                            4.0f, std::abs (yEnd - pos.y)), 2.0f);

            g.setColour (bandColour (b));
            g.fillRoundedRectangle (pos.x - 7.0f, yNow - 1.5f, 14.0f, 3.0f, 1.5f);

            // Threshold-Anzeige nur fuer das ausgewaehlte Band, sonst wird es bei mehreren Baendern unuebersichtlich
            if (b == selectedBand)
                drawThreshold (g, b, pos);
        }

        // LFO-Modulation: Ring in der LFO-Farbe an der momentanen Position, mit Linie zum Punkt
        if (const auto mod = audioProcessor.getBandMod (stage, b); mod.isActive() && s.on)
        {
            std::array<BandSettings, numSlots> live;
            audioProcessor.getModulatedStageSettings (stage, live);
            const auto& m = live[(size_t) b];
            const float gainNow = isCutType (s.type) ? 0.0f : m.gain + audioProcessor.getDynamicGainDb (stage, b);
            const juce::Point<float> now { juce::jlimit (plot.getX(), plot.getRight(), freqToX (m.freq)),
                                           isCutType (s.type) ? pos.y : juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (gainNow)) };
            const auto lc = lfoColour (mod.firstLfo());

            g.setColour (lc.withAlpha (0.5f));
            g.drawLine (juce::Line<float> (pos, now), 1.2f);
            g.setColour (lc);
            g.drawEllipse (now.x - 6.0f, now.y - 6.0f, 12.0f, 12.0f, 2.0f);
        }

        g.setColour (bandColour (b).withAlpha (alpha));
        g.fillEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f);

        if (highlighted)
        {
            g.setColour (juce::Colours::white.withAlpha (alpha));
            g.drawEllipse (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f, 1.5f);
        }

        g.setColour (juce::Colours::black.withAlpha (alpha));
        g.drawText (slotLabel (b),
                    juce::Rectangle<float> (pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f),
                    juce::Justification::centred);
    }

    // ---- Legende (anklickbar) ----
    drawLegend (g);

    // ---- Anzeige von Frequenz und Gain beim Anfassen ----
    const int edge = draggedEdge >= 0 ? draggedEdge : hoverEdge;
    const int active = edge >= 0 ? -1 : (draggedBand >= 0 ? draggedBand : hoverBand);

    if (edge >= 0)
    {
        const float f = audioProcessor.getBandSettings (stage, edge).freq;
        const juce::String text = "Grenze " + formatFreq (f);
        juce::Rectangle<float> box (0.0f, 0.0f, 110.0f, 18.0f);
        box.setCentre (freqToX (f), plot.getY() + 46.0f);
        box.setX (juce::jlimit (plot.getX() + 2.0f, plot.getRight() - box.getWidth() - 2.0f, box.getX()));

        g.setColour (juce::Colours::black.withAlpha (0.75f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (juce::Colours::white);
        g.setFont (11.0f);
        g.drawText (text, box, juce::Justification::centred);
    }

    if (active >= 0)
    {
        const auto s = audioProcessor.getBandSettings (stage, active);
        const auto pos = nodePosition (active);

        juce::String text = isRangeView() && ! isCutSlot (active) ? juce::String() : formatFreq (s.freq);

        if (text.isEmpty())
            for (const auto& r : getRanges())
                if (r.slot == active)
                    text = formatAxisFreq (r.lo) + juce::String::fromUTF8 (" \xe2\x80\x93 ") + formatAxisFreq (r.hi) + " Hz";

        if (! isCutType (s.type))
            text << "   " << (s.gain > 0.0f ? "+" : "") << juce::String (s.gain, 1) << " dB";

        if (hasDynamics (s))
        {
            const float dyn = audioProcessor.getDynamicGainDb (stage, active);
            text << "   Dyn " << (dyn > 0.0f ? "+" : "") << juce::String (dyn, 1) << " dB";

            // Erkannter Pegel im Band, hilft beim Einstellen des Thresholds
            const float level = audioProcessor.getDetectedLevelDb (stage, active);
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

    if (item == legendZoom)    // daneben: Zoom ein/aus
        return { plot.getX() + 82.0f, y, 58.0f, h };

    if (item == legendZoomReset)   // nur bei aktivem Zoom: ganzen Bereich zeigen
        return isZoomed() ? juce::Rectangle<float> { plot.getX() + 144.0f, y, 40.0f, h } : juce::Rectangle<float>();

    return { item == legendPre ? xPost - w - gap : xPost, y, w, h };
}

int AnalyzerComponent::findLegendAt (juce::Point<float> position) const
{
    for (int item : { legendPre, legendPost, legendScale, legendZoom, legendZoomReset })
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
    if (item == legendZoom)
    {
        audioProcessor.zoomOn.store (! audioProcessor.zoomOn.load());
        updateResponse();
        repaint();
        return;
    }

    if (item == legendZoomReset)
    {
        setZoomRange (minFreq, maxFreq);
        return;
    }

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
    const auto s = audioProcessor.getBandSettings (stage, band);
    const float level = audioProcessor.getDetectedLevelDb (stage, band);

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

    // Zoom-Knopf: an = hell hinterlegt, daneben bei Bedarf "1:1" und ein kurzer Hinweis
    {
        const auto box = legendBounds (legendZoom);
        const bool on = audioProcessor.zoomOn.load();
        const bool hovered = (hoverLegend == legendZoom);

        g.setColour (on ? curveColour.withAlpha (hovered ? 0.45f : 0.32f)
                        : juce::Colours::black.withAlpha (hovered ? 0.55f : 0.35f));
        g.fillRoundedRectangle (box, 4.0f);

        g.setColour (on ? curveColour : juce::Colours::white.withAlpha (hovered ? 0.4f : 0.0f));
        g.drawRoundedRectangle (box, 4.0f, 1.0f);

        // Lupe
        const juce::Rectangle<float> lens (box.getX() + 6.0f, box.getCentreY() - 5.0f, 8.0f, 8.0f);
        g.setColour (juce::Colours::white.withAlpha (on ? 1.0f : 0.6f));
        g.drawEllipse (lens, 1.3f);
        g.drawLine (lens.getRight() - 1.0f, lens.getBottom() - 1.0f, lens.getRight() + 2.5f, lens.getBottom() + 2.5f, 1.5f);
        g.drawText ("Zoom", box.withTrimmedLeft (18.0f), juce::Justification::centred);

        if (isZoomed())
        {
            const auto reset = legendBounds (legendZoomReset);
            const bool resetHovered = (hoverLegend == legendZoomReset);

            g.setColour (juce::Colours::black.withAlpha (resetHovered ? 0.55f : 0.35f));
            g.fillRoundedRectangle (reset, 4.0f);

            if (resetHovered)
            {
                g.setColour (juce::Colours::white.withAlpha (0.4f));
                g.drawRoundedRectangle (reset, 4.0f, 1.0f);
            }

            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.drawText ("1:1", reset, juce::Justification::centred);
        }

        if (on && hoverLegend == legendZoom)
        {
            g.setColour (juce::Colours::white.withAlpha (0.55f));
            g.drawText ("Mausrad: zoomen   Ziehen: verschieben",
                        juce::Rectangle<float> (box.getRight() + 52.0f, box.getY(), 260.0f, box.getHeight()),
                        juce::Justification::centredLeft);
        }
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
    const auto s = audioProcessor.getBandSettings (stage, band);

    // Range-Modus: Griff in der Mitte des (sichtbaren Teils des) Bereichs
    if (isRangeView() && ! isCutSlot (band))
    {
        for (const auto& r : getRanges())
        {
            if (r.slot != band)
                continue;

            const float x0 = juce::jlimit (plot.getX(), plot.getRight(), freqToX (r.lo));
            const float x1 = juce::jlimit (plot.getX(), plot.getRight(), freqToX (r.hi));
            const float gain = r.enabled ? s.gain : 0.0f;
            return { 0.5f * (x0 + x1), juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (gain)) };
        }
    }

    const float x = juce::jlimit (plot.getX(), plot.getRight(), freqToX (s.freq));

    // Low Cut / High Cut haben keinen Gain: der Punkt sitzt auf der 0-dB-Linie
    const float y = isCutType (s.type)
                        ? eqDbToY (0.0f)
                        : juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (s.gain));

    return { x, y };
}

int AnalyzerComponent::findBandAt (juce::Point<float> position) const
{
    if (isRangeView())
    {
        // Low Cut / High Cut weiter als Punkte
        for (int slot : { lowCutSlot, highCutSlot })
            if (isNodeVisible (slot) && position.getDistanceFrom (nodePosition (slot)) <= nodeHitRadius)
                return slot;

        // Bereich: ueberall in seiner Breite, nahe an seiner Gain-Linie (oder am Griff)
        for (const auto& r : getRanges())
        {
            const float x0 = freqToX (r.lo), x1 = freqToX (r.hi);

            if (position.x < x0 || position.x >= x1 || ! plot.contains (position))
                continue;

            const auto handle = nodePosition (r.slot);

            if (std::abs (position.y - handle.y) <= rangeGrabDistance)
                return r.slot;
        }

        return -1;
    }

    int best = -1;
    float bestDistance = nodeHitRadius;

    for (int b : visibleSlots())
    {
        if (! isNodeVisible (b))
            continue;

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
    hoverEdge = findRangeEdgeAt (e.position);

    if (hoverEdge >= 0)
    {
        hoverBand = -1;
        hoverLegend = legendNone;
        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
        return;
    }

    hoverBand   = findBandAt (e.position);
    hoverLegend = hoverBand < 0 ? findLegendAt (e.position) : (int) legendNone;

    const bool canPan = hoverBand < 0 && hoverLegend == legendNone && audioProcessor.zoomOn.load()
                        && plot.contains (e.position);

    setMouseCursor (hoverBand >= 0 || hoverLegend != legendNone ? juce::MouseCursor::PointingHandCursor
                    : canPan                                    ? juce::MouseCursor::DraggingHandCursor
                                                                : juce::MouseCursor::NormalCursor);
}

void AnalyzerComponent::mouseExit (const juce::MouseEvent&)
{
    hoverBand = -1;
    hoverEdge = -1;
    hoverLegend = legendNone;
}

void AnalyzerComponent::mouseDown (const juce::MouseEvent& e)
{
    panning = false;
    draggedEdge = e.mods.isPopupMenu() ? -1 : findRangeEdgeAt (e.position);

    // Range-Modus: Grenze zwischen zwei Bereichen anfassen
    if (draggedEdge >= 0)
    {
        draggedBand = -1;
        edgeLimitLo = minFreq;
        edgeLimitHi = maxFreq;

        // Die Grenze darf nicht ueber die benachbarten Grenzen hinaus (Reihenfolge bleibt)
        for (const auto& r : getRanges())
        {
            if (r.slot != draggedEdge)
                continue;

            edgeLimitHi = r.hi;
        }

        for (const auto& r : getRanges())
            if (juce::exactlyEqual (r.hi, audioProcessor.getBandSettings (stage, draggedEdge).freq) && r.slot != draggedEdge)
                edgeLimitLo = r.lo;

        if (auto* p = getParam (draggedEdge, "freq"))
            p->beginChangeGesture();

        return;
    }

    draggedBand = findBandAt (e.position);

    // Rechtsklick: Menue (Band entfernen, Typ, hinzufuegen, Zoom zuruecksetzen)
    if (e.mods.isPopupMenu())
    {
        int band = draggedBand >= 0 ? draggedBand : findChipAt (e.position);
        draggedBand = -1;

        // Range-Modus: Rechtsklick irgendwo in einen Bereich (ausser zum Teilen: mit Shift)
        if (band < 0 && isRangeView() && plot.contains (e.position) && ! e.mods.isShiftDown())
            for (const auto& r : getRanges())
                if (freqAtX (e.position.x) >= r.lo && freqAtX (e.position.x) < r.hi)
                    band = r.slot;
        showContextMenu (e, band);
        return;
    }

    if (draggedBand < 0)
    {
        // Klick auf die Legende: Kurve ein-/ausblenden bzw. Log/Lin oder Zoom umschalten (Band-Punkte haben Vorrang)
        const int item = findLegendAt (e.position);

        if (item != legendNone)
            toggleTrack (item);
        else if (const int chip = findChipAt (e.position); chip >= 0)
            setSelectedBand (chip);   // Klick auf ein Info-Feld waehlt das Band aus
        else if (audioProcessor.zoomOn.load() && plot.contains (e.position))
        {
            // Freie Stelle bei aktivem Zoom: Ausschnitt verschieben
            panning = true;
            panStartMin = getViewMinFreq();
            panStartMax = getViewMaxFreq();
        }

        return;
    }

    setSelectedBand (draggedBand);

    const auto s = audioProcessor.getBandSettings (stage, draggedBand);
    dragOffset = nodePosition (draggedBand) - e.position;
    freqGestureActive = ! (isRangeView() && ! isCutSlot (draggedBand));   // Bereiche: nur Gain

    if (freqGestureActive)
        if (auto* p = getParam (draggedBand, "freq"))
            p->beginChangeGesture();

    gainGestureActive = ! isCutType (s.type);

    if (gainGestureActive)
        if (auto* p = getParam (draggedBand, "gain"))
            p->beginChangeGesture();
}

void AnalyzerComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (panning)
    {
        // Um die gezogene Strecke verschieben (in Log- bzw. Lin-Einheiten)
        const float shift = (float) e.getDistanceFromDragStartX() / plot.getWidth();

        if (isLinearView())
        {
            const float span = panStartMax - panStartMin;
            setZoomRange (panStartMin - shift * span, panStartMax - shift * span);
        }
        else
        {
            const float ratio = std::pow (panStartMax / panStartMin, shift);
            setZoomRange (panStartMin / ratio, panStartMax / ratio);
        }

        return;
    }

    if (draggedEdge >= 0)
    {
        // Etwas Abstand zu den Nachbargrenzen lassen
        const float freq = juce::jlimit (edgeLimitLo * 1.03f, edgeLimitHi / 1.03f, freqAtX (e.position.x));
        setParamValue (getParam (draggedEdge, "freq"), freq);
        return;
    }

    if (draggedBand < 0)
        return;

    const auto pos = e.position + dragOffset;

    if (freqGestureActive)
    {
        const float freq = juce::jlimit (minFreq, maxFreq, freqAtX (pos.x));
        setParamValue (getParam (draggedBand, "freq"), freq);
    }

    if (gainGestureActive)
    {
        float db = juce::jmap (pos.y, plot.getBottom(), plot.getY(), -eqRangeDb, eqRangeDb);
        db = juce::jlimit (-eqRangeDb, eqRangeDb, std::round (db * 10.0f) / 10.0f);
        setParamValue (getParam (draggedBand, "gain"), db);
    }
}

void AnalyzerComponent::mouseUp (const juce::MouseEvent& e)
{
    if (draggedEdge >= 0)
        if (auto* p = getParam (draggedEdge, "freq"))
            p->endChangeGesture();

    draggedEdge = -1;
    hoverEdge = findRangeEdgeAt (e.position);

    if (draggedBand >= 0)
    {
        if (freqGestureActive)
            if (auto* p = getParam (draggedBand, "freq"))
                p->endChangeGesture();

        if (gainGestureActive)
            if (auto* p = getParam (draggedBand, "gain"))
                p->endChangeGesture();
    }

    draggedBand = -1;
    panning = false;
    gainGestureActive = false;
    hoverBand = findBandAt (e.position);
    hoverLegend = hoverBand < 0 ? findLegendAt (e.position) : (int) legendNone;
}

void AnalyzerComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (findRangeEdgeAt (e.position) >= 0)
        return;

    const int band = findBandAt (e.position);

    // Doppelklick auf eine freie Stelle im Plot: neues Band an dieser Stelle
    if (band < 0)
    {
        if (plot.contains (e.position) && findLegendAt (e.position) == legendNone && ! e.mods.isPopupMenu())
            addBandAt (freqAtX (e.position.x),
                       juce::jmap (e.position.y, plot.getBottom(), plot.getY(), -eqRangeDb, eqRangeDb));

        return;
    }

    // Doppelklick auf einen Punkt: Band ein-/ausschalten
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
    float delta = wheel.deltaY;

    if (wheel.isReversed)
        delta = -delta;

    const int band = findBandAt (e.position);

    // Mausrad ueber einer freien Stelle bei aktivem Zoom: Frequenzachse zoomen
    if (band < 0)
    {
        if (audioProcessor.zoomOn.load() && plot.contains (e.position))
            zoomAround (e.position.x, std::exp (-delta * 1.5f));

        return;
    }

    // Mausrad ueber einem Punkt: Q aendern (Bereiche haben kein Q)
    if (isRangeView() && ! isCutSlot (band))
        return;

    auto* p = getParam (band, "q");

    if (p == nullptr)
        return;

    const float q = juce::jlimit (0.1f, 10.0f, audioProcessor.getBandSettings (stage, band).q * std::exp (delta * 1.2f));

    p->beginChangeGesture();
    setParamValue (p, q);
    p->endChangeGesture();
}

void AnalyzerComponent::showContextMenu (const juce::MouseEvent& e, int band)
{
    enum { idToggle = 1, idRemove, idAdd, idZoomReset, idZoomToggle, idSmooth, idTypeBase = 100 };

    juce::PopupMenu menu;
    const float clickFreq = freqAtX (e.position.x);
    const float clickGain = juce::jmap (e.position.y, plot.getBottom(), plot.getY(), -eqRangeDb, eqRangeDb);

    if (band >= 0)
    {
        const auto s = audioProcessor.getBandSettings (stage, band);
        const bool rangeView = isRangeView();
        const juce::String name = band == lowCutSlot  ? juce::String ("Low Cut")
                                : band == highCutSlot ? juce::String ("High Cut")
                                : rangeView           ? "Bereich " + slotLabel (band)
                                                      : "Band " + slotLabel (band);
        menu.addSectionHeader (name);
        menu.addItem (idToggle, s.on ? "Ausschalten" : "Einschalten");

        if (rangeView && ! isCutSlot (band))
        {
            menu.addItem (idSmooth, juce::String::fromUTF8 ("Smooth (weicher \xc3\x9c" "bergang)"), true, rangeSmooth (band));
            menu.addSeparator();
            menu.addItem (idRemove, "Bereich entfernen", audioProcessor.getNumUsedBands (stage) > 1);
        }
        else if (! isCutSlot (band))
        {
            juce::PopupMenu types;
            const auto names = bandTypeNames();

            for (int t : { (int) typePeak, (int) typeLowShelf, (int) typeHighShelf })
                types.addItem (idTypeBase + t, names[t], true, s.type == t);

            menu.addSubMenu ("Typ", types);
            menu.addSeparator();
            menu.addItem (idRemove, "Band entfernen");
        }
    }
    else
    {
        const bool full = audioProcessor.getNumUsedBands (stage) >= maxBands;
        const juce::String what = isRangeView() ? "Bereich hier teilen" : "Band hier hinzufuegen";
        menu.addItem (idAdd, full ? what + " (alle " + juce::String (maxBands) + " belegt)"
                                  : what + " (" + formatFreq (clickFreq) + ")",
                      ! full && plot.contains (e.position));
    }

    menu.addSeparator();
    menu.addItem (idZoomToggle, "Zoom", true, audioProcessor.zoomOn.load());
    menu.addItem (idZoomReset, "Zoom zuruecksetzen", isZoomed());

    juce::Component::SafePointer<AnalyzerComponent> safeThis (this);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                  .withTargetScreenArea ({ e.getScreenX(), e.getScreenY(), 1, 1 }),
                        [safeThis, band, clickFreq, clickGain] (int result)
    {
        if (safeThis == nullptr || result == 0)
            return;

        auto& self = *safeThis;

        if (result == idToggle)
        {
            if (auto* p = self.getParam (band, "on"))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->getValue() >= 0.5f ? 0.0f : 1.0f);
                p->endChangeGesture();
            }
        }
        else if (result == idRemove)       self.removeBand (band);
        else if (result == idSmooth)
        {
            if (auto* p = self.getParam (band, "smooth"))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->getValue() >= 0.5f ? 0.0f : 1.0f);
                p->endChangeGesture();
            }
        }
        else if (result == idAdd)          self.addBandAt (clickFreq, clickGain);
        else if (result == idZoomToggle)   self.toggleTrack (legendZoom);
        else if (result == idZoomReset)    self.setZoomRange (minFreq, maxFreq);
        else if (result >= idTypeBase)
        {
            if (auto* p = self.getParam (band, "type"))
            {
                p->beginChangeGesture();
                setParamValue (p, (float) (result - idTypeBase));
                p->endChangeGesture();
            }
        }

        self.repaint();
    });
}

//==============================================================================
bool AnalyzerComponent::rangeSmooth (int slot) const
{
    if (auto* p = getParam (slot, "smooth"))
        return p->getValue() >= 0.5f;

    return false;
}

void AnalyzerComponent::cutLimits (float& lo, float& hi) const
{
    // Bereich, in dem Low Cut / High Cut (falls an) noch nicht wirken
    lo = plot.getX();
    hi = plot.getRight();

    const auto lc = audioProcessor.getBandSettings (stage, lowCutSlot);
    const auto hc = audioProcessor.getBandSettings (stage, highCutSlot);

    if (lc.on)
        lo = juce::jlimit (plot.getX(), plot.getRight(), freqToX (lc.freq));

    if (hc.on)
        hi = juce::jlimit (plot.getX(), plot.getRight(), freqToX (hc.freq));
}

void AnalyzerComponent::drawCutShading (juce::Graphics& g) const
{
    // Range-Modus: was Low Cut / High Cut wegschneiden, wird abgedunkelt (mit weichem Rand),
    // so sieht man die Cuts auch hinter den farbigen Bereichen
    float lo = 0.0f, hi = 0.0f;
    cutLimits (lo, hi);

    const auto shade = juce::Colours::black.withAlpha (0.45f);
    const float fade = 24.0f;

    if (lo > plot.getX())
    {
        g.setColour (shade);
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (plot.getX(), plot.getY(), juce::jmax (plot.getX(), lo - fade), plot.getBottom()));
        g.setGradientFill (juce::ColourGradient (shade, lo - fade, 0.0f, shade.withAlpha (0.0f), lo, 0.0f, false));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmax (plot.getX(), lo - fade), plot.getY(), lo, plot.getBottom()));
    }

    if (hi < plot.getRight())
    {
        g.setColour (shade);
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (plot.getRight(), hi + fade), plot.getY(), plot.getRight(), plot.getBottom()));
        g.setGradientFill (juce::ColourGradient (shade.withAlpha (0.0f), hi, 0.0f, shade, hi + fade, 0.0f, false));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (hi, plot.getY(), juce::jmin (plot.getRight(), hi + fade), plot.getBottom()));
    }
}

void AnalyzerComponent::drawRanges (juce::Graphics& g, bool foreground) const
{
    const float zeroY = eqDbToY (0.0f);
    const auto ranges = getRanges();

    // Gain-Flaeche und -Linie enden dort, wo Low Cut / High Cut einsetzen
    float cutLo = 0.0f, cutHi = 0.0f;
    cutLimits (cutLo, cutHi);

    for (const auto& r : ranges)
    {
        const auto s = audioProcessor.getBandSettings (stage, r.slot);
        const auto colour = bandColour (r.slot);
        const bool highlighted = (r.slot == draggedBand || r.slot == hoverBand || r.slot == selectedBand);
        const float alpha = r.enabled ? 1.0f : 0.35f;

        const float x0 = juce::jmax (plot.getX(), freqToX (r.lo));
        const float x1 = juce::jmin (plot.getRight(), freqToX (r.hi));

        if (x1 <= x0)
            continue;

        const auto handle = nodePosition (r.slot);
        const float g0 = juce::jmax (x0, cutLo), g1 = juce::jmin (x1, cutHi);

        if (! foreground)
        {
            // Flaeche zwischen 0 dB und Gain des Bereichs, ausgewaehlter Bereich leicht hinterlegt
            g.setColour (colour.withAlpha ((highlighted ? 0.07f : 0.03f) * alpha));
            g.fillRect (juce::Rectangle<float> (x0, plot.getY(), x1 - x0, plot.getHeight()));

            if (g1 > g0)
            {
                g.setColour (colour.withAlpha ((highlighted ? 0.28f : 0.16f) * alpha));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (g0, juce::jmin (zeroY, handle.y), g1, juce::jmax (zeroY, handle.y)));
            }

            continue;
        }

        // Gain-Linie des Bereichs (nur, wo kein Cut wirkt; dort zeigt die Kurve den echten Verlauf)
        if (g1 - g0 > 4.0f)
        {
            g.setColour (colour.withAlpha ((highlighted ? 1.0f : 0.75f) * alpha));
            g.fillRect (juce::Rectangle<float> (g0 + 2.0f, handle.y - 1.5f, g1 - g0 - 4.0f, 3.0f));
        }

        // Dynamik: Balken vom Gain bis Gain + Range, Strich = momentane Position (wie bei Punkten)
        if (r.enabled && hasDynamics (s))
        {
            const float yEnd = juce::jlimit (plot.getY(), plot.getBottom(), eqDbToY (s.gain + s.range));
            const float yNow = juce::jlimit (plot.getY(), plot.getBottom(),
                                             eqDbToY (s.gain + audioProcessor.getDynamicGainDb (stage, r.slot)));

            g.setColour (colour.withAlpha (0.35f));
            g.fillRoundedRectangle (juce::Rectangle<float> (handle.x - 2.0f, juce::jmin (handle.y, yEnd),
                                                            4.0f, std::abs (yEnd - handle.y)), 2.0f);
            g.setColour (colour);
            g.fillRoundedRectangle (handle.x - 9.0f, yNow - 1.5f, 18.0f, 3.0f, 1.5f);

            if (r.slot == selectedBand)
                drawThreshold (g, r.slot, handle);
        }

        // Griff in der Mitte (Nummer des Bereichs)
        const float radius = highlighted ? 10.0f : 8.0f;
        g.setColour (colour.withAlpha (alpha));
        g.fillRoundedRectangle (handle.x - radius - 3.0f, handle.y - radius, (radius + 3.0f) * 2.0f, radius * 2.0f, radius);

        if (highlighted)
        {
            g.setColour (juce::Colours::white.withAlpha (alpha));
            g.drawRoundedRectangle (handle.x - radius - 3.0f, handle.y - radius, (radius + 3.0f) * 2.0f, radius * 2.0f, radius, 1.5f);
        }

        g.setColour (juce::Colours::black.withAlpha (alpha));
        g.setFont (10.0f);
        g.drawText (slotLabel (r.slot), juce::Rectangle<float> (handle.x - radius, handle.y - radius, radius * 2.0f, radius * 2.0f),
                    juce::Justification::centred);
    }

    if (! foreground)
        return;

    // Grenzen: senkrechte Linien zum Verschieben. Weiche Uebergaenge ("Smooth") gestrichelt.
    for (const auto& r : ranges)
    {
        if (r.lowest)
            continue;

        const float x = freqToX (r.lo);

        if (x < plot.getX() || x > plot.getRight())
            continue;

        const bool active = (r.slot == draggedEdge || r.slot == hoverEdge);
        bool smooth = rangeSmooth (r.slot);

        for (const auto& below : ranges)
            if (juce::exactlyEqual (below.hi, r.lo) && below.slot != r.slot)
                smooth = smooth || rangeSmooth (below.slot);

        g.setColour (juce::Colours::white.withAlpha (active ? 0.9f : 0.4f));

        if (smooth)
        {
            const float dashes[] { 5.0f, 4.0f };
            g.drawDashedLine (juce::Line<float> (x, plot.getY(), x, plot.getBottom()), dashes, 2, active ? 2.0f : 1.2f);
        }
        else
        {
            g.fillRect (juce::Rectangle<float> (x - (active ? 1.0f : 0.5f), plot.getY(), active ? 2.0f : 1.0f, plot.getHeight()));
        }

        // Griff unten
        g.fillRoundedRectangle (x - 4.0f, plot.getBottom() - 46.0f, 8.0f, 20.0f, 3.0f);
    }
}
