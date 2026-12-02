#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SpectralDynamics.h"

namespace
{
    constexpr std::array<float, numBands> defaultFreqs { 20.0f, 120.0f, 300.0f, 700.0f, 1600.0f, 3500.0f, 7000.0f, 20000.0f };

    // Shelving-Filter 1. Ordnung (6 dB/Oktave). JUCE bietet dafuer keine fertige Funktion,
    // deshalb wird hier ein analoger Prototyp per bilinearer Transformation umgesetzt.
    // Bei der Eckfrequenz liegt jeweils die halbe Verstaerkung (in dB) an.
    StageCoeffs makeFirstOrderLowShelf (double sampleRate, float freq, float gainFactor)
    {
        const double k  = std::tan (juce::MathConstants<double>::pi * (double) freq / sampleRate);
        const double rg = std::sqrt ((double) gainFactor);

        return StageCoeffs::fromArray (std::array<float, 4> { (float) (1.0 + k * rg),
                                                              (float) (k * rg - 1.0),
                                                              (float) (1.0 + k / rg),
                                                              (float) (k / rg - 1.0) });
    }

    StageCoeffs makeFirstOrderHighShelf (double sampleRate, float freq, float gainFactor)
    {
        const double k  = std::tan (juce::MathConstants<double>::pi * (double) freq / sampleRate);
        const double g  = (double) gainFactor;
        const double rg = std::sqrt (g);

        return StageCoeffs::fromArray (std::array<float, 4> { (float) (g + k * rg),
                                                              (float) (k * rg - g),
                                                              (float) (1.0 + k * rg),
                                                              (float) (k * rg - 1.0) });
    }

    int defaultTypeForBand (int band)
    {
        // Band 1 = Low Cut, Band 8 = High Cut. Die Startfrequenzen (20 Hz / 20 kHz) sind so gewaehlt,
        // dass beide beim Einfuegen des Plugins praktisch nichts veraendern.
        if (band == 0)            return typeLowCut;
        if (band == numBands - 1) return typeHighCut;
        return typePeak;
    }
}

//==============================================================================
void computeBandStages (const BandSettings& s, double sampleRate, BandStages& result, float gainOffsetDb)
{
    // ArrayCoefficients liefern die Werte direkt als std::array, ohne Speicherallokation
    using Coeffs = juce::dsp::IIR::ArrayCoefficients<float>;

    result.numStages = 0;
    const float gainDb = s.gain + gainOffsetDb;

    const float freq  = juce::jlimit (20.0f, (float) (sampleRate * 0.49), s.freq);
    const float q     = juce::jmax (0.05f, s.q);
    const int   order = slopeOrders[(size_t) juce::jlimit (0, numSlopes - 1, s.slopeIndex)];

    auto add = [&result] (const StageCoeffs& c)
    {
        if (result.numStages < maxStages)
            result.stages[(size_t) result.numStages++] = c;
    };

    // Peak: immer ein Biquad (12 dB/Oktave), die Ordnung hat hier keine Wirkung
    if (s.type == typePeak)
    {
        add (StageCoeffs::fromArray (Coeffs::makePeakFilter (sampleRate, freq, q, juce::Decibels::decibelsToGain (gainDb))));
        return;
    }

    const int  numBiquads    = order / 2;
    const bool hasFirstOrder = (order % 2) == 1;

    // Shelf: Reihenschaltung gleicher Stufen, der Gain wird gleichmaessig verteilt
    if (s.type == typeLowShelf || s.type == typeHighShelf)
    {
        const bool low = (s.type == typeLowShelf);
        const int totalStages = numBiquads + (hasFirstOrder ? 1 : 0);
        const float stageGain = juce::Decibels::decibelsToGain (gainDb / (float) totalStages);

        if (hasFirstOrder)
            add (low ? makeFirstOrderLowShelf  (sampleRate, freq, stageGain)
                     : makeFirstOrderHighShelf (sampleRate, freq, stageGain));

        for (int i = 0; i < numBiquads; ++i)
            add (StageCoeffs::fromArray (low ? Coeffs::makeLowShelf  (sampleRate, freq, q, stageGain)
                                             : Coeffs::makeHighShelf (sampleRate, freq, q, stageGain)));

        return;
    }

    // Low Cut (Hochpass) / High Cut (Tiefpass): Butterworth-Kaskade
    const bool highPass = (s.type == typeLowCut);

    if (hasFirstOrder)
        add (StageCoeffs::fromArray (highPass ? Coeffs::makeFirstOrderHighPass (sampleRate, freq)
                                              : Coeffs::makeFirstOrderLowPass  (sampleRate, freq)));

    for (int k = 0; k < numBiquads; ++k)
    {
        const float angle = (2.0f * (float) k + 1.0f) * juce::MathConstants<float>::pi
                          / (2.0f * (float) order);
        float stageQ = 1.0f / (2.0f * std::sin (angle));

        // Der Q-Regler (in der Oberflaeche "Reso") wirkt auf die Stufe mit der staerksten Resonanz.
        // q = 0.71 entspricht dem reinen Butterworth-Verlauf ohne Ueberhoehung, groessere Werte
        // ergeben unabhaengig von der Flankensteilheit etwa die Spitze aus resonancePeakDb().
        if (k == 0)
            stageQ *= q / 0.7071f;

        add (StageCoeffs::fromArray (highPass ? Coeffs::makeHighPass (sampleRate, freq, stageQ)
                                              : Coeffs::makeLowPass  (sampleRate, freq, stageQ)));
    }
}

