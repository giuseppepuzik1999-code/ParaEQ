#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SpectralDynamics.h"
#include "InstanceRegistry.h"

namespace
{
    // Startwerte der Baender: die ersten drei (Low Shelf, Peak, High Shelf) sind beim Einfuegen
    // da, alle mit 0 dB Gain. Spaeter hinzugefuegte Baender bekommen Frequenz und Typ beim Hinzufuegen.
    float defaultFreqForBand (int band)
    {
        switch (band)
        {
            case 0:  return 100.0f;
            case 1:  return 1000.0f;
            case 2:  return 8000.0f;
            default: return 1000.0f;
        }
    }

    int defaultTypeForBand (int band)
    {
        if (band == 0) return typeLowShelf;
        if (band == 2) return typeHighShelf;
        return typePeak;
    }
}

//==============================================================================
void computeBandStages (const BandSettings& s, double sampleRate, BandStages& result, float gainOffsetDb)
{
    // Analog-angepasster Entwurf (siehe FilterDesign.h), kommt ohne Speicherallokation aus
    result.numStages = 0;

    const double gainDb = (double) s.gain + (double) gainOffsetDb;
    const double freq   = juce::jlimit (20.0, sampleRate * 0.49, (double) s.freq);
    const double q      = juce::jmax (0.05, (double) s.q);
    const int    order  = slopeOrders[(size_t) juce::jlimit (0, numSlopes - 1, s.slopeIndex)];

    // Peak: immer ein Biquad (12 dB/Oktave), die Ordnung hat hier keine Wirkung
    if (s.type == typePeak)
    {
        result.add (FilterDesign::peak (sampleRate, freq, q, gainDb));
        return;
    }

    // Shelf hoeherer Ordnung (Holters/Zoelzer): die Ordnung macht den Uebergang steiler
    if (s.type == typeLowShelf || s.type == typeHighShelf)
    {
        FilterDesign::addShelf (result, sampleRate, freq, gainDb, order, q, s.type == typeHighShelf);
        return;
    }

    // Low Cut (Hochpass) / High Cut (Tiefpass): Butterworth-Kaskade. Der Q-Regler (in der
    // Oberflaeche "Reso") wirkt auf die Stufe mit der staerksten Resonanz: q = 0.71 (flatCutQ)
    // ergibt genau den Butterworth-Verlauf (-3 dB bei freq) ohne Ueberhoehung, groessere Werte
    // unabhaengig von der Flankensteilheit etwa die Spitze aus resonancePeakDb().
    FilterDesign::addCut (result, sampleRate, freq, order, q / (double) flatCutQ, s.type == typeLowCut);
}

void makeSidechainCoeffs (const BandSettings& s, double sampleRate, StageCoeffs& first, StageCoeffs& second)
{
    using Coeffs = juce::dsp::IIR::ArrayCoefficients<double>;

    auto limitFreq = [sampleRate] (float f) { return juce::jlimit (20.0f, (float) (sampleRate * 0.49), f); };
    second = StageCoeffs();   // ohne Wirkung

    if (s.rangeMode)
    {
        // Bereich: alles zwischen unterer und oberer Grenze
        first = s.rangeLo > 0.0f ? StageCoeffs::fromArray (Coeffs::makeHighPass (sampleRate, limitFreq (s.rangeLo), flatCutQ))
                                 : StageCoeffs();
        second = s.rangeHi > 0.0f ? StageCoeffs::fromArray (Coeffs::makeLowPass (sampleRate, limitFreq (s.rangeHi), flatCutQ))
                                  : StageCoeffs();
        return;
    }

    const float freq = limitFreq (s.freq);

    if (s.type == typeLowShelf)
        first = StageCoeffs::fromArray (Coeffs::makeLowPass (sampleRate, freq, flatCutQ));
    else if (s.type == typeHighShelf)
        first = StageCoeffs::fromArray (Coeffs::makeHighPass (sampleRate, freq, flatCutQ));
    else
        // Bandpass mit 0 dB in der Mitte: je hoeher Q, desto schmaler der erkannte Bereich
        first = StageCoeffs::fromArray (Coeffs::makeBandPass (sampleRate, freq, juce::jmax (0.1f, s.q)));
}

//==============================================================================
namespace
{
    // Low Shelf an einer Bereichsgrenze: Butterworth-artiges Shelf hoeherer Ordnung
    // (Holters/Zoelzer, gleicher Entwurf wie die Shelf-Baender): Ordnung 4 = steil (ca. 1/2 Oktave
    // Uebergang), Ordnung 1 = "Smooth" (mehrere Oktaven). Die Grenzfrequenz liegt immer genau beim
    // halben Gain (in dB), egal wie gross der Gain ist.
    void addRangeShelf (BandStages& result, float freq, float gainDb, bool smooth, double sampleRate)
    {
        const double f = juce::jlimit (10.0, sampleRate * 0.45, (double) freq);
        FilterDesign::addShelf (result, sampleRate, f, (double) gainDb, smooth ? smoothShelfOrder : rangeShelfOrder,
                                0.70710678118654752440, false);
    }

    void addBroadbandGain (BandStages& result, float gainDb)
    {
        if (result.numStages < maxStages)
        {
            StageCoeffs c;
            c.b0 = juce::Decibels::decibelsToGain (gainDb);
            result.stages[(size_t) result.numStages++] = c;
        }
    }
}

int sortRanges (const std::array<BandSettings, numSlots>& settings, std::array<int, maxBands>& order)
{
    int n = 0;

    for (int b = 0; b < maxBands; ++b)
        if (settings[(size_t) b].on)
            order[(size_t) n++] = b;

    std::stable_sort (order.begin(), order.begin() + n, [&settings] (int x, int y)
    {
        return settings[(size_t) x].freq < settings[(size_t) y].freq;
    });

    return n;
}

void computeRangeShapeStages (const BandSettings& s, double sampleRate, BandStages& result, float gainDb)
{
    // gainDb unterhalb der oberen Grenze, darunter an der unteren Grenze wieder auf 0 dB
    result.numStages = 0;

    if (s.rangeHi > 0.0f)
        addRangeShelf (result, s.rangeHi, gainDb, s.smoothHi, sampleRate);
    else
        addBroadbandGain (result, gainDb);

    if (s.rangeLo > 0.0f)
        addRangeShelf (result, s.rangeLo, -gainDb, s.smoothLo, sampleRate);
}

void computeStageFilters (const std::array<BandSettings, numSlots>& settings,
                          const std::array<float, numSlots>& dynDb, double sampleRate,
                          std::array<BandStages, numSlots>& result)
{
    const bool rangeMode = settings[0].rangeMode;

    for (int b = 0; b < numSlots; ++b)
    {
        result[(size_t) b].numStages = 0;

        if (settings[(size_t) b].on && (isCutSlot (b) || ! rangeMode))
            computeBandStages (settings[(size_t) b], sampleRate, result[(size_t) b], dynDb[(size_t) b]);
    }

    if (! rangeMode)
        return;

    // Range-Modus: unterster Bereich bekommt den breitbandigen Gain (= Gain des obersten
    // Bereichs), jeder weitere ein Low Shelf an seiner unteren Grenze mit dem Unterschied
    // zum Bereich darunter. Zusammen ergibt das in jedem Bereich genau dessen Gain.
    std::array<int, maxBands> order {};
    const int n = sortRanges (settings, order);

    if (n == 0)
        return;

    auto gainOf = [&] (int p)
    {
        const int b = order[(size_t) p];
        return settings[(size_t) b].gain + dynDb[(size_t) b];
    };

    addBroadbandGain (result[(size_t) order[0]], gainOf (n - 1));

    for (int p = 1; p < n; ++p)
    {
        const auto& s = settings[(size_t) order[(size_t) p]];
        addRangeShelf (result[(size_t) order[(size_t) p]], s.freq, gainOf (p - 1) - gainOf (p), s.smoothLo, sampleRate);
    }
}

//==============================================================================
void assignRangeBounds (std::array<BandSettings, numSlots>& settings)
{
    std::array<int, maxBands> order {};
    const int n = sortRanges (settings, order);

    for (int p = 0; p < n; ++p)
    {
        auto& s = settings[(size_t) order[(size_t) p]];
        const auto* below = p > 0     ? &settings[(size_t) order[(size_t) p - 1]] : nullptr;
        const auto* above = p < n - 1 ? &settings[(size_t) order[(size_t) p + 1]] : nullptr;

        s.rangeLo  = below != nullptr ? s.freq : 0.0f;
        s.rangeHi  = above != nullptr ? above->freq : 0.0f;
        s.smoothLo = below != nullptr && (s.smooth || below->smooth);
        s.smoothHi = above != nullptr && (s.smooth || above->smooth);
    }
}

//==============================================================================
namespace
{
    // Einstellungen, die sich nicht gleitend aendern lassen (anderer Filteraufbau bzw. anderes
    // Verhalten). Sie springen, die Filter werden dann uebergeblendet.
    bool sameStructureSettings (const BandSettings& a, const BandSettings& b)
    {
        return a.on == b.on && a.type == b.type && a.slopeIndex == b.slopeIndex && a.spectral == b.spectral
            && a.rangeMode == b.rangeMode && a.smooth == b.smooth;
    }

    // Gleicher Aufbau der Filter eines Bands (Anzahl und Art der Stufen)? Wenn nicht, wird
    // uebergeblendet, statt die Filterzustaende mitten im Signal umzudeuten.
    bool sameFilterStructure (const BandSettings& a, const BandSettings& b, bool cutSlot)
    {
        if (a.on != b.on)
            return false;

        if (! a.on)
            return true;

        if (a.rangeMode != b.rangeMode || a.spectral != b.spectral)
            return false;

        // Bereich: unterster (breitbandiger Gain) oder Shelf an der unteren Grenze (steil/weich)
        if (a.rangeMode && ! cutSlot)
            return (a.rangeLo > 0.0f) == (b.rangeLo > 0.0f) && a.smoothLo == b.smoothLo;

        return a.type == b.type && a.slopeIndex == b.slopeIndex;
    }

    bool sameMod (const BandMod& a, const BandMod& b)
    {
        for (int t = 0; t < numModTargets; ++t)
            if (a.lfo[(size_t) t] != b.lfo[(size_t) t] || ! juce::exactlyEqual (a.depth[(size_t) t], b.depth[(size_t) t]))
                return false;

        return true;
    }

    // Ein Schritt der Glaettung: value bewegt sich um den Anteil coeff zum Ziel und erreicht es in
    // dessen Naehe genau. Liefert true, wenn das Ziel erreicht ist.
    bool glideLinear (float& value, float target, double coeff, float tolerance)
    {
        if (std::abs (target - value) <= tolerance)
        {
            value = target;
            return true;
        }

        value = (float) ((double) value + coeff * ((double) target - (double) value));
        return false;
    }

    // Wie glideLinear, aber im logarithmischen Mass (Frequenz in Oktaven, Q als Verhaeltnis)
    bool glideLog (float& value, float target, double coeff, double tolerance)
    {
        if (! (value > 0.0f) || ! (target > 0.0f))
        {
            value = target;
            return true;
        }

        const double ratio = std::log ((double) target / (double) value);

        if (std::abs (ratio) <= tolerance)
        {
            value = target;
            return true;
        }

        value = (float) ((double) value * std::exp (coeff * ratio));
        return false;
    }

    // Verlauf beim Ueber-, Ein- und Ausblenden (Anteil 0..1 -> Gewicht 0..1): weich beginnend und
    // endend (Smoothstep). Ein linearer Verlauf hat an Anfang und Ende Knicke, die man bei tiefen
    // Toenen als leises Klicken hoert; die Gewichte von alt und neu ergeben weiterhin zusammen 1.
    inline float fadeCurve (float x) noexcept
    {
        return x * x * (3.0f - 2.0f * x);
    }

    // Filterstufen eines Bands auf einen Abschnitt anwenden
    inline void runStages (std::array<Biquad, maxStages>& filters, const BandStages& bs, float* data, int len) noexcept
    {
        for (int si = 0; si < bs.numStages; ++si)
        {
            auto& filter = filters[(size_t) si];
            const auto& c = bs.stages[(size_t) si];

            for (int i = 0; i < len; ++i)
                data[i] = filter.process (data[i], c);
        }
    }

    // Neue Koeffizienten gleiten ueber so viele Samples (statt zu springen)
    constexpr int coeffRampLength = Dynamics::blockSize;

    // Zwischenstand zweier Koeffizientensaetze gleicher Stufenzahl (t = 0: from, t = 1: to)
    inline StageCoeffs lerpCoeffs (const StageCoeffs& a, const StageCoeffs& b, double t) noexcept
    {
        return { a.b0 + t * (b.b0 - a.b0), a.b1 + t * (b.b1 - a.b1), a.b2 + t * (b.b2 - a.b2),
                 a.a1 + t * (b.a1 - a.a1), a.a2 + t * (b.a2 - a.a2) };
    }

    // Wie runStages, aber die Koeffizienten gleiten linear von "from" nach "to": done Samples des
    // Gleitens sind schon vorbei, insgesamt dauert es coeffRampLength Samples (auch ueber mehrere
    // Abschnitte und Audio-Bloecke hinweg). Ohne das springen sie beim Gleiten, mit LFO oder
    // Dynamik alle Dynamics::blockSize Samples, das ergibt ein leises Zirpen bei 48000/16 = 3 kHz
    // ("Zippern"). Beide Saetze sind stabil, und das Stabilitaetsgebiet (a1, a2) eines Biquads ist
    // ein Dreieck, also konvex: auch jeder Zwischenschritt ist stabil. Gleiche Stufenzahl noetig.
    inline void runStagesRamped (std::array<Biquad, maxStages>& filters, const BandStages& from, const BandStages& to,
                                 float* data, int len, int done) noexcept
    {
        const int rampSamples = juce::jlimit (0, len, coeffRampLength - done);

        for (int si = 0; si < to.numStages; ++si)
        {
            auto& filter = filters[(size_t) si];
            const auto& a = from.stages[(size_t) si];
            const auto& b = to.stages[(size_t) si];

            for (int i = 0; i < rampSamples; ++i)
            {
                const int pos = done + i + 1;

                if (pos >= coeffRampLength)
                    data[i] = filter.process (data[i], b);   // letztes Sample genau auf dem Ziel
                else
                    data[i] = filter.process (data[i], lerpCoeffs (a, b, (double) pos / (double) coeffRampLength));
            }

            for (int i = rampSamples; i < len; ++i)
                data[i] = filter.process (data[i], b);
        }
    }
}

//==============================================================================
namespace
{
    // Reproduzierbarer Zufallswert (-1..+1) fuer eine Periode: gleiche Periode = gleicher Wert,
    // dadurch laeuft Sample & Hold mit Tempo-Sync bei jedem Abspielen gleich
    float hashRandom (juce::int64 cycle, int seed)
    {
        auto x = (juce::uint32) (cycle & 0xffffffff) ^ ((juce::uint32) seed * 0x9e3779b9u);
        x ^= x >> 16; x *= 0x7feb352du;
        x ^= x >> 15; x *= 0x846ca68bu;
        x ^= x >> 16;
        return (float) ((double) x / 4294967295.0 * 2.0 - 1.0);
    }
}

float lfoShapeValue (int shape, double cycles, int seed)
{
    const double whole = std::floor (cycles);
    const float p = (float) (cycles - whole);   // Phase 0..1

    switch (shape)
    {
        case lfoTriangle:   return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
        case lfoSawUp:      return 2.0f * p - 1.0f;
        case lfoSawDown:    return 1.0f - 2.0f * p;
        case lfoSquare:     return p < 0.5f ? 1.0f : -1.0f;
        case lfoSampleHold: return hashRandom ((juce::int64) whole, seed);
        case lfoRandom:
        {
            const float a = hashRandom ((juce::int64) whole, seed);
            const float b = hashRandom ((juce::int64) whole + 1, seed);
            const float t = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * p);
            return a + (b - a) * t;
        }
        case lfoSine:
        default:            return std::sin (juce::MathConstants<float>::twoPi * p);
    }
}