StageCoeffs makeSidechainCoeffs (const BandSettings& s, double sampleRate)
{
    using Coeffs = juce::dsp::IIR::ArrayCoefficients<float>;

    const float freq = juce::jlimit (20.0f, (float) (sampleRate * 0.49), s.freq);

    if (s.type == typeLowShelf)
        return StageCoeffs::fromArray (Coeffs::makeLowPass (sampleRate, freq, flatCutQ));

    if (s.type == typeHighShelf)
        return StageCoeffs::fromArray (Coeffs::makeHighPass (sampleRate, freq, flatCutQ));

    // Bandpass mit 0 dB in der Mitte: je hoeher Q, desto schmaler der erkannte Bereich
    return StageCoeffs::fromArray (Coeffs::makeBandPass (sampleRate, freq, juce::jmax (0.1f, s.q)));
}

//==============================================================================
EQAudioProcessor::EQAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createLayout()),
      spectral (std::make_unique<SpectralDynamics>())
{
    for (int b = 0; b < numBands; ++b)
    {
        auto& p = params[(size_t) b];
        p.on    = apvts.getRawParameterValue (paramId (b, "on"));
        p.type  = apvts.getRawParameterValue (paramId (b, "type"));
        p.slope = apvts.getRawParameterValue (paramId (b, "slope"));
        p.freq  = apvts.getRawParameterValue (paramId (b, "freq"));
        p.gain  = apvts.getRawParameterValue (paramId (b, "gain"));
        p.q     = apvts.getRawParameterValue (paramId (b, "q"));
        p.thresh = apvts.getRawParameterValue (paramId (b, "thresh"));
        p.range  = apvts.getRawParameterValue (paramId (b, "range"));
        p.attack  = apvts.getRawParameterValue (paramId (b, "attack"));
        p.release = apvts.getRawParameterValue (paramId (b, "release"));
        p.spectral = apvts.getRawParameterValue (paramId (b, "spectral"));

        levelDisplay[(size_t) b].store (-100.0f);   // noch kein Signal erkannt
    }

    outGainParam   = apvts.getRawParameterValue (ParamIDs::outGain);
    rtaPreParam    = apvts.getRawParameterValue (ParamIDs::rtaPre);
    rtaPostParam   = apvts.getRawParameterValue (ParamIDs::rtaPost);
}

juce::AudioProcessorValueTreeState::ParameterLayout EQAudioProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    for (int b = 0; b < numBands; ++b)
    {
        const String name = "Band " + String (b + 1);
        const int defaultType = defaultTypeForBand (b);
        const bool isShelfDefault = (defaultType != typePeak);

        layout.add (std::make_unique<AudioParameterBool> (
            ParameterID { paramId (b, "on"), 1 }, name + " On", defaultType != typePeak));   // nur Band 1 und 8 aktiv

        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { paramId (b, "type"), 1 }, name + " Type", bandTypeNames(), defaultType));

        layout.add (std::make_unique<AudioParameterChoice> (
            ParameterID { paramId (b, "slope"), 1 }, name + " Slope", slopeNames(), 1));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "freq"), 1 },
            name + " Freq",
            NormalisableRange<float> (20.0f, 20000.0f, 0.01f, 0.3f),
            defaultFreqs[(size_t) b],
            AudioParameterFloatAttributes()
                .withLabel ("Hz")
                .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " Hz"; })));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "gain"), 1 },
            name + " Gain",
            NormalisableRange<float> (-18.0f, 18.0f, 0.1f),
            0.0f,
            AudioParameterFloatAttributes()
                .withLabel ("dB")
                .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "q"), 1 },
            name + " Q",
            NormalisableRange<float> (0.1f, 10.0f, 0.01f, 0.5f),
            isShelfDefault ? flatCutQ : 1.0f,
            AudioParameterFloatAttributes()
                .withStringFromValueFunction ([] (float v, int) { return String (v, 2); })));

        // Dynamik: ueberschreitet der Pegel im Band den Threshold, aendert sich der Gain
        // um bis zu "Range" dB (negativ = absenken, positiv = anheben, 0 = aus)
        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "thresh"), 1 },
            name + " Threshold",
            NormalisableRange<float> (Dynamics::minThreshDb, Dynamics::maxThreshDb, 0.1f),
            0.0f,
            AudioParameterFloatAttributes()
                .withLabel ("dB")
                .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "range"), 1 },
            name + " Range",
            NormalisableRange<float> (-Dynamics::maxRangeDb, Dynamics::maxRangeDb, 0.1f),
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
            ParameterID { paramId (b, "attack"), 1 },
            name + " Attack", attackRange, Dynamics::defaultAttackMs,
            AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction (msText)));

        layout.add (std::make_unique<AudioParameterFloat> (
            ParameterID { paramId (b, "release"), 1 },
            name + " Release", releaseRange, Dynamics::defaultReleaseMs,
            AudioParameterFloatAttributes().withLabel ("ms").withStringFromValueFunction (msText)));

        // Spectral-Modus: statt des ganzen Bands werden nur die einzelnen Frequenzen im Band
        // geregelt, die den Threshold ueberschreiten (FFT-basiert, bringt etwas Latenz)
        layout.add (std::make_unique<AudioParameterBool> (
            ParameterID { paramId (b, "spectral"), 1 }, name + " Spectral", false));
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

    return layout;
}

BandSettings EQAudioProcessor::getBandSettings (int band) const
{
    const auto& p = params[(size_t) band];

    BandSettings s;
    s.on         = p.on->load() > 0.5f;
    s.type       = juce::jlimit (0, (int) numTypes - 1, juce::roundToInt (p.type->load()));
    s.slopeIndex = juce::jlimit (0, numSlopes - 1, juce::roundToInt (p.slope->load()));
    s.freq       = p.freq->load();
    s.gain       = p.gain->load();
    s.q          = p.q->load();
    s.thresh     = p.thresh->load();
    s.range      = p.range->load();
    s.attack     = p.attack->load();
    s.release    = p.release->load();
    s.spectral   = p.spectral->load() > 0.5f;
    return s;
}

void EQAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    spectral->prepare (sampleRate, juce::jmax (1, getTotalNumOutputChannels()));

    for (int b = 0; b < numBands; ++b)
        resetBandState (b);

    monoScratch.assign ((size_t) juce::jmax (1, samplesPerBlock), 0.0f);
    lastOutGain = juce::Decibels::decibelsToGain (outGainParam->load());

    // Erzwingt ein komplettes Neuberechnen aller Koeffizienten
    for (auto& s : lastState)
    {
        s = BandSettings();
        s.freq = -1.0f;
    }

    updateFilters();

    // Latenz schon hier melden, damit der Host sie von Anfang an ausgleicht
    bool anySpectral = false;

    for (const auto& s : lastState)
        anySpectral = anySpectral || isSpectralBand (s);

    spectralActive.store (anySpectral);
    setLatencySamples (anySpectral ? spectral->getLatencySamples() : 0);
}

EQAudioProcessor::~EQAudioProcessor() = default;

float EQAudioProcessor::getSpectralGainDb (double frequency) const
{
    return isSpectralProcessingActive() ? spectral->getDisplayGainDb (frequency) : 0.0f;
}