const juce::NormalisableRange<float>& modTargetRange (int target)
{
    // Gleiche Bereiche wie die Parameter in createLayout (die benutzen diese Funktion)
    static const juce::NormalisableRange<float> freq (20.0f, 20000.0f, 0.01f, 0.3f);
    static const juce::NormalisableRange<float> gain (-18.0f, 18.0f, 0.1f);
    static const juce::NormalisableRange<float> q (0.1f, 10.0f, 0.01f, 0.5f);
    static const juce::NormalisableRange<float> thresh (Dynamics::minThreshDb, Dynamics::maxThreshDb, 0.1f);
    static const juce::NormalisableRange<float> range (-Dynamics::maxRangeDb, Dynamics::maxRangeDb, 0.1f, Dynamics::rangeSkew, true);

    switch (target)
    {
        case modGain:   return gain;
        case modQ:      return q;
        case modThresh: return thresh;
        case modRange:  return range;
        case modFreq:
        default:        return freq;
    }
}

const juce::NormalisableRange<float>& lfoRateRange()
{
    static const juce::NormalisableRange<float> range = []
    {
        juce::NormalisableRange<float> r (LfoLimits::minRateHz, LfoLimits::maxRateHz, 0.001f);
        r.setSkewForCentre (1.0f);
        return r;
    }();

    return range;
}

void applyModulation (std::array<BandSettings, numSlots>& settings, const std::array<BandMod, numSlots>& mods,
                      const std::array<float, numModSources>& sourceValues)
{
    bool freqModulated = false;

    // Range-Modus: Reihenfolge der Bereiche vor der Modulation (die Grenzen duerfen sich durch
    // den LFO nicht ueberholen, sonst wechseln die Filter mitten im Klang ihre Aufgabe)
    const bool rangeMode = settings[0].rangeMode;
    std::array<int, maxBands> order {};
    std::array<float, maxBands> baseFreq {};
    const int numRanges = rangeMode ? sortRanges (settings, order) : 0;

    for (int p = 0; p < numRanges; ++p)
        baseFreq[(size_t) p] = settings[(size_t) order[(size_t) p]].freq;

    for (int b = 0; b < numSlots; ++b)
    {
        const auto& m = mods[(size_t) b];
        auto& s = settings[(size_t) b];

        if (! s.on || ! m.isActive())
            continue;

        for (int t = 0; t < numModTargets; ++t)
        {
            if (! m.modulates (t) || ! slotHasModTarget (b, t))
                continue;

            // LFO: -1..+1 (um den Grundwert), Makro: 0..1 (vom Grundwert aus in Richtung der Tiefe)
            const float lfo = sourceValues[(size_t) juce::jlimit (0, numModSources - 1, m.lfo[(size_t) t])];

            float* value = t == modFreq   ? &s.freq
                         : t == modGain   ? &s.gain
                         : t == modQ      ? &s.q
                         : t == modThresh ? &s.thresh
                                          : &s.range;

            const auto& range = modTargetRange (t);
            const float norm = juce::jlimit (0.0f, 1.0f, range.convertTo0to1 (*value) + m.depth[(size_t) t] * lfo);
            *value = range.convertFrom0to1 (norm);
            freqModulated = freqModulated || t == modFreq;
        }
    }

    // Range-Modus: Grenze bleibt zwischen den (eingestellten) Grenzen der Nachbarn, danach
    // gelten die verschobenen Grenzen auch fuer die Nachbarbereiche
    if (freqModulated && rangeMode)
    {
        for (int p = 1; p < numRanges; ++p)
        {
            auto& f = settings[(size_t) order[(size_t) p]].freq;
            const float lo = baseFreq[(size_t) p - 1] * 1.02f;
            const float hi = p + 1 < numRanges ? baseFreq[(size_t) p + 1] / 1.02f : 20000.0f;
            f = lo < hi ? juce::jlimit (lo, hi, f) : baseFreq[(size_t) p];
        }

        assignRangeBounds (settings);
    }
}

//==============================================================================
EQAudioProcessor::EQAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createLayout())
{
    for (int k = 0; k < maxEqStages; ++k)
    {
        auto& st = *(stages[(size_t) k] = std::make_unique<Stage>());
        st.index = k;
        st.spectral = std::make_unique<SpectralDynamics>();
        st.onParam = apvts.getRawParameterValue (stageOnId (k));
        st.modeParam = apvts.getRawParameterValue (stageModeId (k));

        for (int b = 0; b < numSlots; ++b)
        {
            auto& p = st.params[(size_t) b];
            p.on    = apvts.getRawParameterValue (paramId (k, b, "on"));
            p.slope = apvts.getRawParameterValue (paramId (k, b, "slope"));
            p.freq  = apvts.getRawParameterValue (paramId (k, b, "freq"));
            p.q     = apvts.getRawParameterValue (paramId (k, b, "q"));

            // Low Cut / High Cut haben nur on, freq, slope, q
            if (! isCutSlot (b))
            {
                p.used  = apvts.getRawParameterValue (paramId (k, b, "used"));
                p.type  = apvts.getRawParameterValue (paramId (k, b, "type"));
                p.gain  = apvts.getRawParameterValue (paramId (k, b, "gain"));
                p.thresh = apvts.getRawParameterValue (paramId (k, b, "thresh"));
                p.range  = apvts.getRawParameterValue (paramId (k, b, "range"));
                p.attack  = apvts.getRawParameterValue (paramId (k, b, "attack"));
                p.release = apvts.getRawParameterValue (paramId (k, b, "release"));
                p.spectral = apvts.getRawParameterValue (paramId (k, b, "spectral"));
                p.smooth = apvts.getRawParameterValue (paramId (k, b, "smooth"));
            }

            p.lfo = apvts.getRawParameterValue (modSourceId (k, b));

            for (int t = 0; t < numModTargets; ++t)
                if (slotHasModTarget (b, t))
                {
                    p.depth[(size_t) t]  = apvts.getRawParameterValue (modDepthId (k, b, t));
                    p.source[(size_t) t] = apvts.getRawParameterValue (modTargetSourceId (k, b, t));
                }

            st.levelDisplay[(size_t) b].store (-100.0f);   // noch kein Signal erkannt
        }
    }

    // Parameterlisten pro EQ in gleicher Reihenfolge (Kopieren/Verschieben von EQs).
    // Die Parameter von EQ 1 haben kein Praefix, deshalb wird ueber die IDs von EQ 1 gegangen
    // und fuer EQ 2.. das Praefix davorgesetzt.
    for (auto* param : getParameters())
    {
        auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param);

        if (rp == nullptr)
            continue;

        const auto id = rp->getParameterID();
        const bool stageParam = id.startsWith ("eq1_");   // eq1_on, eq1_mode
        const bool belongsToStage1 = stageParam || id.startsWith ("lc_") || id.startsWith ("hc_")
                                  || (id.startsWith ("b") && id.containsChar ('_'));

        if (! belongsToStage1)
            continue;

        for (int k = 0; k < maxEqStages; ++k)
        {
            const auto stageId = stageParam ? "eq" + juce::String (k + 1) + id.fromFirstOccurrenceOf ("eq1", false, false)
                                            : stagePrefix (k) + id;

            if (auto* sp = apvts.getParameter (stageId))
                stages[(size_t) k]->allParams.push_back (sp);
            else
                jassertfalse;
        }
    }

    outGainParam   = apvts.getRawParameterValue (ParamIDs::outGain);
    rtaPreParam    = apvts.getRawParameterValue (ParamIDs::rtaPre);
    rtaPostParam   = apvts.getRawParameterValue (ParamIDs::rtaPost);
    eqCountParam   = apvts.getRawParameterValue (ParamIDs::eqCount);

    for (int l = 0; l < numLfos; ++l)
    {
        auto& lp = lfoParams[(size_t) l];
        lp.shape = apvts.getRawParameterValue (lfoParamId (l, "shape"));
        lp.rate  = apvts.getRawParameterValue (lfoParamId (l, "rate"));
        lp.sync  = apvts.getRawParameterValue (lfoParamId (l, "sync"));
        lp.div   = apvts.getRawParameterValue (lfoParamId (l, "div"));
        lp.phase = apvts.getRawParameterValue (lfoParamId (l, "phase"));
        lp.amount = apvts.getRawParameterValue (lfoParamId (l, "amount"));

        for (int t = 0; t < numLfoModTargets; ++t)
        {
            lp.modDepth[(size_t) t]  = apvts.getRawParameterValue (lfoModDepthId (l, t));
            lp.modSource[(size_t) t] = apvts.getRawParameterValue (lfoModSourceId (l, t));
        }

        lfoAmountSmoothed[(size_t) l] = lp.amount->load() * 0.01f;
        lfoAmountDisplay[(size_t) l].store (lfoAmountSmoothed[(size_t) l]);
        lfoOffsetDisplay[(size_t) l].store (lp.phase->load() / 360.0f);
    }

    for (int m = 0; m < numMacros; ++m)
    {
        macroParams[(size_t) m] = apvts.getRawParameterValue (macroParamId (m));
        macroAmountParams[(size_t) m] = apvts.getRawParameterValue (macroAmountParamId (m));
        jassert (macroParams[(size_t) m] != nullptr && macroAmountParams[(size_t) m] != nullptr);
        macroAmountSmoothed[(size_t) m] = macroAmountParams[(size_t) m]->load() * 0.01f;
        macroAmountDisplay[(size_t) m].store (macroAmountSmoothed[(size_t) m]);
    }

    InstanceRegistry::get().add (*this);   // fuer das Instanzen-Menue
    sidechainBus = InstanceRegistry::get().getBus (*this);
}

juce::AudioProcessorValueTreeState::ParameterLayout EQAudioProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    auto freqAttributes = AudioParameterFloatAttributes()
                              .withLabel ("Hz")
                              .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " Hz"; });

    auto qAttributes = AudioParameterFloatAttributes()
                           .withStringFromValueFunction ([] (float v, int) { return String (v, 2); });

    // Anzahl der EQs in Reihe (Standard: einer)
    layout.add (std::make_unique<AudioParameterInt> (
        ParameterID { ParamIDs::eqCount, 1 }, "EQ Count", 1, maxEqStages, 1));

    for (int k = 0; k < maxEqStages; ++k)
    {
        // EQ 1 heisst in der Automation weiter "Band 1 Gain" usw., ab EQ 2 mit "EQ2 " davor
        const String stageLabel = k == 0 ? String() : "EQ" + String (k + 1) + " ";

        layout.add (std::make_unique<AudioParameterBool> (
            ParameterID { stageOnId (k), 1 }, "EQ" + String (k + 1) + " On", true));

        // Node-Modus (Punkte, Peak/Shelves) oder Range-Modus (Frequenzbereiche wie bei Multiband)
        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { stageModeId (k), 1 }, "EQ" + String (k + 1) + " Mode", StringArray { "Node", "Range" }, 0));

        for (int b = 0; b < maxBands; ++b)
        {
            const String name = stageLabel + "Band " + String (b + 1);
            const int defaultType = defaultTypeForBand (b);

            // Band vorhanden? (Hinzufuegen/Entfernen in der Oberflaeche)
            layout.add (std::make_unique<AudioParameterBool> (
                ParameterID { paramId (k, b, "used"), 1 }, name + " Used", b < defaultNumBands));

            layout.add (std::make_unique<AudioParameterBool> (
                ParameterID { paramId (k, b, "on"), 1 }, name + " On", true));

            layout.add (std::make_unique<AudioParameterChoice> (
                ParameterID { paramId (k, b, "type"), 1 }, name + " Type", bandTypeNames(), defaultType));

            layout.add (std::make_unique<AudioParameterChoice> (
                ParameterID { paramId (k, b, "slope"), 1 }, name + " Slope", slopeNames(), 1));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "freq"), 1 },
                name + " Freq",
                modTargetRange (modFreq),
                defaultFreqForBand (b),
                freqAttributes));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "gain"), 1 },
                name + " Gain",
                modTargetRange (modGain),
                0.0f,
                AudioParameterFloatAttributes()
                    .withLabel ("dB")
                    .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "q"), 1 },
                name + " Q",
                modTargetRange (modQ),
                defaultType == typePeak ? 1.0f : flatCutQ,
                qAttributes));

            // Dynamik: ueberschreitet der Pegel im Band den Threshold, aendert sich der Gain
            // um bis zu "Range" dB (negativ = absenken, positiv = anheben, 0 = aus)
            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "thresh"), 1 },
                name + " Threshold",
                modTargetRange (modThresh),
                0.0f,
                AudioParameterFloatAttributes()
                    .withLabel ("dB")
                    .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "range"), 1 },
                name + " Range",
                modTargetRange (modRange),
                0.0f,
                AudioParameterFloatAttributes()
                    .withLabel ("dB")
                    .withStringFromValueFunction ([] (float v, int)
                    {
                        if (std::abs (v) < 0.05f)
                            return String ("Off");

                        return (v > 0.0f ? "+" : "") + String (v, 1) + " dB";
                    })));

            // Zeitkonstanten der Pegelerkennung (in der Oberflaeche unter Thresh)
            auto msText = [] (float v, int)
            {
                if (v >= 1000.0f) return String (v / 1000.0f, 2) + " s";
                if (v < 10.0f)    return String (v, 1) + " ms";
                return String (roundToInt (v)) + " ms";
            };

            NormalisableRange<float> attackRange (Dynamics::minAttackMs, Dynamics::maxAttackMs, 0.01f);
            attackRange.setSkewForCentre (5.0f);

            NormalisableRange<float> releaseRange (Dynamics::minReleaseMs, Dynamics::maxReleaseMs, 0.1f);
            releaseRange.setSkewForCentre (100.0f);

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "attack"), 1 },
                name + " Attack", attackRange, Dynamics::defaultAttackMs,
                AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction (msText)));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, b, "release"), 1 },
                name + " Release", releaseRange, Dynamics::defaultReleaseMs,
                AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction (msText)));

            // Spectral-Modus: statt des ganzen Bands werden nur die einzelnen Frequenzen im Band
            // geregelt, die den Threshold ueberschreiten (FFT-basiert, bringt etwas Latenz)
            layout.add (std::make_unique<AudioParameterBool> (
                ParameterID { paramId (k, b, "spectral"), 1 }, name + " Spectral", false));

            // Range-Modus: weicher Uebergang zu den Nachbarbereichen
            layout.add (std::make_unique<AudioParameterBool> (
                ParameterID { paramId (k, b, "smooth"), 1 }, name + " Smooth", false));

            addModParameters (layout, k, b, name);
        }

        // Feste Filter: Low Cut (Hochpass) und High Cut (Tiefpass), beim Einfuegen in allen EQs aus.
        // Frueher waren sie in EQ 1 an (20 Hz / 20 kHz, 12 dB/Okt). Das veraenderte den Klang aber
        // hoerbar: -3 dB bei 20 Hz und 20 kHz, -0,8 dB bei 30 Hz, -0,7 dB bei 18 kHz (48 kHz) und
        // Phasendrehung im Bass. Ein frisch eingefuegter EQ soll das Signal unveraendert lassen.
        // Projekte speichern lc_on/hc_on, alte Projekte behalten deshalb ihre Einstellung.
        for (int slot : { lowCutSlot, highCutSlot })
        {
            const bool low = (slot == lowCutSlot);
            const String name = stageLabel + (low ? "Low Cut" : "High Cut");

            layout.add (std::make_unique<AudioParameterBool> (
                ParameterID { paramId (k, slot, "on"), 1 }, name + " On", false));

            layout.add (std::make_unique<AudioParameterChoice> (
                ParameterID { paramId (k, slot, "slope"), 1 }, name + " Slope", slopeNames(), 1));

            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, slot, "freq"), 1 },
                name + " Freq",
                modTargetRange (modFreq),
                low ? 20.0f : 20000.0f,
                freqAttributes));

            // Resonanz an der Grenzfrequenz (0.71 = flach)
            layout.add (std::make_unique<AudioParameterFloat> (
                ParameterID { paramId (k, slot, "q"), 1 },
                name + " Reso",
                modTargetRange (modQ),
                flatCutQ,
                qAttributes));

            addModParameters (layout, k, slot, name);
        }
    }

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { ParamIDs::outGain, 1 },
        "Output Gain",
        NormalisableRange<float> (-24.0f, 24.0f, 0.1f),
        0.0f,
        AudioParameterFloatAttributes()
            .withLabel ("dB")
            .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));

    // Sichtbarkeit der beiden RTA-Kurven (Klick auf die Legende im Analyzer)
    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { ParamIDs::rtaPre, 1 }, "RTA Pre EQ", true));

    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { ParamIDs::rtaPost, 1 }, "RTA Post EQ", true));

    // Frequenzachse des Analyzers: aus = logarithmisch, an = linear
    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { ParamIDs::viewLinear, 1 }, "Linear Frequency View", false));

    // LFOs (gemeinsam fuer alle EQs der Instanz)
    for (int l = 0; l < numLfos; ++l)
    {
        const String name = lfoName (l);

        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { lfoParamId (l, "shape"), 1 }, name + " Shape", lfoShapeNames(), lfoSine));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { lfoParamId (l, "rate"), 1 }, name + " Rate", lfoRateRange(), 1.0f,
            AudioParameterFloatAttributes()
                .withLabel ("Hz")
                .withStringFromValueFunction ([] (float v, int)
                {
                    return String (v, v < 1.0f ? 2 : (v < 10.0f ? 2 : 1)) + " Hz";
                })));

        // Tempo-Sync: Geschwindigkeit als Notenwert, laeuft im Takt der DAW mit
        layout.add (std::make_unique<AudioParameterBool> (
            ParameterID { lfoParamId (l, "sync"), 1 }, name + " Sync", false));

        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { lfoParamId (l, "div"), 1 }, name + " Division", lfoDivisionNames(), defaultLfoDivision));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { lfoParamId (l, "phase"), 1 }, name + " Phase",
            NormalisableRange<float> (0.0f, 360.0f, 1.0f), 0.0f,
            AudioParameterFloatAttributes()
                .withLabel (juce::String::fromUTF8 ("\xc2\xb0"))
                .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + juce::String::fromUTF8 ("\xc2\xb0"); })));

        // Amount: Staerke des LFOs auf allen Reglern, denen er zugewiesen ist (0 = aus, negativ = gegenlaeufig).
        // Standard 100 %, damit Projekte von vor v0.14 (Tiefe pro Regler) gleich klingen.
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { lfoParamId (l, "amount"), 1 }, name + " Amount",
            NormalisableRange<float> (-100.0f, 100.0f, 0.1f), 100.0f,
            AudioParameterFloatAttributes()
                .withLabel ("%")
                .withStringFromValueFunction ([] (float v, int)
                {
                    if (std::abs (v) < 0.05f)
                        return String ("Aus");

                    return (v > 0.0f ? "+" : "") + String (roundToInt (v)) + " %";
                })));
    }

    // Makros (gemeinsam fuer alle EQs der Instanz): 0..100 %, per Drag & Drop auf Regler gelegt
    for (int m = 0; m < numMacros; ++m)
    {
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { macroParamId (m), 1 }, defaultMacroName (m),
            NormalisableRange<float> (0.0f, 100.0f, 0.1f), 0.0f,
            AudioParameterFloatAttributes()
                .withLabel ("%")
                .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " %"; })));
    }

    // Modulation der LFO-Regler (seit v0.17): Quelle und Tiefe fuer Rate, Amount und Phase jedes LFOs.
    // Steht am Ende der Liste, damit die Reihenfolge der aelteren Parameter gleich bleibt.
    {
        StringArray sources { "Aus" };
        for (int l = 0; l < numLfos; ++l)
            sources.add (lfoName (l));
        for (int m = 0; m < numMacros; ++m)
            sources.add (defaultMacroName (m));

        for (int l = 0; l < numLfos; ++l)
        {
            for (int t = 0; t < numLfoModTargets; ++t)
            {
                const String name = lfoName (l) + " " + lfoModTargetName (t) + " Mod";

                layout.add (std::make_unique<AudioParameterFloat> (
                    ParameterID { lfoModDepthId (l, t), 1 }, name,
                    NormalisableRange<float> (-100.0f, 100.0f, 0.1f), 0.0f,
                    AudioParameterFloatAttributes()
                        .withLabel ("%")
                        .withStringFromValueFunction ([] (float v, int)
                        {
                            return (v > 0.05f ? "+" : "") + String (v, std::abs (v) < 10.0f ? 1 : 0) + " %";
                        })));

                layout.add (std::make_unique<AudioParameterChoice> (
                    ParameterID { lfoModSourceId (l, t), 1 }, name + " Quelle", sources, 0));
            }
        }
    }

    // Amount pro Makro (seit v0.17): Staerke des Makros auf allen Reglern, denen es zugewiesen ist
    // (0 = aus, negativ = gegenlaeufig). Standard 100 %, damit aeltere Projekte gleich klingen.
    for (int m = 0; m < numMacros; ++m)
    {
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { macroAmountParamId (m), 1 }, defaultMacroName (m) + " Amount",
            NormalisableRange<float> (-100.0f, 100.0f, 0.1f), 100.0f,
            AudioParameterFloatAttributes()
                .withLabel ("%")
                .withStringFromValueFunction ([] (float v, int)
                {
                    if (std::abs (v) < 0.05f)
                        return String ("Aus");

                    return (v > 0.0f ? "+" : "") + String (roundToInt (v)) + " %";
                })));
    }

    return layout;
}

void EQAudioProcessor::addModParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                                         int stage, int slot, const juce::String& name)
{
    using namespace juce;

    // Quelle der Modulation: aus oder einer der LFOs
    StringArray sources { "Aus" };
    for (int l = 0; l < numLfos; ++l)
        sources.add (lfoName (l));

    // Alte Quelle fuer das ganze Band (bis v0.12), bleibt fuer alte Projekte erhalten
    layout.add (std::make_unique<AudioParameterChoice> (
        ParameterID { modSourceId (stage, slot), 1 }, name + " LFO", sources, 0));

    // Quelle pro Regler: zusaetzlich die Makros (seit v0.16, hinten angehaengt -> alte Werte bleiben gleich)
    for (int m = 0; m < numMacros; ++m)
        sources.add (defaultMacroName (m));

    // Tiefe pro Ziel in Prozent des Reglerwegs (+-100 % = ueber den ganzen Bereich)
    static const char* targetNames[] { "Freq", "Gain", "Q", "Thresh", "Range" };

    for (int t = 0; t < numModTargets; ++t)
    {
        if (! slotHasModTarget (slot, t))
            continue;

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { modDepthId (stage, slot, t), 1 },
            name + " LFO > " + (isCutSlot (slot) && t == modQ ? "Reso" : targetNames[t]),
            NormalisableRange<float> (-100.0f, 100.0f, 0.1f), 0.0f,
            AudioParameterFloatAttributes()
                .withLabel ("%")
                .withStringFromValueFunction ([] (float v, int)
                {
                    return (v > 0.05f ? "+" : "") + String (v, std::abs (v) < 10.0f ? 1 : 0) + " %";
                })));

        // LFO dieses Reglers (per Drag & Drop aus dem LFO-Fenster)
        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { modTargetSourceId (stage, slot, t), 1 },
            name + " LFO > " + (isCutSlot (slot) && t == modQ ? "Reso" : targetNames[t]) + " Quelle", sources, 0));
    }
}

//==============================================================================
int EQAudioProcessor::getNumStages() const
{
    return juce::jlimit (1, maxEqStages, juce::roundToInt (eqCountParam->load()));
}

bool EQAudioProcessor::isStageOn (int stage) const
{
    return stages[(size_t) juce::jlimit (0, maxEqStages - 1, stage)]->onParam->load() > 0.5f;
}

void EQAudioProcessor::setStageOn (int stage, bool on)
{
    setParameterFromUi (stageOnId (stage), on ? 1.0f : 0.0f);
}

bool EQAudioProcessor::isRangeMode (int stage) const
{
    return stages[(size_t) juce::jlimit (0, maxEqStages - 1, stage)]->modeParam->load() > 0.5f;
}

void EQAudioProcessor::setRangeMode (int stage, bool range)
{
    // Wechsel in den Range-Modus: Low Cut / High Cut standardmaessig aus (lassen sich wieder
    // einschalten). Zurueck in den Node-Modus bleiben sie, wie sie sind.
    if (range && ! isRangeMode (stage))
    {
        setParameterFromUi (paramId (stage, lowCutSlot, "on"), 0.0f);
        setParameterFromUi (paramId (stage, highCutSlot, "on"), 0.0f);
    }

    setParameterFromUi (stageModeId (stage), range ? (float) modeRange : (float) modeNode);
}

void EQAudioProcessor::getStageSettings (int stage, std::array<BandSettings, numSlots>& result) const
{
    const auto& st = *stages[(size_t) stage];
    const bool rangeMode = isRangeMode (stage);

    for (int b = 0; b < numSlots; ++b)
    {
        auto& s = result[(size_t) b];
        s = getBandSettings (stage, b);
        s.rangeMode = rangeMode;

        if (! rangeMode || isCutSlot (b))
            continue;

        // Bereich: vorhanden = "on" (er teilt das Spektrum mit), ausgeschaltet = 0 dB ohne Dynamik
        const bool enabled = st.params[(size_t) b].on->load() > 0.5f;
        s.on = isBandUsed (stage, b);
        s.type = typePeak;
        s.smooth = st.params[(size_t) b].smooth->load() > 0.5f;

        if (! enabled)
        {
            s.gain = 0.0f;
            s.range = 0.0f;
            s.spectral = false;
        }
    }

    if (rangeMode)
        assignRangeBounds (result);
}

void EQAudioProcessor::resetStageParams (int stage)
{
    for (int b = 0; b < maxBands; ++b)
        setSidechainLink (stage, b, std::nullopt);

    for (auto* rp : stages[(size_t) stage]->allParams)
    {
        rp->beginChangeGesture();
        rp->setValueNotifyingHost (rp->getDefaultValue());
        rp->endChangeGesture();
    }
}

void EQAudioProcessor::copyStageParams (int from, int to)
{
    moveSidechainLink (from, to);

    const auto& src = stages[(size_t) from]->allParams;
    const auto& dst = stages[(size_t) to]->allParams;

    for (size_t i = 0; i < src.size() && i < dst.size(); ++i)
    {
        if (juce::exactlyEqual (dst[i]->getValue(), src[i]->getValue()))
            continue;

        dst[i]->beginChangeGesture();
        dst[i]->setValueNotifyingHost (src[i]->getValue());
        dst[i]->endChangeGesture();
    }
}

int EQAudioProcessor::addStage()
{
    const int n = getNumStages();

    if (n >= maxEqStages)
        return -1;

    resetStageParams (n);   // zuerst die Werte, erst dann wird der EQ hoerbar
    setParameterFromUi (ParamIDs::eqCount, (float) (n + 1));
    return n;
}

int EQAudioProcessor::duplicateStage (int stage)
{
    const int n = getNumStages();

    if (n >= maxEqStages || stage < 0 || stage >= n)
        return -1;

    // Platz direkt hinter dem EQ schaffen, dann kopieren
    for (int k = n; k > stage + 1; --k)
        copyStageParams (k - 1, k);

    copyStageParams (stage, stage + 1);
    setParameterFromUi (ParamIDs::eqCount, (float) (n + 1));
    return stage + 1;
}

void EQAudioProcessor::removeStage (int stage)
{
    const int n = getNumStages();

    if (n <= 1 || stage < 0 || stage >= n)
        return;

    // Zuerst den letzten EQ abschalten (eq_count), dann die folgenden EQs nachruecken lassen
    setParameterFromUi (ParamIDs::eqCount, (float) (n - 1));

    for (int k = stage; k < n - 1; ++k)
        copyStageParams (k + 1, k);

    resetStageParams (n - 1);
}

int EQAudioProcessor::moveStage (int stage, int direction)
{
    const int n = getNumStages();
    const int other = stage + (direction < 0 ? -1 : 1);

    if (stage < 0 || stage >= n || other < 0 || other >= n)
        return stage;

    // Sidechain-Verbindungen tauschen
    for (int band = 0; band < maxBands; ++band)
    {
        const auto la = getSidechainLink (stage, band), lb = getSidechainLink (other, band);
        setSidechainLink (stage, band, lb);
        setSidechainLink (other, band, la);
    }

    // Werte tauschen (ueber die normierten Parameterwerte)
    auto& a = stages[(size_t) stage]->allParams;
    auto& b = stages[(size_t) other]->allParams;

    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
    {
        const float va = a[i]->getValue(), vb = b[i]->getValue();

        if (juce::exactlyEqual (va, vb))
            continue;

        for (auto [param, value] : { std::pair { a[i], vb }, std::pair { b[i], va } })
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (value);
            param->endChangeGesture();
        }
    }

    return other;
}

//==============================================================================
BandSettings EQAudioProcessor::getBandSettings (int stage, int band) const
{
    const auto& p = stages[(size_t) stage]->params[(size_t) band];

    BandSettings s;
    s.on         = p.on->load() > 0.5f;
    s.slopeIndex = juce::jlimit (0, numSlopes - 1, juce::roundToInt (p.slope->load()));
    s.freq       = p.freq->load();
    s.q          = p.q->load();

    if (isCutSlot (band))
    {
        s.type = (band == lowCutSlot) ? typeLowCut : typeHighCut;
        return s;   // Gain, Dynamik: Standardwerte (ohne Wirkung)
    }

    s.on         = s.on && p.used->load() > 0.5f;
    s.type       = juce::jlimit (0, (int) numTypes - 1, juce::roundToInt (p.type->load()));
    s.gain       = p.gain->load();
    s.thresh     = p.thresh->load();
    s.range      = p.range->load();
    s.attack     = p.attack->load();
    s.release    = p.release->load();
    s.spectral   = p.spectral->load() > 0.5f;

    // Sidechain von einem anderen Band: Pegelerkennung am Signal des Quell-Bands
    // (im Spectral-Modus pro Frequenz aus dessen Spektrum)
    s.externalKey = stages[(size_t) stage]->extLinked[(size_t) band].load (std::memory_order_relaxed);

    return s;
}

bool EQAudioProcessor::isBandUsed (int stage, int slot) const
{
    if (isCutSlot (slot))
        return true;

    return stages[(size_t) stage]->params[(size_t) slot].used->load() > 0.5f;
}

int EQAudioProcessor::getNumUsedBands (int stage) const
{
    int n = 0;

    for (int b = 0; b < maxBands; ++b)
        if (isBandUsed (stage, b))
            ++n;

    return n;
}

float EQAudioProcessor::getDynamicGainDb (int stage, int band) const
{
    return stages[(size_t) stage]->dynGainDisplay[(size_t) band].load (std::memory_order_relaxed);
}

float EQAudioProcessor::getDetectedLevelDb (int stage, int band) const
{
    return stages[(size_t) stage]->levelDisplay[(size_t) band].load (std::memory_order_relaxed);
}

void EQAudioProcessor::setParameterFromUi (const juce::String& id, float value)
{
    if (auto* p = apvts.getParameter (id))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (value));
        p->endChangeGesture();
    }
}

int EQAudioProcessor::addBand (int stage, float freq, float gainDb, int type)
{
    int band = -1;

    for (int b = 0; b < maxBands && band < 0; ++b)
        if (! isBandUsed (stage, b))
            band = b;

    if (band < 0)
        return -1;

    // Alle Werte des Bands auf Standard zuruecksetzen (auch Parameter, die spaeter dazukommen)
    setSidechainLink (stage, band, std::nullopt);
    const auto prefix = paramPrefix (stage, band);

    for (auto* rp : stages[(size_t) stage]->allParams)
        if (rp->getParameterID().startsWith (prefix) && rp->getParameterID() != paramId (stage, band, "used"))
            setParameterFromUi (rp->getParameterID(), rp->convertFrom0to1 (rp->getDefaultValue()));

    setParameterFromUi (paramId (stage, band, "type"), (float) type);
    setParameterFromUi (paramId (stage, band, "freq"), juce::jlimit (20.0f, 20000.0f, freq));
    setParameterFromUi (paramId (stage, band, "gain"), juce::jlimit (-18.0f, 18.0f, gainDb));
    setParameterFromUi (paramId (stage, band, "q"), type == typePeak ? 1.0f : flatCutQ);
    setParameterFromUi (paramId (stage, band, "on"), 1.0f);
    setParameterFromUi (paramId (stage, band, "used"), 1.0f);   // zuletzt: erst jetzt hoert man das Band
    return band;
}

void EQAudioProcessor::setBandType (int stage, int band, int type)
{
    if (isCutSlot (band) || band < 0 || band >= maxBands)
        return;

    type = juce::jlimit (0, (int) numTypes - 1, type);
    const int oldType = getBandSettings (stage, band).type;

    if (type == oldType)
        return;

    setParameterFromUi (paramId (stage, band, "type"), (float) type);

    if (isCutType (type) != isCutType (oldType))
        setParameterFromUi (paramId (stage, band, "q"), isCutType (type) ? flatCutQ : 1.0f);
}