void EQAudioProcessor::updateSpectralState()
{
    bool any = false;

    for (const auto& s : lastState)
        any = any || isSpectralBand (s);

    if (any == spectralActive.load())
        return;

    // Beim Ein-/Ausschalten des Spectral-Modus aendert sich die Latenz. Der Host gleicht sie
    // aus (Plugin Delay Compensation), beim Umschalten kann es kurz knacken.
    spectralActive.store (any);
    spectral->reset();
    setLatencySamples (any ? spectral->getLatencySamples() : 0);
}

bool EQAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();

    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;

    return out == layouts.getMainInputChannelSet();
}

void EQAudioProcessor::resetBandState (int band)
{
    for (auto& channel : filters)
        for (auto& stage : channel[(size_t) band])
            stage.reset();

    for (auto& sc : sidechainFilters[(size_t) band])
        sc.reset();

    envelope[(size_t) band] = 0.0f;
    appliedDynDb[(size_t) band] = 0.0f;
    dynGainDisplay[(size_t) band].store (0.0f, std::memory_order_relaxed);
    levelDisplay[(size_t) band].store (-100.0f, std::memory_order_relaxed);
}

void EQAudioProcessor::updateFilters()
{
    for (int b = 0; b < numBands; ++b)
    {
        const BandSettings s = getBandSettings (b);

        auto& last = lastState[(size_t) b];
        if (s == last)
            continue;

        const bool wasOn = last.on;
        const bool structureChanged = (s.type != last.type) || (s.slopeIndex != last.slopeIndex)
                                   || (s.spectral != last.spectral);
        last = s;

        spectral->setBand (b, s, isSpectralBand (s) && hasDynamics (s));

        if (! s.on)
        {
            resetBandState (b);
            continue;
        }

        // Zustand loeschen, wenn das Band neu eingeschaltet wird oder sich die Struktur aendert
        if (! wasOn || structureChanged)
            resetBandState (b);

        // Dynamik abgeschaltet (Range 0 oder Cut-Filter): keine Gain-Aenderung mehr
        if (! hasDynamics (s))
        {
            appliedDynDb[(size_t) b] = 0.0f;
            envelope[(size_t) b] = 0.0f;
            dynGainDisplay[(size_t) b].store (0.0f, std::memory_order_relaxed);
            levelDisplay[(size_t) b].store (-100.0f, std::memory_order_relaxed);
        }

        // Im Spectral-Modus laufen die Filter nur mit dem statischen Gain,
        // die Dynamik passiert pro Frequenz in der FFT
        if (s.spectral)
            appliedDynDb[(size_t) b] = 0.0f;

        computeBandStages (s, currentSampleRate, bandStages[(size_t) b], appliedDynDb[(size_t) b]);
        sidechainCoeffs[(size_t) b] = makeSidechainCoeffs (s, currentSampleRate);

        // Einpolige Glaettung der Huellkurve: coeff = exp (-1 / (Zeit * Samplerate))
        attackCoeff[(size_t) b]  = (float) std::exp (-1.0 / (juce::jmax (0.01f, s.attack)  * 0.001 * currentSampleRate));
        releaseCoeff[(size_t) b] = (float) std::exp (-1.0 / (juce::jmax (0.01f, s.release) * 0.001 * currentSampleRate));
    }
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

void EQAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    for (int i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    updateFilters();
    updateSpectralState();

    // Ausgeblendete Kurven werden gar nicht erst in den FIFO geschrieben
    const bool rtaPreOn  = rtaPreParam->load()  > 0.5f;
    const bool rtaPostOn = rtaPostParam->load() > 0.5f;

    if (rtaPreOn)
        pushToAnalyzer (buffer, preFifo);

    const int numSamples  = buffer.getNumSamples();
    const int numChannels = juce::jmin (2, buffer.getNumChannels());
    std::array<float*, 2> channelData { buffer.getWritePointer (0),
                                        buffer.getWritePointer (numChannels > 1 ? 1 : 0) };

    // Spectral-Modus: zuerst die Dynamik pro Frequenz (Erkennung am unbearbeiteten Eingang),
    // danach wie gewohnt die Filter mit dem statischen Gain
    if (spectralActive.load (std::memory_order_relaxed))
    {
        spectral->process (channelData.data(), numChannels, numSamples);

        for (int b = 0; b < numBands; ++b)
        {
            if (isSpectralBand (lastState[(size_t) b]) && hasDynamics (lastState[(size_t) b]))
            {
                dynGainDisplay[(size_t) b].store (spectral->getBandGainDb (b), std::memory_order_relaxed);
                levelDisplay[(size_t) b].store (spectral->getBandLevelDb (b), std::memory_order_relaxed);
            }
        }
    }

    // Verarbeitung in kurzen Abschnitten: Pro Abschnitt wird zuerst der Pegel im Band erkannt
    // (am noch unbearbeiteten Signal), dann werden bei Bedarf die Koeffizienten mit der neuen
    // Gain-Aenderung berechnet und schliesslich gefiltert. Es gibt keinen Lookahead, die
    // Dynamik reagiert innerhalb der Attack-Zeit plus hoechstens einem Abschnitt.
    for (int start = 0; start < numSamples; start += Dynamics::blockSize)
    {
        const int len = juce::jmin (Dynamics::blockSize, numSamples - start);

        for (size_t b = 0; b < (size_t) numBands; ++b)
        {
            const auto& s = lastState[b];

            if (! s.on)
                continue;

            if (hasDynamics (s) && ! s.spectral)
            {
                // Pegelerkennung: Spitzenwert des gefilterten Signals, Stereo gekoppelt
                const auto& sc = sidechainCoeffs[b];
                const float att = attackCoeff[b], rel = releaseCoeff[b];
                float env = envelope[b];

                for (int i = 0; i < len; ++i)
                {
                    float x = 0.0f;

                    for (int ch = 0; ch < numChannels; ++ch)
                        x = juce::jmax (x, std::abs (sidechainFilters[b][(size_t) ch].process (channelData[(size_t) ch][start + i], sc)));

                    const float coeff = x > env ? att : rel;
                    env = x + coeff * (env - x);
                }

                envelope[b] = env;

                const float levelDb = juce::Decibels::gainToDecibels (env, -100.0f);
                const float dynDb   = dynamicGainForLevel (s, levelDb);

                // Koeffizienten nur neu berechnen, wenn sich die Gain-Aenderung merklich aendert
                if (std::abs (dynDb - appliedDynDb[b]) > 0.01f)
                {
                    appliedDynDb[b] = dynDb;
                    computeBandStages (s, currentSampleRate, bandStages[b], dynDb);
                }

                levelDisplay[b].store (levelDb, std::memory_order_relaxed);
                dynGainDisplay[b].store (appliedDynDb[b], std::memory_order_relaxed);
            }
        }

        // Filtern
        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channelData[(size_t) ch] + start;

            for (size_t b = 0; b < (size_t) numBands; ++b)
            {
                if (! lastState[b].on)
                    continue;

                const auto& stages = bandStages[b];

                for (int st = 0; st < stages.numStages; ++st)
                {
                    auto& filter = filters[(size_t) ch][b][(size_t) st];
                    const auto& c = stages.stages[(size_t) st];

                    for (int i = 0; i < len; ++i)
                        data[i] = filter.process (data[i], c);
                }
            }
        }
    }

    // Output Gain (mit kurzer Rampe gegen Knacken)
    const float targetGain = juce::Decibels::decibelsToGain (outGainParam->load());

    if (juce::approximatelyEqual (targetGain, lastOutGain))
    {
        if (! juce::approximatelyEqual (targetGain, 1.0f))
            buffer.applyGain (targetGain);
    }
    else
    {
        buffer.applyGainRamp (0, buffer.getNumSamples(), lastOutGain, targetGain);
    }

    lastOutGain = targetGain;

    if (rtaPostOn)
        pushToAnalyzer (buffer, postFifo);
}

juce::AudioProcessorEditor* EQAudioProcessor::createEditor()
{
    return new EQAudioProcessorEditor (*this);
}

void EQAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());

    if (const int w = editorWidth.load(); w > 0)
        xml->setAttribute ("editorWidth", w);

    copyXmlToBinary (*xml, destData);
}

void EQAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));

    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        // Fenstergroesse gehoert nicht zu den Parametern -> vor dem Laden herausnehmen
        // (alte Projekte ohne diesen Eintrag oeffnen in der Grundgroesse)
        editorWidth.store (xml->getIntAttribute ("editorWidth", 0));
        xml->removeAttribute ("editorWidth");

        apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new EQAudioProcessor();
}