void EQAudioProcessor::removeBand (int stage, int slot)
{
    if (! isCutSlot (slot))
    {
        setParameterFromUi (paramId (stage, slot, "used"), 0.0f);
        setSidechainLink (stage, slot, std::nullopt);
    }
}

//==============================================================================
std::optional<EQAudioProcessor::SidechainLink> EQAudioProcessor::getSidechainLink (int stage, int band) const
{
    if (stage < 0 || stage >= maxEqStages || band < 0 || band >= maxBands)
        return std::nullopt;

    const juce::ScopedLock sl (linkLock);
    return sidechainLinks[(size_t) stage][(size_t) band];
}

void EQAudioProcessor::setSidechainLink (int stage, int band, std::optional<SidechainLink> link)
{
    if (stage < 0 || stage >= maxEqStages || band < 0 || band >= maxBands)
        return;

    {
        const juce::ScopedLock sl (linkLock);
        auto& current = sidechainLinks[(size_t) stage][(size_t) band];

        const bool same = current.has_value() == link.has_value()
                       && (! link.has_value() || (current->sourceUid == link->sourceUid
                                                  && current->sourceStage == link->sourceStage
                                                  && current->sourceBand == link->sourceBand));
        if (same)
            return;

        current = link;
    }

    resolveSidechains();
    InstanceRegistry::get().notifyChanged();
}

void EQAudioProcessor::connectSidechain (int stage, int band, const SidechainLink& link)
{
    setSidechainLink (stage, band, link);

    // Ohne Range passiert nichts, Threshold 0 dBFS erreicht kaum ein Signal -> Startwerte
    // fuer typisches Ducking (Kick drueckt den Bass etwas weg)
    const auto s = getBandSettings (stage, band);

    if (std::abs (s.range) < 0.05f)
        setParameterFromUi (paramId (stage, band, "range"), -6.0f);

    if (s.thresh > -0.5f)
        setParameterFromUi (paramId (stage, band, "thresh"), -30.0f);
}

bool EQAudioProcessor::isSidechainResolved (int stage, int band) const
{
    if (stage < 0 || stage >= maxEqStages || band < 0 || band >= maxBands)
        return false;

    return stages[(size_t) stage]->extKey[(size_t) band].load (std::memory_order_acquire) != nullptr;
}

void EQAudioProcessor::resolveSidechains()
{
    auto& registry = InstanceRegistry::get();
    const juce::ScopedLock sl (linkLock);

    for (int k = 0; k < maxEqStages; ++k)
    {
        auto& st = *stages[(size_t) k];

        for (int b = 0; b < maxBands; ++b)
        {
            const auto& link = sidechainLinks[(size_t) k][(size_t) b];
            SidechainKey* key = nullptr;

            if (link.has_value())
                if (auto* bus = registry.findBusByUid (link->sourceUid))
                    key = &bus->key (juce::jlimit (0, maxEqStages - 1, link->sourceStage),
                                     juce::jlimit (0, maxBands - 1, link->sourceBand));

            // Fuer den Spectral-Modus braucht das Ziel das Signal der Quelle (Speicher nur hier,
            // nicht im Audio-Thread anlegen)
            if (key != nullptr)
                key->ensureAudioBuffer();

            st.extKey[(size_t) b].store (key, std::memory_order_release);
            st.extLinked[(size_t) b].store (link.has_value(), std::memory_order_relaxed);
        }
    }
}

void EQAudioProcessor::moveSidechainLink (int fromStage, int toStage)
{
    for (int b = 0; b < maxBands; ++b)
        setSidechainLink (toStage, b, getSidechainLink (fromStage, b));
}

void EQAudioProcessor::readSidechainKeys (Stage& st, int numSamples)
{
    constexpr int ring = SidechainKey::ringSize;
    const int numSub = juce::jmin (ring, numGridChunks (numSamples));   // ein Wert pro Abschnitt
    const int maxStaleSamples = (int) (0.1 * currentSampleRate);   // Quelle rechnet nicht mehr -> Stille

    for (int b = 0; b < maxBands; ++b)
    {
        // Als Quelle: liest gerade jemand dieses Band? (Pegel bzw. Signal fuer Spectral-Ziele)
        st.publishKey[(size_t) b] = sidechainBus != nullptr && sidechainBus->key (st.index, b).isRequested (blockNowMs);
        st.publishAudio[(size_t) b] = st.publishKey[(size_t) b] && sidechainBus->key (st.index, b).isAudioRequested (blockNowMs);

        // Als Ziel: Pegel der Quelle fuer diesen Block holen
        if (! (st.modState[(size_t) b].externalKey && modulatesDynamics (st, b)))
            continue;

        auto& peaks = st.extPeaks[(size_t) b];
        auto* key = st.extKey[(size_t) b].load (std::memory_order_acquire);

        if (key == nullptr)
        {
            std::fill (peaks.begin(), peaks.begin() + numSub, 0.0f);   // Quelle fehlt
            continue;
        }

        key->requestedMs.store (juce::jmax ((juce::uint32) 1, blockNowMs), std::memory_order_relaxed);
        const auto w = key->written.load (std::memory_order_acquire);

        auto& stale = st.extStaleSamples[(size_t) b];
        stale = (w == st.extLastSeen[(size_t) b]) ? stale + numSamples : 0;
        st.extLastSeen[(size_t) b] = w;

        if (stale > maxStaleSamples)
        {
            std::fill (peaks.begin(), peaks.begin() + numSub, 0.0f);
            continue;
        }

        // Die neuesten Abschnitte der Quelle (mit Abstand zum gerade beschriebenen Teil des Rings)
        const int n = juce::jmin (numSub, ring - 64);

        for (int i = 0; i < n; ++i)
            peaks[(size_t) i] = key->peaks[(size_t) ((w - (juce::uint32) (n - i)) & (juce::uint32) (ring - 1))]
                                    .load (std::memory_order_relaxed);

        for (int i = n; i < numSub; ++i)
            peaks[(size_t) i] = peaks[(size_t) (n - 1)];
    }
}

bool EQAudioProcessor::usesSpectralKey (const Stage& st, int band) const
{
    if (band < 0 || band >= maxBands)
        return false;

    const auto& s = st.lastState[(size_t) band];
    return s.externalKey && isSpectralBand (s) && (hasDynamics (s) || st.mods[(size_t) band].modulates (modRange));
}

void EQAudioProcessor::readSpectralKeys (Stage& st, int numSamples)
{
    const juce::uint32 maxStaleSamples = (juce::uint32) (0.1 * currentSampleRate);

    for (int b = 0; b < maxBands; ++b)
    {
        st.extAudioValid[(size_t) b] = false;

        if (! usesSpectralKey (st, b))
            continue;

        auto* key = st.extKey[(size_t) b].load (std::memory_order_acquire);

        if (key == nullptr)
            continue;   // Quelle fehlt -> Stille

        const auto now = juce::jmax ((juce::uint32) 1, blockNowMs);
        key->requestedMs.store (now, std::memory_order_relaxed);
        key->audioRequestedMs.store (now, std::memory_order_relaxed);

        const auto w = key->audioWritten.load (std::memory_order_acquire);
        auto& stale = st.extAudioStale[(size_t) b];
        stale = (w == st.extAudioLastSeen[(size_t) b]) ? stale + (juce::uint32) numSamples : 0;
        st.extAudioLastSeen[(size_t) b] = w;

        if (stale > maxStaleSamples || key->audio.load (std::memory_order_acquire) == nullptr)
            continue;

        // Die neuesten numSamples Samples der Quelle gehoeren zu diesem Block
        st.extAudioValid[(size_t) b] = true;
        st.extAudioEnd[(size_t) b] = w;
    }
}

void EQAudioProcessor::fillSpectralKeys (Stage& st, int numSamples, int offset, int num,
                                         std::array<const float*, numSlots>& keys)
{
    constexpr auto mask = (juce::uint32) (SidechainKey::audioRingSize - 1);
    constexpr int maxBack = SidechainKey::audioRingSize - 2048;   // Abstand zum gerade beschriebenen Teil

    for (int b = 0; b < numSlots; ++b)
    {
        keys[(size_t) b] = nullptr;

        if (b >= maxBands || ! usesSpectralKey (st, b))
            continue;

        auto& dest = st.extAudio[(size_t) b];
        keys[(size_t) b] = dest.data();
        auto* key = st.extKey[(size_t) b].load (std::memory_order_acquire);
        auto* ring = key != nullptr ? key->audio.load (std::memory_order_acquire) : nullptr;

        if (! st.extAudioValid[(size_t) b] || ring == nullptr)
        {
            std::fill (dest.begin(), dest.begin() + num, 0.0f);
            continue;
        }

        for (int i = 0; i < num; ++i)
        {
            const int back = numSamples - (offset + i);   // so viele Samples vor dem neuesten
            dest[(size_t) i] = back > maxBack ? 0.0f
                             : ring[(st.extAudioEnd[(size_t) b] - (juce::uint32) back) & mask].load (std::memory_order_relaxed);
        }
    }
}

void EQAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;
    monoScratch.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);

    for (auto& sub : lfoSub)
        sub.assign ((size_t) (juce::jmax (1, samplesPerBlock) / Dynamics::blockSize + 2), 0.0f);
    // Je Tiefpass 1/4 der Glaettungszeit: 90 % des Wegs nach etwa Smoothing::fadeMs
    outGain.reset (sampleRate, 0.25 * Smoothing::fadeMs, juce::Decibels::decibelsToGain (outGainParam->load()));

    // Glaettung: Anteil pro Abschnitt fuer die Zeitkonstante Smoothing::valueMs, Ueberblenden
    // in Smoothing::fadeMs
    smoothCoeff = 1.0 - std::exp (-(double) Dynamics::blockSize / (Smoothing::valueMs * 0.001 * sampleRate));
    fadeStep = (float) (1.0 / juce::jmax (1.0, Smoothing::fadeMs * 0.001 * sampleRate));

    for (auto& d : dryScratch)
        d.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);

    const int numStages = getNumStages();

    for (int k = 0; k < maxEqStages; ++k)
    {
        auto& st = *stages[(size_t) k];
        st.spectral->prepare (sampleRate, juce::jmax (1, getTotalNumOutputChannels()));

        for (int b = 0; b < numSlots; ++b)
            resetBandState (k, b);

        // Erzwingt ein komplettes Neuberechnen aller Koeffizienten
        for (auto& s : st.lastState)
        {
            s = BandSettings();
            s.freq = -1.0f;
        }

        updateFilters (k, true);
        st.running = k < numStages && isStageOn (k);
        st.stopAfterDip = false;
        st.stageGain = st.running ? 1.0f : 0.0f;
        st.spectralActive.store (false);
    }

    dipPhase = LatencyDip::none;
    dipGain = 1.0f;

    // Werte, die bis zum ersten Block noch gesetzt werden (z. B. Projekt laden), gelten sofort
    snapNextBlock = true;
    gridPhase = 0;

    // Latenz schon hier melden, damit der Host sie von Anfang an ausgleicht
    reportedLatency = -1;
    updateLatency();
}

float EQAudioProcessor::getSpectralGainDb (int stage, double frequency) const
{
    const auto& st = *stages[(size_t) stage];
    return st.spectralActive.load (std::memory_order_relaxed) ? st.spectral->getDisplayGainDb (frequency) : 0.0f;
}

bool EQAudioProcessor::isSpectralProcessingActive() const
{
    for (const auto& st : stages)
        if (st->spectralActive.load (std::memory_order_relaxed))
            return true;

    return false;
}

//==============================================================================
BandMod EQAudioProcessor::readBandMod (const Stage& st, int slot, bool withAmount) const
{
    const auto& p = st.params[(size_t) slot];
    BandMod m;

    // Ausgeschaltete oder entfernte Baender werden nicht moduliert
    if (p.on->load (std::memory_order_relaxed) < 0.5f || (p.used != nullptr && p.used->load (std::memory_order_relaxed) < 0.5f))
        return m;

    // Alte Quelle fuers ganze Band (Projekte bis v0.12)
    int bandLfo = juce::roundToInt (p.lfo->load (std::memory_order_relaxed)) - 1;
    if (bandLfo >= numLfos)
        bandLfo = -1;

    for (int t = 0; t < numModTargets; ++t)
    {
        auto* d = p.depth[(size_t) t];
        if (d == nullptr)
            continue;

        const float depth = d->load (std::memory_order_relaxed) * 0.01f;
        int lfo = p.source[(size_t) t] != nullptr ? juce::roundToInt (p.source[(size_t) t]->load (std::memory_order_relaxed)) - 1 : -1;

        if (lfo < 0 || lfo >= numModSources)
            lfo = std::abs (depth) > 0.0005f ? bandLfo : -1;   // keine eigene Quelle: alte Bandquelle

        m.lfo[(size_t) t] = lfo;

        // LFO: Tiefe * Amount des LFOs, Makro: Tiefe direkt (Makro-Amount steckt im Ausgang der Quelle)
        if (lfo < 0)
            m.depth[(size_t) t] = 0.0f;
        else if (isMacroSource (lfo) || ! withAmount)
            m.depth[(size_t) t] = depth;
        else
            m.depth[(size_t) t] = depth * lfoParams[(size_t) lfo].amount->load (std::memory_order_relaxed) * 0.01f;
    }

    return m;
}

BandMod EQAudioProcessor::getBandMod (int stage, int slot) const
{
    return readBandMod (*stages[(size_t) juce::jlimit (0, maxEqStages - 1, stage)], slot);
}

float EQAudioProcessor::getLfoValue (int lfo) const
{
    return lfoValueDisplay[(size_t) juce::jlimit (0, numLfos - 1, lfo)].load (std::memory_order_relaxed);
}

float EQAudioProcessor::getModSourceValue (int source) const
{
    return lfoValueDisplay[(size_t) juce::jlimit (0, numModSources - 1, source)].load (std::memory_order_relaxed);
}

float EQAudioProcessor::getModSourceOutput (int source) const
{
    const float v = getModSourceValue (source);
    return v * getModSourceAmountNow (source);
}

float EQAudioProcessor::getMacroAmountNow (int macro) const
{
    return macroAmountDisplay[(size_t) juce::jlimit (0, numMacros - 1, macro)].load (std::memory_order_relaxed);
}

float EQAudioProcessor::getModSourceAmountNow (int source) const
{
    return isMacroSource (source) ? getMacroAmountNow (source - numLfos) : getLfoAmountNow (source);
}

float EQAudioProcessor::getLfoAmountNow (int lfo) const
{
    return lfoAmountDisplay[(size_t) juce::jlimit (0, numLfos - 1, lfo)].load (std::memory_order_relaxed);
}

float EQAudioProcessor::getLfoOffsetNow (int lfo) const
{
    return lfoOffsetDisplay[(size_t) juce::jlimit (0, numLfos - 1, lfo)].load (std::memory_order_relaxed);
}

BandMod EQAudioProcessor::getBandModRaw (int stage, int slot) const
{
    return readBandMod (*stages[(size_t) juce::jlimit (0, maxEqStages - 1, stage)], slot, false);
}

bool EQAudioProcessor::isModSourceUsed (int source) const
{
    for (int k = 0; k < getNumStages(); ++k)
        for (int b = 0; b < numSlots; ++b)
            if (getBandMod (k, b).uses (source))
                return true;

    for (int l = 0; l < numLfos; ++l)
        for (int t = 0; t < numLfoModTargets; ++t)
            if (const auto m = getLfoTargetMod (l, t); m.source == source && m.modulates())
                return true;

    return false;
}

//==============================================================================
LfoTargetMod EQAudioProcessor::readLfoTargetMod (int lfo, int target) const
{
    LfoTargetMod m;
    const auto& lp = lfoParams[(size_t) lfo];
    auto* src = lp.modSource[(size_t) target];
    auto* depth = lp.modDepth[(size_t) target];

    if (src == nullptr || depth == nullptr)
        return m;

    const int source = juce::roundToInt (src->load (std::memory_order_relaxed)) - 1;

    // Selbstmodulation gibt es nicht (z. B. aus einem gespeicherten Zustand oder per Automation)
    if (! canModulateLfo (source, lfo))
        return m;

    m.source = source;
    m.depth = depth->load (std::memory_order_relaxed) * 0.01f;
    return m;
}

LfoTargetMod EQAudioProcessor::getLfoTargetMod (int lfo, int target) const
{
    if (! juce::isPositiveAndBelow (lfo, numLfos) || ! juce::isPositiveAndBelow (target, numLfoModTargets))
        return {};

    return readLfoTargetMod (lfo, target);
}

float EQAudioProcessor::getLfoTargetModDepth (int lfo, int target) const
{
    if (! juce::isPositiveAndBelow (lfo, numLfos) || ! juce::isPositiveAndBelow (target, numLfoModTargets))
        return 0.0f;

    return lfoParams[(size_t) lfo].modDepth[(size_t) target]->load();
}

juce::String EQAudioProcessor::getMacroName (int macro) const
{
    if (! juce::isPositiveAndBelow (macro, numMacros))
        return {};

    const auto name = apvts.state.getProperty (macroNameProperty (macro)).toString().trim();
    return name.isNotEmpty() ? name : defaultMacroName (macro);
}

void EQAudioProcessor::setMacroName (int macro, const juce::String& name)
{
    if (! juce::isPositiveAndBelow (macro, numMacros))
        return;

    const auto trimmed = name.trim().substring (0, 24);

    if (trimmed.isEmpty() || trimmed == defaultMacroName (macro))
        apvts.state.removeProperty (macroNameProperty (macro), nullptr);
    else
        apvts.state.setProperty (macroNameProperty (macro), trimmed, nullptr);
}

float EQAudioProcessor::getModDepth (int stage, int slot, int target) const
{
    if (! juce::isPositiveAndBelow (stage, maxEqStages) || ! juce::isPositiveAndBelow (slot, numSlots)
        || ! slotHasModTarget (slot, target))
        return 0.0f;

    if (auto* v = apvts.getRawParameterValue (modDepthId (stage, slot, target)))
        return v->load();

    return 0.0f;
}

float EQAudioProcessor::getLfoPhase (int lfo) const
{
    return lfoPhaseDisplay[(size_t) juce::jlimit (0, numLfos - 1, lfo)].load (std::memory_order_relaxed);
}

bool EQAudioProcessor::isLfoUsed (int lfo) const
{
    return isModSourceUsed (lfo);
}

double EQAudioProcessor::getLfoCycles (int lfo) const
{
    return lfoCycleDisplay[(size_t) juce::jlimit (0, numLfos - 1, lfo)].load (std::memory_order_relaxed);
}

static void setParamWithGesture (juce::AudioProcessorValueTreeState& apvts, const juce::String& id, float value)
{
    if (auto* param = apvts.getParameter (id))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (value));
        param->endChangeGesture();
    }
}

void EQAudioProcessor::assignLfo (int stage, int slot, int target, int lfo)
{
    if (! juce::isPositiveAndBelow (stage, maxEqStages) || ! juce::isPositiveAndBelow (slot, numSlots)
        || ! slotHasModTarget (slot, target) || ! juce::isPositiveAndBelow (lfo, numModSources))
        return;

    const auto before = getBandMod (stage, slot);
    const bool same = before.lfo[(size_t) target] == lfo;
    const bool wasMacro = isMacroSource (before.lfo[(size_t) target]);

    setParamWithGesture (apvts, modTargetSourceId (stage, slot, target), (float) (lfo + 1));

    // Gleiche Quelle nochmal: eingestellte Tiefe behalten. Wechsel zwischen zwei Makros: ebenso
    // (die Tiefe gehoert dann zum Regler). Sonst Standardtiefe.
    if (! (same || (wasMacro && isMacroSource (lfo))) || std::abs (getModDepth (stage, slot, target)) < 0.05f)
        setParamWithGesture (apvts, modDepthId (stage, slot, target), assignedDepth);
}

void EQAudioProcessor::setModDepth (int stage, int slot, int target, float percent)
{
    if (! juce::isPositiveAndBelow (stage, maxEqStages) || ! juce::isPositiveAndBelow (slot, numSlots)
        || ! slotHasModTarget (slot, target))
        return;

    setParamWithGesture (apvts, modDepthId (stage, slot, target), juce::jlimit (-100.0f, 100.0f, percent));
}

void EQAudioProcessor::removeLfo (int stage, int slot, int target)
{
    if (! juce::isPositiveAndBelow (stage, maxEqStages) || ! juce::isPositiveAndBelow (slot, numSlots)
        || ! slotHasModTarget (slot, target))
        return;

    setParamWithGesture (apvts, modTargetSourceId (stage, slot, target), 0.0f);
    setParamWithGesture (apvts, modDepthId (stage, slot, target), 0.0f);
}

void EQAudioProcessor::assignLfoTargetMod (int lfo, int target, int source)
{
    if (! juce::isPositiveAndBelow (lfo, numLfos) || ! juce::isPositiveAndBelow (target, numLfoModTargets)
        || ! canModulateLfo (source, lfo))
        return;

    const auto before = getLfoTargetMod (lfo, target);
    const bool same = before.source == source;
    const bool wasMacro = isMacroSource (before.source);

    setParamWithGesture (apvts, lfoModSourceId (lfo, target), (float) (source + 1));

    // Wie bei den Band-Reglern: gleiche Quelle bzw. Makro -> Makro behaelt die Tiefe
    if (! (same || (wasMacro && isMacroSource (source))) || std::abs (getLfoTargetModDepth (lfo, target)) < 0.05f)
        setParamWithGesture (apvts, lfoModDepthId (lfo, target), assignedDepth);
}

void EQAudioProcessor::removeLfoTargetMod (int lfo, int target)
{
    if (! juce::isPositiveAndBelow (lfo, numLfos) || ! juce::isPositiveAndBelow (target, numLfoModTargets))
        return;

    setParamWithGesture (apvts, lfoModSourceId (lfo, target), 0.0f);
    setParamWithGesture (apvts, lfoModDepthId (lfo, target), 0.0f);
}

void EQAudioProcessor::setLfoTargetModDepth (int lfo, int target, float percent)
{
    if (! juce::isPositiveAndBelow (lfo, numLfos) || ! juce::isPositiveAndBelow (target, numLfoModTargets))
        return;

    setParamWithGesture (apvts, lfoModDepthId (lfo, target), juce::jlimit (-100.0f, 100.0f, percent));
}

bool EQAudioProcessor::getModulatedStageSettings (int stage, std::array<BandSettings, numSlots>& result) const
{
    getStageSettings (stage, result);

    std::array<BandMod, numSlots> mods;
    bool any = false;

    for (int b = 0; b < numSlots; ++b)
    {
        mods[(size_t) b] = getBandModRaw (stage, b);   // Amount steckt im Ausgang der Quelle
        any = any || mods[(size_t) b].isActive();
    }

    if (! any)
        return false;

    std::array<float, numModSources> values {};
    for (int l = 0; l < numModSources; ++l)
        values[(size_t) l] = getModSourceOutput (l);

    applyModulation (result, mods, values);
    return true;
}

bool EQAudioProcessor::modulatesDynamics (const Stage& st, int slot) const
{
    // Dynamik rechnen, wenn Range eingestellt ist (auch solange Range noch zu 0 gleitet, dadurch
    // laeuft die Gain-Aenderung weich aus) oder Range per LFO moduliert wird
    const auto& base = st.smoothState[(size_t) slot];
    const auto& s = st.modState[(size_t) slot];

    return s.on && ! isCutType (s.type) && ! s.spectral
        && (hasDynamics (base) || st.mods[(size_t) slot].modulates (modRange));
}

void EQAudioProcessor::updateLfos (int numSamples, bool snap)
{
    // Tempo und Position der DAW (ohne DAW, z. B. Standalone: 120 BPM, laeuft frei)
    double bpm = 120.0, ppq = 0.0, barQuarters = 4.0;
    bool synced = false;

    if (auto* host = getPlayHead())
    {
        if (const auto pos = host->getPosition())
        {
            if (const auto b = pos->getBpm())
                bpm = juce::jlimit (10.0, 999.0, *b);

            if (const auto sig = pos->getTimeSignature())
                barQuarters = 4.0 * (double) juce::jmax (1, sig->numerator) / (double) juce::jmax (1, sig->denominator);

            if (const auto p = pos->getPpqPosition(); p.hasValue() && pos->getIsPlaying())
            {
                ppq = *p;
                synced = true;
            }
        }
    }

    const int bs = Dynamics::blockSize;
    const int numChunks = numGridChunks (numSamples);
    const float smooth = 1.0f - (float) std::exp (-(double) bs / (LfoLimits::smoothingMs * 0.001 * currentSampleRate));
    const float valueSmooth = (float) smoothCoeff;
    constexpr double wrap = 1048576.0;   // Phase klein halten (Genauigkeit), Zufallsfolge wiederholt sich danach

    // Makros zuerst (sie koennen LFO-Regler modulieren): Wert 0..1, gleitet wie die anderen Regler
    // (Smoothing::valueMs), damit Drehen am Makro nicht zippert. Nach prepareToPlay / Start der
    // Wiedergabe sofort auf dem Wert.
    for (int m = 0; m < numMacros; ++m)
    {
        const int src = macroSource (m);
        const float target = juce::jlimit (0.0f, 1.0f, macroParams[(size_t) m]->load (std::memory_order_relaxed) * 0.01f);
        const float amountTarget = juce::jlimit (-1.0f, 1.0f, macroAmountParams[(size_t) m]->load (std::memory_order_relaxed) * 0.01f);
        auto& sub = lfoSub[(size_t) src];
        auto& value = lfoSmoothed[(size_t) src];
        auto& amount = macroAmountSmoothed[(size_t) m];

        if (snap)
        {
            value = target;
            amount = amountTarget;
        }

        for (int j = 0, c = 0; j < numChunks; ++j)
        {
            const int phase = (gridPhase + c) % bs;

            if (phase == 0)
            {
                value += (target - value) * valueSmooth;
                amount += (amountTarget - amount) * valueSmooth;

                if (std::abs (value - target) < 1.0e-5f)
                    value = target;

                if (std::abs (amount - amountTarget) < 1.0e-5f)
                    amount = amountTarget;
            }

            // Ausgang = Makrowert * Amount (wie beim LFO steckt der Amount im Ausgang der Quelle)
            if (j < (int) sub.size())
                sub[(size_t) j] = value * amount;

            c += juce::jmin (bs - phase, numSamples - c);
        }

        lfoValueDisplay[(size_t) src].store (value, std::memory_order_relaxed);
        macroAmountDisplay[(size_t) m].store (amount, std::memory_order_relaxed);
    }

    // Einstellungen der LFOs fuer diesen Block
    struct LfoBlock
    {
        int shape = 0, div = 0;
        bool sync = false, lockToHost = false;
        float rateNorm = 0.0f, amountTarget = 1.0f, phaseNorm = 0.0f;
        std::array<LfoTargetMod, numLfoModTargets> mods;
    };

    std::array<LfoBlock, numLfos> blk;

    for (int l = 0; l < numLfos; ++l)
    {
        const auto& lp = lfoParams[(size_t) l];
        auto& b = blk[(size_t) l];
        b.shape = juce::jlimit (0, numLfoShapes - 1, juce::roundToInt (lp.shape->load (std::memory_order_relaxed)));
        b.sync = lp.sync->load (std::memory_order_relaxed) > 0.5f;
        b.div = juce::jlimit (0, numLfoDivisions - 1, juce::roundToInt (lp.div->load (std::memory_order_relaxed)));
        b.rateNorm = lfoRateRange().convertTo0to1 (juce::jlimit (LfoLimits::minRateHz, LfoLimits::maxRateHz,
                                                                 lp.rate->load (std::memory_order_relaxed)));
        b.amountTarget = juce::jlimit (-1.0f, 1.0f, lp.amount->load (std::memory_order_relaxed) * 0.01f);
        b.phaseNorm = juce::jlimit (0.0f, 1.0f, lp.phase->load (std::memory_order_relaxed) / 360.0f);

        for (int t = 0; t < numLfoModTargets; ++t)
            b.mods[(size_t) t] = readLfoTargetMod (l, t);

        // Laeuft die DAW, sitzt ein synchronisierter LFO fest im Taktraster (Periode beginnt auf dem
        // Taktanfang). Wird sein Notenwert moduliert, laeuft er frei weiter (sonst springt die Phase).
        b.lockToHost = b.sync && synced && ! b.mods[(size_t) lfoModRate].modulates();

        if (b.lockToHost)
        {
            const auto& d = lfoDivisions[(size_t) b.div];
            const double quarters = d.bars ? d.amount * barQuarters : d.amount;
            lfoPhase[(size_t) l] = std::fmod (ppq / quarters, wrap);
        }

        if (snap)
            lfoAmountSmoothed[(size_t) l] = b.amountTarget;
    }

    // Momentaner Ausgang jeder Quelle (LFO und Makro: Wert * Amount). Ein LFO, der einen anderen
    // moduliert, liefert den Wert des aktuellen Abschnitts, wenn er schon gerechnet ist (kleinere
    // Nummer), sonst den des vorigen. So sind auch Kreise (LFO 1 -> LFO 2 -> LFO 1) eindeutig.
    std::array<float, numModSources> out {};

    for (int l = 0; l < numLfos; ++l)
        out[(size_t) l] = lfoSmoothed[(size_t) l] * lfoAmountSmoothed[(size_t) l];

    std::array<float, numLfos> amountNow {}, offsetNow {};

    for (int j = 0, c = 0; j < numChunks; ++j)
    {
        const int phase = (gridPhase + c) % bs;
        const int len = juce::jmin (bs - phase, numSamples - c);

        for (int m = 0; m < numMacros; ++m)
        {
            const auto& sub = lfoSub[(size_t) macroSource (m)];
            out[(size_t) macroSource (m)] = sub.empty() ? lfoSmoothed[(size_t) macroSource (m)] * macroAmountSmoothed[(size_t) m]
                                                        : sub[(size_t) juce::jmin (j, (int) sub.size() - 1)];
        }

        for (int l = 0; l < numLfos; ++l)
        {
            const auto& b = blk[(size_t) l];
            auto modValue = [&] (int t)
            {
                const auto& m = b.mods[(size_t) t];
                return m.modulates() ? out[(size_t) m.source] : 0.0f;
            };

            // Geschwindigkeit: frei in Hz (Reglerweg) oder Notenwert (Stufen der Liste)
            double inc = 0.0;

            if (b.sync)
            {
                int div = b.div;

                if (b.mods[(size_t) lfoModRate].modulates())
                {
                    const float base = (float) b.div / (float) (numLfoDivisions - 1);
                    const float norm = applyLfoTargetMod (lfoModRate, base, b.mods[(size_t) lfoModRate], modValue (lfoModRate));
                    div = juce::jlimit (0, numLfoDivisions - 1, juce::roundToInt (norm * (float) (numLfoDivisions - 1)));
                }

                const auto& d = lfoDivisions[(size_t) div];
                const double quarters = d.bars ? d.amount * barQuarters : d.amount;
                inc = bpm / 60.0 / currentSampleRate / quarters;
            }
            else
            {
                const float norm = applyLfoTargetMod (lfoModRate, b.rateNorm, b.mods[(size_t) lfoModRate], modValue (lfoModRate));
                inc = (double) lfoRateRange().convertFrom0to1 (norm) / currentSampleRate;
            }

            // Amount: Regler gleitet, die Modulation kommt ungeglaettet dazu (Quellen sind schon glatt)
            auto& amountSm = lfoAmountSmoothed[(size_t) l];

            if (phase == 0)
            {
                amountSm += (b.amountTarget - amountSm) * valueSmooth;

                if (std::abs (amountSm - b.amountTarget) < 1.0e-5f)
                    amountSm = b.amountTarget;
            }

            const float amountNorm = applyLfoTargetMod (lfoModAmount, (amountSm + 1.0f) * 0.5f,
                                                        b.mods[(size_t) lfoModAmount], modValue (lfoModAmount));
            const float amount = amountNorm * 2.0f - 1.0f;

            // Phase: Verschiebung in Perioden, laeuft im Kreis
            const float offset = applyLfoTargetMod (lfoModPhase, b.phaseNorm, b.mods[(size_t) lfoModPhase], modValue (lfoModPhase));

            // Ein Wert pro Abschnitt des Rasters (siehe processStage), neu nur an Rasterpunkten,
            // jeweils aus der Mitte des folgenden Rasterabschnitts
            auto& value = lfoSmoothed[(size_t) l];

            if (phase == 0)
            {
                const double pos = lfoPhase[(size_t) l] + (double) offset + inc * 0.5 * bs;
                value += (lfoShapeValue (b.shape, pos, l + 1) - value) * smooth;
            }

            auto& sub = lfoSub[(size_t) l];
            out[(size_t) l] = value * amount;

            if (j < (int) sub.size())
                sub[(size_t) j] = out[(size_t) l];

            lfoPhase[(size_t) l] = std::fmod (lfoPhase[(size_t) l] + inc * len, wrap);
            amountNow[(size_t) l] = amount;
            offsetNow[(size_t) l] = offset;
        }

        c += len;
    }

    for (int l = 0; l < numLfos; ++l)
    {
        // Rest des Blocks (numSamples == 0 kommt nicht vor, aber sicher ist sicher)
        if (numChunks == 0)
        {
            amountNow[(size_t) l] = lfoAmountSmoothed[(size_t) l];
            offsetNow[(size_t) l] = blk[(size_t) l].phaseNorm;
        }

        const double end = lfoPhase[(size_t) l] + (double) offsetNow[(size_t) l];
        lfoValueDisplay[(size_t) l].store (lfoSmoothed[(size_t) l], std::memory_order_relaxed);
        lfoAmountDisplay[(size_t) l].store (amountNow[(size_t) l], std::memory_order_relaxed);
        lfoOffsetDisplay[(size_t) l].store (offsetNow[(size_t) l], std::memory_order_relaxed);
        lfoPhaseDisplay[(size_t) l].store ((float) (end - std::floor (end)), std::memory_order_relaxed);
        lfoCycleDisplay[(size_t) l].store (end, std::memory_order_relaxed);
    }
}

void EQAudioProcessor::updateModulation (Stage& st, int chunk, std::array<bool, numSlots>& changed)
{
    // Geglaettete und modulierte Einstellungen fuer diesen Abschnitt; Baender, deren Werte sich
    // gegenueber den zuletzt gerechneten Filtern geaendert haben, werden markiert
    if (st.smoothing)
        advanceSmoothing (st);

    st.modState = st.smoothState;

    if (st.anyMod)
    {
        std::array<float, numModSources> values {};

        for (int l = 0; l < numModSources; ++l)
        {
            const auto& sub = lfoSub[(size_t) l];
            values[(size_t) l] = sub.empty() ? 0.0f : sub[(size_t) juce::jmin (chunk, (int) sub.size() - 1)];
        }

        applyModulation (st.modState, st.mods, values);
    }

    for (int b = 0; b < numSlots; ++b)
    {
        const auto& s = st.modState[(size_t) b];
        auto& last = st.coeffState[(size_t) b];
        changed[(size_t) b] = false;

        if (s == last)
            continue;

        // Anderer Filteraufbau (an/aus, Typ, Steilheit, Node/Range ...): alte Filter laufen aus,
        // neue starten von vorn und werden eingeblendet. Im Range-Modus haengen die Filter
        // voneinander ab, dann werden alle neu berechnet.
        const bool structure = ! sameFilterStructure (s, last, isCutSlot (b));

        if (structure)
        {
            startCrossfade (st, b, last.on);
            st.recomputeAll = st.recomputeAll || st.rangeMode;
        }

        changed[(size_t) b] = s.on;

        // Pegelerkennung folgt Typ, Freq/Q bzw. den Bereichsgrenzen
        if (s.on && (structure || s.type != last.type
                     || ! juce::exactlyEqual (s.freq, last.freq) || ! juce::exactlyEqual (s.q, last.q)
                     || ! juce::exactlyEqual (s.rangeLo, last.rangeLo) || ! juce::exactlyEqual (s.rangeHi, last.rangeHi)))
            makeSidechainCoeffs (s, currentSampleRate, st.sidechainCoeffs[(size_t) b], st.sidechainCoeffs2[(size_t) b]);

        last = s;
    }
}

void EQAudioProcessor::advanceSmoothing (Stage& st)
{
    // Ein Schritt (Dynamics::blockSize Samples) der Glaettung von smoothState zu lastState
    bool settled = true;

    // Was sich nicht gleitend aendern laesst, springt, aber erst wenn kein Ueberblenden mehr
    // laeuft, und dann fuer alle Baender gleichzeitig (im Range-Modus haengen sie voneinander ab)
    bool structureDiffers = false, crossfading = false;

    for (int b = 0; b < numSlots; ++b)
    {
        structureDiffers = structureDiffers || ! sameStructureSettings (st.smoothState[(size_t) b], st.lastState[(size_t) b]);
        crossfading = crossfading || st.xfadeActive[(size_t) b];
    }

    if (structureDiffers && ! crossfading)
    {
        for (int b = 0; b < numSlots; ++b)
            if (! sameStructureSettings (st.smoothState[(size_t) b], st.lastState[(size_t) b]))
                st.smoothState[(size_t) b] = st.lastState[(size_t) b];

        st.rangeMode = st.lastState[0].rangeMode;
    }

    const double c = smoothCoeff;

    for (int b = 0; b < numSlots; ++b)
    {
        auto& cur = st.smoothState[(size_t) b];
        const auto& target = st.lastState[(size_t) b];

        if (! sameStructureSettings (cur, target))
        {
            settled = false;   // wartet, bis das Ueberblenden fertig ist
            continue;
        }

        // Frequenz und Q gleiten im logarithmischen Mass (gleichmaessig in Oktaven), Gain,
        // Threshold und Range in dB
        bool done = glideLog (cur.freq, target.freq, c, 1.0e-4);
        done = glideLog (cur.q, target.q, c, 1.0e-4) && done;
        done = glideLinear (cur.gain, target.gain, c, 0.001f) && done;
        done = glideLinear (cur.thresh, target.thresh, c, 0.001f) && done;
        done = glideLinear (cur.range, target.range, c, 0.001f) && done;
        settled = settled && done;

        // Zeiten und Sidechain ohne Gleiten. Bereichsgrenzen im Range-Modus: siehe unten.
        cur.attack = target.attack;
        cur.release = target.release;
        cur.externalKey = target.externalKey;

        if (! cur.rangeMode)
        {
            cur.rangeLo = target.rangeLo;
            cur.rangeHi = target.rangeHi;
            cur.smoothLo = target.smoothLo;
            cur.smoothHi = target.smoothHi;
        }
    }

    // Range-Modus: Grenzen aus den geglaetteten Frequenzen (die Reihenfolge bleibt dabei erhalten)
    if (st.rangeMode)
        assignRangeBounds (st.smoothState);

    // LFO-Tiefen: gleiten ebenfalls. Ein entfernter LFO laeuft mit seinem bisherigen Wert aus,
    // ein neu zugewiesener wird von 0 eingeblendet. Bei einem anderen LFO wird erst der bisherige
    // aus- und dann der neue eingeblendet (sonst springt der Wert vom einen LFO zum anderen).
    for (int b = 0; b < numSlots; ++b)
    {
        auto& m = st.mods[(size_t) b];
        const auto& tm = st.targetMods[(size_t) b];

        for (int t = 0; t < numModTargets; ++t)
        {
            auto& lfo = m.lfo[(size_t) t];
            auto& depth = m.depth[(size_t) t];
            const int targetLfo = tm.lfo[(size_t) t];

            if (targetLfo >= 0 && lfo != targetLfo)
            {
                if (lfo >= 0 && ! glideLinear (depth, 0.0f, c, 1.0e-4f))
                {
                    settled = false;   // bisheriger LFO wird noch ausgeblendet
                    continue;
                }

                depth = 0.0f;
                lfo = targetLfo;
            }

            const float targetDepth = targetLfo >= 0 ? tm.depth[(size_t) t] : 0.0f;

            if (glideLinear (depth, targetDepth, c, 1.0e-4f))
                lfo = targetLfo;
            else
                settled = false;
        }
    }

    if (settled)
        st.smoothState = st.lastState;   // exakt auf den eingestellten Werten

    st.smoothing = ! settled;
}

void EQAudioProcessor::startCrossfade (Stage& st, int band, bool wasOn)
{
    const auto b = (size_t) band;

    // Die bisherigen Filter (Zustand und Koeffizienten) laufen weiter und werden ausgeblendet.
    // Laeuft schon ein Ueberblenden (selten, z. B. wenn sich Bereiche beim Gleiten ueberholen),
    // starten nur die neuen Filter von vorn.
    if (! st.xfadeActive[b])
    {
        st.oldStages[b] = wasOn ? st.bandStages[b] : BandStages();

        for (size_t ch = 0; ch < st.filters.size(); ++ch)
            st.oldFilters[ch][b] = st.filters[ch][b];

        st.xfade[b] = 0.0f;
        st.xfadeActive[b] = true;
    }

    resetBandState (st.index, band);   // neue Filter und Dynamik starten von vorn

    // Die neuen Filter haben noch keine Koeffizienten, von denen sie gleiten koennten (sie werden
    // im selben Abschnitt neu berechnet und dann direkt verwendet, siehe runBand in processStage)
    st.bandStages[b].numStages = 0;
    st.rampLeft[b] = 0;
}

void EQAudioProcessor::updateLatency (bool canDip)
{
    // Jeder laufende EQ mit einem Spectral-Band verzoegert um seine FFT-Groesse.
    // Die EQs liegen in Reihe, also addieren sich die Verzoegerungen.
    std::array<bool, maxEqStages> want {};
    bool change = false;

    for (size_t k = 0; k < stages.size(); ++k)
    {
        auto& st = *stages[k];
        bool any = false;

        if (st.running && ! st.stopAfterDip)
            for (const auto& s : st.lastState)
                any = any || isSpectralBand (s);

        want[k] = any;
        change = change || any != st.spectralActive.load();
    }

    // Aendert sich die Latenz waehrend des Abspielens, wird zuerst der Ausgang ausgeblendet (noch
    // mit dem bisherigen Aufbau) und erst umgeschaltet, wenn er stumm ist (applyLatencyDip).
    // Sonst (erster Block, Start der Wiedergabe) sofort.
    bool switchNow = change;

    if (canDip)
    {
        if (change && dipPhase != LatencyDip::fadeOut)
            dipPhase = LatencyDip::fadeOut;
        else if (! change && dipPhase == LatencyDip::fadeOut)
            dipPhase = LatencyDip::fadeIn;   // vor dem Umschalten wieder zurueckgenommen

        switchNow = change && dipGain <= 0.0f;
    }
    else
    {
        dipPhase = LatencyDip::none;
        dipGain = 1.0f;
    }

    if (switchNow)
    {
        int wait = 0;

        for (size_t k = 0; k < stages.size(); ++k)
        {
            auto& st = *stages[k];

            if (want[k] != st.spectralActive.load())
            {
                st.spectralActive.store (want[k]);
                st.spectral->reset();

                // Das Signal springt zeitlich: Filter und Dynamik dieses EQs starten von vorn
                // (der Ausgang ist gerade stumm)
                if (canDip)
                {
                    for (int b = 0; b < numSlots; ++b)
                    {
                        resetBandState ((int) k, b);
                        st.xfadeActive[(size_t) b] = false;
                        st.xfade[(size_t) b] = 1.0f;
                    }
                }

                // Eine frisch gestartete FFT liefert erst nach ihrer Latenz Signal
                if (want[k])
                    wait = juce::jmax (wait, st.spectral->getLatencySamples());
            }

            if (st.stopAfterDip)
            {
                st.running = false;
                st.stopAfterDip = false;
            }
        }

        if (canDip)
        {
            dipPhase = wait > 0 ? LatencyDip::wait : LatencyDip::fadeIn;
            dipWaitSamples = wait;
        }
    }

    int total = 0;

    for (auto& stPtr : stages)
        if (stPtr->spectralActive.load())
            total += stPtr->spectral->getLatencySamples();

    // Neue Latenz dem Host melden, er gleicht sie aus (Plugin Delay Compensation)
    if (total != reportedLatency)
    {
        reportedLatency = total;
        setLatencySamples (total);
        tailSeconds.store (1.0 + (double) total / currentSampleRate, std::memory_order_relaxed);
    }
}

int EQAudioProcessor::numGridChunks (int numSamples) const
{
    // Abschnitte dieses Blocks: der erste endet am naechsten Rasterpunkt, die weiteren sind
    // Dynamics::blockSize lang, der letzte endet am Blockende
    if (numSamples <= 0)
        return 0;

    const int first = juce::jmin (numSamples, Dynamics::blockSize - gridPhase);
    return 1 + (numSamples - first + Dynamics::blockSize - 1) / Dynamics::blockSize;
}

void EQAudioProcessor::applyLatencyDip (juce::AudioBuffer<float>& buffer)
{
    if (dipPhase == LatencyDip::none)
        return;

    float* const* data = buffer.getArrayOfWritePointers();
    const int numChannels = buffer.getNumChannels();

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        if (dipPhase == LatencyDip::fadeOut)
        {
            dipGain = juce::jmax (0.0f, dipGain - fadeStep);   // bleibt bei 0, bis updateLatency umschaltet
        }
        else if (dipPhase == LatencyDip::wait)
        {
            dipGain = 0.0f;

            if (--dipWaitSamples <= 0)
                dipPhase = LatencyDip::fadeIn;
        }
        else if (dipPhase == LatencyDip::fadeIn)
        {
            dipGain = juce::jmin (1.0f, dipGain + fadeStep);

            if (dipGain >= 1.0f)
                dipPhase = LatencyDip::none;
        }

        const float g = fadeCurve (dipGain);

        for (int ch = 0; ch < numChannels; ++ch)
            data[ch][i] *= g;
    }
}

bool EQAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();

    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;

    return out == layouts.getMainInputChannelSet();
}

void EQAudioProcessor::resetBandState (int stage, int band)
{
    auto& st = *stages[(size_t) stage];

    for (auto& channel : st.filters)
        for (auto& f : channel[(size_t) band])
            f.reset();

    for (auto& sc : st.sidechainFilters[(size_t) band])
        sc.reset();

    for (auto& sc : st.sidechainFilters2[(size_t) band])
        sc.reset();

    st.envelope[(size_t) band] = 0.0f;
    st.appliedDynDb[(size_t) band] = 0.0f;
    st.dynGainDisplay[(size_t) band].store (0.0f, std::memory_order_relaxed);
    st.levelDisplay[(size_t) band].store (-100.0f, std::memory_order_relaxed);
}

void EQAudioProcessor::updateFilters (int stage, bool snap)
{
    auto& st = *stages[(size_t) stage];

    std::array<BandSettings, numSlots> current;
    getStageSettings (stage, current);

    bool anyChanged = false;

    for (int b = 0; b < numSlots; ++b)
    {
        const BandSettings& s = current[(size_t) b];
        auto& last = st.lastState[(size_t) b];

        if (s == last)
            continue;

        anyChanged = true;
        last = s;

        // Spectral: an/aus und neuer Aufbau sofort. Gleitende Werte (Freq, Q ...) uebernimmt
        // processStage einmal pro Block mit den geglaetteten Werten.
        const bool spectralActive = isSpectralBand (s) && hasDynamics (s);

        if (snap || ! spectralActive || ! sameStructureSettings (st.smoothState[(size_t) b], s))
            st.spectral->setBand (b, s, spectralActive);

        // Einpolige Glaettung der Huellkurve: coeff = exp (-1 / (Zeit * Samplerate))
        st.attackCoeff[(size_t) b]  = (float) std::exp (-1.0 / (juce::jmax (0.01f, s.attack)  * 0.001 * currentSampleRate));
        st.releaseCoeff[(size_t) b] = (float) std::exp (-1.0 / (juce::jmax (0.01f, s.release) * 0.001 * currentSampleRate));
    }

    // Normalerweise gleiten die Filter in processStage zu den neuen Werten (bzw. werden
    // uebergeblendet), nur beim Sofort-Uebernehmen werden sie hier direkt neu berechnet
    if (snap)
        snapStage (st);
    else if (anyChanged)
        st.smoothing = true;
}

void EQAudioProcessor::snapStage (Stage& st)
{
    for (int b = 0; b < numSlots; ++b)
    {
        const auto& s = st.lastState[(size_t) b];

        // Zustand loeschen, wenn das Band aus ist, neu dazukommt oder sich der Filteraufbau aendert
        if (! s.on || ! sameFilterStructure (s, st.coeffState[(size_t) b], isCutSlot (b)))
            resetBandState (st.index, b);

        st.xfadeActive[(size_t) b] = false;
        st.xfade[(size_t) b] = 1.0f;

        // Dynamik abgeschaltet (Range 0 oder Cut-Filter): keine Gain-Aenderung mehr
        if (! hasDynamics (s))
        {
            st.appliedDynDb[(size_t) b] = 0.0f;
            st.envelope[(size_t) b] = 0.0f;
            st.dynGainDisplay[(size_t) b].store (0.0f, std::memory_order_relaxed);
            st.levelDisplay[(size_t) b].store (-100.0f, std::memory_order_relaxed);
        }

        // Im Spectral-Modus laufen die Filter nur mit dem statischen Gain,
        // die Dynamik passiert pro Frequenz in der FFT
        if (s.spectral)
            st.appliedDynDb[(size_t) b] = 0.0f;

        if (s.on)
            makeSidechainCoeffs (s, currentSampleRate, st.sidechainCoeffs[(size_t) b], st.sidechainCoeffs2[(size_t) b]);
    }

    // Filter direkt mit den eingestellten Werten (modulierte Baender rechnet processStage gleich
    // im ersten Abschnitt mit dem LFO neu)
    st.smoothState = st.lastState;
    st.modState = st.lastState;
    st.coeffState = st.lastState;
    st.rangeMode = st.lastState[0].rangeMode;
    st.smoothing = false;
    st.snapMods = true;
    st.recomputeAll = false;
    st.rampLeft.fill (0);   // kein Gleiten der Koeffizienten
    computeStageFilters (st.lastState, st.appliedDynDb, currentSampleRate, st.bandStages);
}

void EQAudioProcessor::pushToAnalyzer (const juce::AudioBuffer<float>& buffer, SampleFifo& fifo)
{
    const int numSamples  = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    if (numChannels == 0 || monoScratch.empty())
        return;

    const float* left  = buffer.getReadPointer (0);
    const float* right = buffer.getReadPointer (numChannels > 1 ? 1 : 0);
    const int chunk = (int) monoScratch.size();

    for (int start = 0; start < numSamples; start += chunk)
    {
        const int n = juce::jmin (chunk, numSamples - start);

        for (int i = 0; i < n; ++i)
            monoScratch[(size_t) i] = 0.5f * (left[start + i] + right[start + i]);

        fifo.push (monoScratch.data(), n);
    }
}

void EQAudioProcessor::processStage (Stage& st, float* const* channelData, int numChannels, int numSamples)
{
    // LFO-Modulation: Zuordnung fuer diesen Block lesen. Die Tiefen, mit denen gerechnet wird,
    // gleiten dorthin (advanceSmoothing). Auch nach dem Abschalten noch rechnen, bis die Filter
    // wieder auf den eingestellten Werten sind.
    for (int b = 0; b < numSlots; ++b)
        st.targetMods[(size_t) b] = readBandMod (st, b, false);   // Amount steckt in lfoSub (updateLfos)

    if (st.snapMods)
    {
        st.mods = st.targetMods;
        st.snapMods = false;
    }

    st.anyMod = false;

    for (int b = 0; b < numSlots; ++b)
    {
        st.anyMod = st.anyMod || st.mods[(size_t) b].isActive() || st.targetMods[(size_t) b].isActive();

        if (! sameMod (st.mods[(size_t) b], st.targetMods[(size_t) b]))
            st.smoothing = true;
    }

    if (st.anyMod)
        st.wasModulated = true;

    // Filter neu rechnen, solange moduliert wird oder Werte noch gleiten
    const bool runMod = st.wasModulated || st.smoothing;
    std::array<bool, numSlots> modChanged {};

    // Neue Koeffizienten (Modulation, Glaettung, Dynamik) gibt es nur an den Punkten eines
    // Rasters von Dynamics::blockSize Samples, das ueber die Audio-Bloecke hinweg durchlaeuft
    // (gridPhase). So bleibt der Abstand immer gleich, auch wenn der Host wechselnde oder
    // ungerade Blockgroessen schickt (z. B. FL Studio), und die Koeffizienten gleiten jeweils
    // genau bis zum naechsten Rasterpunkt (runStagesRamped). Seltener rechnen spart Zeit,
    // und schnell veraenderte Filter bleiben stabil.
    auto runModulation = [this, &st, &modChanged] (int chunk)
    {
        updateModulation (st, chunk, modChanged);

        if (! st.anyMod)
            st.wasModulated = false;   // Filter sind wieder auf den eingestellten Werten
    };

    // Spectral-Baender: Form und Threshold mit den modulierten bzw. geglaetteten Werten nachfuehren
    auto updateSpectralBands = [&st]
    {
        for (int b = 0; b < numSlots; ++b)
        {
            const auto& target = st.lastState[(size_t) b];

            if (isSpectralBand (target) && sameStructureSettings (st.smoothState[(size_t) b], target))
                st.spectral->setBand (b, st.modState[(size_t) b],
                                      hasDynamics (target) || st.mods[(size_t) b].modulates (modRange));
        }
    };

    const bool wasSmoothing = st.smoothing;
    bool spectralUpdateDue = false;

    if (runMod && gridPhase == 0)
    {
        runModulation (0);
        updateSpectralBands();   // einmal pro Block
    }

    // Spectral-Modus: zuerst die Dynamik pro Frequenz (Erkennung am Eingang dieses EQs),
    // danach wie gewohnt die Filter mit dem statischen Gain
    if (st.spectralActive.load (std::memory_order_relaxed))
    {
        // Baender mit Sidechain: Erkennung pro Frequenz am Signal des Quell-Bands.
        // In Abschnitten, weil der Zwischenspeicher fuer das Quell-Signal begrenzt ist.
        readSpectralKeys (st, numSamples);
        std::array<const float*, numSlots> keys {};
        std::array<float*, 2> ptrs {};

        for (int offset = 0; offset < numSamples; offset += extAudioChunk)
        {
            const int num = juce::jmin (extAudioChunk, numSamples - offset);
            fillSpectralKeys (st, numSamples, offset, num, keys);

            for (int ch = 0; ch < juce::jmin (2, numChannels); ++ch)
                ptrs[(size_t) ch] = channelData[ch] + offset;

            st.spectral->process (ptrs.data(), juce::jmin (2, numChannels), num, keys.data());
        }

        for (int b = 0; b < numSlots; ++b)
        {
            if (isSpectralBand (st.lastState[(size_t) b]) && hasDynamics (st.lastState[(size_t) b]))
            {
                st.dynGainDisplay[(size_t) b].store (st.spectral->getBandGainDb (b), std::memory_order_relaxed);
                st.levelDisplay[(size_t) b].store (st.spectral->getBandLevelDb (b), std::memory_order_relaxed);
            }
        }
    }

    readSidechainKeys (st, numSamples);

    // Verarbeitung in kurzen Abschnitten entlang des Rasters (ein Abschnitt endet spaetestens am
    // naechsten Rasterpunkt oder am Blockende): Pro Abschnitt wird zuerst der Pegel im Band
    // erkannt (am noch unbearbeiteten Signal), dann werden an einem Rasterpunkt bei Bedarf die
    // Koeffizienten mit der neuen Gain-Aenderung berechnet und schliesslich gefiltert. Es gibt
    // keinen Lookahead, die Dynamik reagiert innerhalb der Attack-Zeit plus hoechstens einem Abschnitt.
    for (int start = 0, chunk = 0, len = 0; start < numSamples; start += len, ++chunk)
    {
        const int phase = (gridPhase + start) % Dynamics::blockSize;
        const bool gridPoint = phase == 0;
        len = juce::jmin (Dynamics::blockSize - phase, numSamples - start);
        bool rangeDirty = false;

        // Vor dem Neuberechnen der Koeffizienten eines Bands: Die Filter gleiten von den bisherigen
        // zu den neuen (runStagesRamped). Laeuft noch ein Gleiten, beginnt das neue an der Stelle,
        // an der die Filter gerade sind.
        auto beginRamp = [&st] (size_t b)
        {
            auto& from = st.rampFrom[b];
            const auto& current = st.bandStages[b];

            if (st.rampLeft[b] > 0 && from.numStages == current.numStages)
            {
                const double t = (double) (coeffRampLength - st.rampLeft[b]) / (double) coeffRampLength;

                for (int si = 0; si < current.numStages; ++si)
                    from.stages[(size_t) si] = lerpCoeffs (from.stages[(size_t) si], current.stages[(size_t) si], t);
            }
            else
            {
                from = current;
            }

            st.rampLeft[b] = coeffRampLength;
        };

        if (start > 0 && gridPoint && runMod)
        {
            runModulation (chunk);
            spectralUpdateDue = true;
        }

        // Range-Modus: Aufbau geaendert (z. B. Bereich entfernt), alle Filter neu
        if (st.recomputeAll)
        {
            rangeDirty = true;
            st.recomputeAll = false;
        }

        for (size_t b = 0; b < (size_t) numSlots; ++b)
        {
            const auto& s = st.modState[b];

            if (! s.on)
                continue;

            const bool dynamic = modulatesDynamics (st, (int) b);
            const bool publish = b < (size_t) maxBands && st.publishKey[b] && ! isCutType (s.type);
            bool recompute = runMod && modChanged[b];

            // Dynamik ist aus (Range zu 0 geglitten, LFO entfernt ...): Gain-Aenderung zuruecknehmen
            if (gridPoint && ! dynamic && (! juce::exactlyEqual (st.appliedDynDb[b], 0.0f) || ! juce::exactlyEqual (st.envelope[b], 0.0f)))
            {
                recompute = recompute || ! juce::exactlyEqual (st.appliedDynDb[b], 0.0f);
                st.appliedDynDb[b] = 0.0f;
                st.envelope[b] = 0.0f;
                st.dynGainDisplay[b].store (0.0f, std::memory_order_relaxed);
                st.levelDisplay[b].store (-100.0f, std::memory_order_relaxed);
            }

            // Von LFO oder Glaettung geaenderte Baender ohne Dynamik: Filter mit den neuen Werten
            if (recompute && ! dynamic)
            {
                if (st.rangeMode)
                    rangeDirty = true;
                else
                {
                    beginRamp (b);
                    computeBandStages (s, currentSampleRate, st.bandStages[b], st.appliedDynDb[b]);
                }
            }

            if (dynamic || publish)
            {
                // Am Rasterpunkt: neue Gain-Aenderung aus dem Pegel bis hierher. Der folgende Abschnitt
                // wird erst danach erkannt (fuer den naechsten Rasterpunkt), dadurch haengt das Ergebnis
                // nicht davon ab, wie der Host die Audio-Bloecke teilt. Koeffizienten nur neu, wenn sich
                // die Gain-Aenderung merklich aendert (oder LFO bzw. Glaettung das Band veraendert haben).
                if (dynamic && gridPoint)
                {
                    const float dynDb = dynamicGainForLevel (s, juce::Decibels::gainToDecibels (st.envelope[b], -100.0f));

                    if (std::abs (dynDb - st.appliedDynDb[b]) > 0.01f || recompute)
                    {
                        st.appliedDynDb[b] = dynDb;

                        if (st.rangeMode)
                            rangeDirty = true;   // betrifft auch die Nachbarbereiche, unten alle zusammen
                        else
                        {
                            beginRamp (b);
                            computeBandStages (s, currentSampleRate, st.bandStages[b], dynDb);
                        }
                    }
                }

                // Pegelerkennung: Spitzenwert des gefilterten Signals, Stereo gekoppelt.
                // Mit Sidechain kommt der Pegel stattdessen vom Quell-Band (extPeaks).
                const bool external = dynamic && s.externalKey;
                const bool ownDetection = publish || ! external;
                const float externalPeak = external ? st.extPeaks[b][(size_t) juce::jmin (chunk,
                                                                                          SidechainKey::ringSize - 1)]
                                                    : 0.0f;
                const auto& sc  = st.sidechainCoeffs[b];
                const auto& sc2 = st.sidechainCoeffs2[b];
                const float att = st.attackCoeff[b], rel = st.releaseCoeff[b];
                const bool publishAudio = publish && st.publishAudio[b];
                const float monoScale = 1.0f / (float) juce::jmax (1, numChannels);
                float env = st.envelope[b];
                float peak = 0.0f;
                std::array<float, Dynamics::blockSize> keyAudio {};

                for (int i = 0; i < len; ++i)
                {
                    float x = 0.0f;

                    if (ownDetection)
                    {
                        float mono = 0.0f;

                        for (int ch = 0; ch < numChannels; ++ch)
                        {
                            const float y  = st.sidechainFilters[b][(size_t) ch].process (channelData[ch][start + i], sc);
                            const float y2 = st.sidechainFilters2[b][(size_t) ch].process (y, sc2);
                            x = juce::jmax (x, std::abs (y2));
                            mono += y2;
                        }

                        peak = juce::jmax (peak, x);
                        keyAudio[(size_t) i] = mono * monoScale;
                    }

                    if (external)
                        x = externalPeak;

                    const float coeff = x > env ? att : rel;
                    env = x + coeff * (env - x);
                }

                // Als Quelle: Pegel dieses Abschnitts fuer die Ziel-Baender ablegen
                if (publish)
                {
                    auto& key = sidechainBus->key (st.index, (int) b);
                    key.write (peak);

                    // Spectral-Ziele bekommen das gefilterte Signal selbst (Mono)
                    if (publishAudio)
                        key.writeAudio (keyAudio.data(), len);
                }

                if (! dynamic)
                    continue;

                st.envelope[b] = env;

                const float levelDb = juce::Decibels::gainToDecibels (env, -100.0f);
                st.levelDisplay[b].store (levelDb, std::memory_order_relaxed);
                st.dynGainDisplay[b].store (st.appliedDynDb[b], std::memory_order_relaxed);
            }
        }

        if (rangeDirty)
        {
            for (size_t b = 0; b < (size_t) numSlots; ++b)
                beginRamp (b);

            computeStageFilters (st.modState, st.appliedDynDb, currentSampleRate, st.bandStages);
        }

        // Neue Filter eines Bands: gleitend, wenn sich nur die Werte geaendert haben (gleiche
        // Stufenzahl), sonst direkt (neuer Aufbau startet ohnehin von vorn und wird uebergeblendet)
        auto runBand = [&st, len] (std::array<Biquad, maxStages>& filters, size_t b, float* data)
        {
            if (st.rampLeft[b] > 0 && st.rampFrom[b].numStages == st.bandStages[b].numStages)
                runStagesRamped (filters, st.rampFrom[b], st.bandStages[b], data, len, coeffRampLength - st.rampLeft[b]);
            else
                runStages (filters, st.bandStages[b], data, len);
        };

        modChanged.fill (false);

        // Ueberblenden: Anteil der neuen Filter am Anfang und am Ende dieses Abschnitts
        std::array<float, numSlots> fadeFrom {}, fadeTo {};

        for (size_t b = 0; b < (size_t) numSlots; ++b)
            if (st.xfadeActive[b])
            {
                fadeFrom[b] = st.xfade[b];
                fadeTo[b] = juce::jmin (1.0f, st.xfade[b] + fadeStep * (float) len);
            }

        // Filtern
        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channelData[ch] + start;

            for (size_t b = 0; b < (size_t) numSlots; ++b)
            {
                const bool on = st.modState[b].on;

                if (st.xfadeActive[b])
                {
                    // Alte Filter (bzw. unbearbeitet, wenn das Band vorher aus war) ...
                    std::array<float, Dynamics::blockSize> previous {};
                    std::copy (data, data + len, previous.begin());
                    runStages (st.oldFilters[(size_t) ch][b], st.oldStages[b], previous.data(), len);

                    // ... und neue Filter (bzw. unbearbeitet, wenn das Band jetzt aus ist), weich ueberblendet (fadeCurve)
                    if (on)
                        runBand (st.filters[(size_t) ch][b], b, data);

                    const float step = (fadeTo[b] - fadeFrom[b]) / (float) len;

                    for (int i = 0; i < len; ++i)
                    {
                        const float g = fadeCurve (fadeFrom[b] + step * (float) (i + 1));
                        data[i] = previous[(size_t) i] + g * (data[i] - previous[(size_t) i]);
                    }

                    continue;
                }

                if (on)
                    runBand (st.filters[(size_t) ch][b], b, data);
            }
        }

        for (size_t b = 0; b < (size_t) numSlots; ++b)
        {
            st.rampLeft[b] = juce::jmax (0, st.rampLeft[b] - len);

            if (! st.xfadeActive[b])
                continue;

            st.xfade[b] = fadeTo[b];

            if (fadeTo[b] >= 1.0f)
                st.xfadeActive[b] = false;   // nur noch die neuen Filter
        }
    }

    // Spectral-Baender mit den Werten des letzten Rasterpunkts (wirkt ab dem naechsten Block),
    // nach dem Gleiten genau auf die Endwerte
    if (spectralUpdateDue || (wasSmoothing && ! st.smoothing))
        updateSpectralBands();
}

void EQAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    for (int i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    const int numStages = getNumStages();
    const int numSamples = buffer.getNumSamples();
    blockNowMs = juce::Time::getMillisecondCounter();

    // Erster Block nach prepareToPlay oder Start der Wiedergabe: alle Werte sofort (ohne Gleiten
    // und Ueberblenden), damit z. B. Automation am Songanfang oder ein Export von Beginn an exakt stimmt
    bool playing = false;

    if (auto* host = getPlayHead())
        if (const auto pos = host->getPosition())
            playing = pos->getIsPlaying();

    const bool snap = snapNextBlock || (playing && ! wasPlaying);
    snapNextBlock = false;
    wasPlaying = playing;

    // Ganze EQs ein-/ausblenden geht nur, wenn das unbearbeitete Signal in den Zwischenspeicher passt
    const bool canFade = ! snap && numSamples <= (int) dryScratch[0].size();
    const bool canDip = ! snap;   // Latenzwechsel mit Aus-/Einblenden (siehe updateLatency)
    std::array<bool, maxEqStages> stageRuns {};

    for (int k = 0; k < maxEqStages; ++k)
    {
        auto& st = *stages[(size_t) k];
        const bool run = k < numStages && isStageOn (k);
        stageRuns[(size_t) k] = run;

        if (run && ! st.running)
        {
            // EQ kommt (wieder) dazu: alte Filterzustaende verwerfen, Werte sofort uebernehmen und
            // einblenden. Spectral-Baender schaltet updateLatency erst ein, wenn der Ausgang fuer
            // den Latenzwechsel ausgeblendet ist, bis dahin laeuft der EQ ohne Verzoegerung.
            for (int b = 0; b < numSlots; ++b)
                resetBandState (k, b);

            updateFilters (k, true);
            st.running = true;
            st.stopAfterDip = false;
            st.stageGain = canFade ? 0.0f : 1.0f;
        }
        else if (run)
        {
            st.stopAfterDip = false;   // wieder an, bevor er angehalten hat
            updateFilters (k, snap);

            if (snap)
                st.stageGain = 1.0f;
        }
        else if (st.running)
        {
            // EQ aus oder entfernt. Mit Spectral aendert sich dabei die Latenz: Er laeuft weiter,
            // bis der Ausgang ausgeblendet ist, und haelt dann an (updateLatency). Ohne Spectral
            // wird er unten ausgeblendet, geht das nicht, ist er sofort aus.
            if (st.spectralActive.load (std::memory_order_relaxed))
            {
                st.stopAfterDip = canDip;
                st.running = canDip;
            }
            else if (! canFade)
            {
                st.running = false;
            }
        }
    }

    updateLatency (canDip);
    updateLfos (numSamples, snap);

    // Ausgeblendete Kurven werden gar nicht erst in den FIFO geschrieben
    const bool rtaPreOn  = rtaPreParam->load()  > 0.5f;
    const bool rtaPostOn = rtaPostParam->load() > 0.5f;

    // Der Analyzer zeigt Pre/Post des EQs, der gerade im Fenster angezeigt wird
    const int viewedStage = juce::jlimit (0, numStages - 1, editorStage.load (std::memory_order_relaxed));

    const int numChannels = juce::jmin (2, buffer.getNumChannels());
    std::array<float*, 2> channelData { buffer.getWritePointer (0),
                                        buffer.getWritePointer (numChannels > 1 ? 1 : 0) };

    // Auch EQs hinter eq_count rechnen, solange sie noch ausgeblendet werden (gerade entfernt)
    for (int k = 0; k < maxEqStages; ++k)
    {
        auto& st = *stages[(size_t) k];

        if (k == viewedStage && rtaPreOn)
            pushToAnalyzer (buffer, preFifo);

        if (st.running)
        {
            // Haelt der EQ erst nach dem Ausblenden des Ausgangs an (Spectral), laeuft er bis dahin normal
            const bool active = stageRuns[(size_t) k] || st.stopAfterDip;
            const float target = active ? 1.0f : 0.0f;

            if (juce::exactlyEqual (st.stageGain, target) && active)
            {
                processStage (st, channelData.data(), numChannels, numSamples);
            }
            else
            {
                // Ein-/Ausblenden: weich (fadeCurve) zwischen unbearbeitetem und bearbeitetem Signal
                for (int ch = 0; ch < numChannels; ++ch)
                    std::copy (channelData[(size_t) ch], channelData[(size_t) ch] + numSamples, dryScratch[(size_t) ch].begin());

                processStage (st, channelData.data(), numChannels, numSamples);

                const float from = st.stageGain;
                const float step = target > from ? fadeStep : -fadeStep;

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    float* data = channelData[(size_t) ch];
                    const float* dry = dryScratch[(size_t) ch].data();
                    float g = from;

                    for (int i = 0; i < numSamples; ++i)
                    {
                        g = juce::jlimit (0.0f, 1.0f, g + step);
                        data[i] = dry[i] + fadeCurve (g) * (data[i] - dry[i]);
                    }
                }

                st.stageGain = juce::jlimit (0.0f, 1.0f, from + step * (float) numSamples);

                if (! active && st.stageGain <= 0.0f)
                    st.running = false;   // ganz ausgeblendet
            }
        }

        if (k >= numStages)
            continue;

        stageTaps[(size_t) k].push (buffer);   // nur aktiv, wenn die Instanzen-Uebersicht offen ist

        // Post des letzten EQs erst nach dem Output Gain (wie bisher)
        if (k == viewedStage && rtaPostOn && k < numStages - 1)
            pushToAnalyzer (buffer, postFifo);
    }

    // Output Gain: gleitet in etwa Smoothing::fadeMs zum neuen Wert, unabhaengig von der
    // Blockgroesse des Hosts (vorher eine Rampe ueber einen Block, bei kleinen Puffern sehr kurz)
    const float targetGain = juce::Decibels::decibelsToGain (outGainParam->load());

    if (snap)
        outGain.reset (currentSampleRate, 0.25 * Smoothing::fadeMs, targetGain);

    if (! outGain.isSettledAt (targetGain))
    {
        float* const* data = buffer.getArrayOfWritePointers();

        for (int i = 0; i < numSamples; ++i)
        {
            const float g = outGain.next (targetGain);

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                data[ch][i] *= g;
        }
    }
    else if (! juce::exactlyEqual (targetGain, 1.0f))
    {
        buffer.applyGain (targetGain);
    }

    applyLatencyDip (buffer);

    if (rtaPostOn && viewedStage == numStages - 1)
        pushToAnalyzer (buffer, postFifo);

    compareTap.push (buffer);   // nur aktiv, wenn die Instanzen-Uebersicht offen ist

    gridPhase = (gridPhase + numSamples) % Dynamics::blockSize;   // Raster laeuft im naechsten Block weiter
}

juce::AudioProcessorEditor* EQAudioProcessor::createEditor()
{
    return new EQAudioProcessorEditor (*this);
}

void EQAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());

    // Version 2: frei hinzufuegbare Baender + feste Low/High-Cut-Filter
    xml->setAttribute ("stateVersion", 2);

    if (const int w = editorWidth.load(); w > 0)
        xml->setAttribute ("editorWidth", w);

    xml->setAttribute ("zoomOn", zoomOn.load() ? 1 : 0);
    xml->setAttribute ("zoomMin", (double) zoomMinFreq.load());
    xml->setAttribute ("zoomMax", (double) zoomMaxFreq.load());
    xml->setAttribute ("editorStage", editorStage.load());
    xml->setAttribute ("rtaStyle", rtaStyle.load());
    xml->setAttribute ("rtaSpeed", rtaSpeed.load());
    xml->setAttribute ("rtaTilt", rtaTilt.load());
    xml->setAttribute ("rtaSmoothing", rtaSmoothing.load());
    xml->setAttribute ("rtaRange", rtaRange.load());
    xml->setAttribute ("rtaPeakHold", rtaPeakHold.load() ? 1 : 0);

    // Instanzen-Menue: eigener Name, Position in der Liste, ausgeblendet
    InstanceRegistry::get().saveToXml (*this, *xml);

    // Sidechain-Verbindungen (dieses Band reagiert auf ein Band einer anderen Instanz)
    {
        const juce::ScopedLock sl (linkLock);

        for (int k = 0; k < maxEqStages; ++k)
        {
            for (int b = 0; b < maxBands; ++b)
            {
                if (const auto& link = sidechainLinks[(size_t) k][(size_t) b])
                {
                    auto* e = xml->createNewChildElement ("SIDECHAIN");
                    e->setAttribute ("stage", k);
                    e->setAttribute ("band", b);
                    e->setAttribute ("source", link->sourceUid);
                    e->setAttribute ("sourceStage", link->sourceStage);
                    e->setAttribute ("sourceBand", link->sourceBand);
                }
            }
        }
    }

    copyXmlToBinary (*xml, destData);
}

namespace
{
    juce::XmlElement* findParam (juce::XmlElement& xml, const juce::String& id)
    {
        for (auto* child : xml.getChildWithTagNameIterator ("PARAM"))
            if (child->getStringAttribute ("id") == id)
                return child;

        return nullptr;
    }

    float getParamValue (juce::XmlElement& xml, const juce::String& id, float fallback)
    {
        if (auto* e = findParam (xml, id))
            return (float) e->getDoubleAttribute ("value", fallback);

        return fallback;
    }

    void setParamValue (juce::XmlElement& xml, const juce::String& id, float value)
    {
        auto* e = findParam (xml, id);

        if (e == nullptr)
        {
            e = xml.createNewChildElement ("PARAM");
            e->setAttribute ("id", id);
        }

        e->setAttribute ("value", (double) value);
    }
}

void EQAudioProcessor::migrateStateV1 (juce::XmlElement& xml)
{
    // Bis Version 0.6: 8 feste Baender, jedes konnte auch Low Cut oder High Cut sein
    // (Standard: Band 1 = Low Cut, Band 8 = High Cut). Jetzt sind Low Cut und High Cut eigene
    // Filter. Das erste Low-Cut- und das erste High-Cut-Band werden dorthin verschoben,
    // eingeschaltete Baender bleiben als Baender erhalten, ausgeschaltete verschwinden.
    // Der Klang des alten Projekts bleibt dadurch gleich.
    constexpr int oldNumBands = 8;
    bool lowCutDone = false, highCutDone = false;

    for (int b = 0; b < oldNumBands; ++b)
    {
        const bool on  = getParamValue (xml, paramId (b, "on"), 0.0f) > 0.5f;
        const int type = juce::roundToInt (getParamValue (xml, paramId (b, "type"), (float) typePeak));
        bool used = on;

        const bool toLowCut  = (type == typeLowCut  && ! lowCutDone);
        const bool toHighCut = (type == typeHighCut && ! highCutDone);

        if (toLowCut || toHighCut)
        {
            const int slot = toLowCut ? lowCutSlot : highCutSlot;

            for (auto* suffix : { "on", "freq", "slope", "q" })
                if (auto* e = findParam (xml, paramId (b, suffix)))
                    setParamValue (xml, paramId (slot, suffix), (float) e->getDoubleAttribute ("value"));

            (toLowCut ? lowCutDone : highCutDone) = true;
            used = false;
        }

        setParamValue (xml, paramId (b, "used"), used ? 1.0f : 0.0f);
    }

    // Kein Cut im alten Projekt: festen Filter ausschalten, sonst wuerde sich der Klang aendern
    if (! lowCutDone)  setParamValue (xml, paramId (lowCutSlot,  "on"), 0.0f);
    if (! highCutDone) setParamValue (xml, paramId (highCutSlot, "on"), 0.0f);

    // Alle weiteren Baender sind in alten Projekten nicht vorhanden
    for (int b = oldNumBands; b < maxBands; ++b)
        setParamValue (xml, paramId (b, "used"), 0.0f);
}

void EQAudioProcessor::addMissingParameters (juce::XmlElement& xml) const
{
    // Fehlt ein Parameter im gespeicherten Zustand (aeltere Version), bekommt er seinen
    // Standardwert. Sonst wuerde er den zuletzt eingestellten Wert behalten.
    for (auto* param : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (findParam (xml, rp->getParameterID()) == nullptr)
                setParamValue (xml, rp->getParameterID(), rp->convertFrom0to1 (rp->getDefaultValue()));
}

void EQAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));

    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        // Fenstergroesse und Zoom gehoeren nicht zu den Parametern -> vor dem Laden herausnehmen
        // (alte Projekte ohne diesen Eintrag oeffnen in der Grundgroesse)
        editorWidth.store (xml->getIntAttribute ("editorWidth", 0));
        zoomOn.store (xml->getIntAttribute ("zoomOn", 0) != 0);
        zoomMinFreq.store ((float) xml->getDoubleAttribute ("zoomMin", 20.0));
        zoomMaxFreq.store ((float) xml->getDoubleAttribute ("zoomMax", 20000.0));
        editorStage.store (juce::jlimit (0, maxEqStages - 1, xml->getIntAttribute ("editorStage", 0)));

        // RTA-Darstellung (Projekte vor 0.16 haben das nicht -> Standard wie bisher)
        rtaStyle.store     (juce::jlimit (0, 6, xml->getIntAttribute ("rtaStyle", 0)));
        rtaSpeed.store     (juce::jlimit (0, 2, xml->getIntAttribute ("rtaSpeed", 1)));
        rtaTilt.store      (juce::jlimit (0, 3, xml->getIntAttribute ("rtaTilt", 0)));
        rtaSmoothing.store (juce::jlimit (0, 3, xml->getIntAttribute ("rtaSmoothing", 0)));
        rtaRange.store     (juce::jlimit (0, 2, xml->getIntAttribute ("rtaRange", 1)));
        rtaPeakHold.store  (xml->getIntAttribute ("rtaPeakHold", 0) != 0);

        const int version = xml->getIntAttribute ("stateVersion", 1);

        for (auto* attr : { "editorWidth", "zoomOn", "zoomMin", "zoomMax", "editorStage", "stateVersion",
                            "rtaStyle", "rtaSpeed", "rtaTilt", "rtaSmoothing", "rtaRange", "rtaPeakHold" })
            xml->removeAttribute (attr);

        if (version < 2)
            migrateStateV1 (*xml);

        // Fehlende Parameter (z. B. EQ 2..4 und eq_count aus Projekten vor Version 0.10)
        // bekommen ihre Standardwerte -> ein EQ, Klang unveraendert
        addMissingParameters (*xml);

        // Sidechain-Verbindungen (gehoeren nicht zu den Parametern -> herausnehmen)
        {
            const juce::ScopedLock sl (linkLock);

            for (auto& row : sidechainLinks)
                row.fill (std::nullopt);

            while (auto* e = xml->getChildByName ("SIDECHAIN"))
            {
                const int k = e->getIntAttribute ("stage", -1), b = e->getIntAttribute ("band", -1);

                if (k >= 0 && k < maxEqStages && b >= 0 && b < maxBands)
                    sidechainLinks[(size_t) k][(size_t) b] = SidechainLink { e->getStringAttribute ("source"),
                                                                             e->getIntAttribute ("sourceStage"),
                                                                             e->getIntAttribute ("sourceBand") };
                xml->removeChildElement (e, true);
            }
        }

        // uebernimmt die gespeicherte Kennung und sucht danach alle Sidechain-Quellen neu
        InstanceRegistry::get().loadFromXml (*this, *xml);   // entfernt seine Eintraege aus xml

        apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }
}

EQAudioProcessor::~EQAudioProcessor()
{
    InstanceRegistry::get().remove (*this);
}

void EQAudioProcessor::updateTrackProperties (const TrackProperties& properties)
{
    // Unbekannte Farbe meldet JUCE als transparentBlack
    std::optional<juce::Colour> colour;

    if (! properties.colour.isTransparent())
        colour = properties.colour;

    InstanceRegistry::get().setTrackInfo (*this, properties.name, colour);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new EQAudioProcessor();
}
