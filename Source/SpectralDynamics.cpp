#include "SpectralDynamics.h"

namespace
{
    constexpr int maxFftOrder = 13;                         // 8192 bei 176,4/192 kHz
    constexpr int maxDisplayBins = (1 << maxFftOrder) / 2 + 1;
    constexpr int overlap = 4;                              // 75 % Ueberlappung
    constexpr float minWeight = 0.001f;                     // darunter reagiert ein Bin nicht mehr
}

int SpectralDynamics::fftOrderForSampleRate (double sr)
{
    if (sr <= 50000.0)  return 11;   // 2048
    if (sr <= 100000.0) return 12;   // 4096
    return maxFftOrder;              // 8192
}

void SpectralDynamics::prepare (double newSampleRate, int maxChannels)
{
    sampleRate  = newSampleRate;
    numChannels = juce::jlimit (1, 2, maxChannels);
    fftOrder    = fftOrderForSampleRate (sampleRate);
    fftSize     = 1 << fftOrder;
    hopSize     = fftSize / overlap;
    numBins     = fftSize / 2 + 1;

    fft = std::make_unique<juce::dsp::FFT> (fftOrder);

    // Periodisches Hann-Fenster: Analyse x Synthese ergibt bei 75 % Ueberlappung in der Summe
    // ueberall genau 1.5 -> mit outputNorm ausgleichen, dann ist die Rekonstruktion exakt.
    window.resize ((size_t) fftSize);
    double windowSum = 0.0, windowSqSum = 0.0;

    for (int n = 0; n < fftSize; ++n)
    {
        const double w = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * n / fftSize);
        window[(size_t) n] = (float) w;
        windowSum   += w;
        windowSqSum += w * w;
    }

    levelNorm  = (float) (2.0 / windowSum);                  // Sinus mit Amplitude 1 -> 1.0
    outputNorm = (float) ((double) hopSize / windowSqSum);   // = 1 / 1.5

    inBuf.assign  ((size_t) numChannels, std::vector<float> ((size_t) fftSize, 0.0f));
    outBuf.assign ((size_t) numChannels, std::vector<float> ((size_t) fftSize, 0.0f));
    fftBuf.assign ((size_t) numChannels, std::vector<float> ((size_t) fftSize * 2, 0.0f));

    binLevelDb.assign     ((size_t) numBins, -100.0f);
    keyLevelDb.assign     ((size_t) numBins, -100.0f);
    keyFft.assign         ((size_t) fftSize * 2, 0.0f);
    gainDb.assign         ((size_t) numBins, 0.0f);
    dilatedGainDb.assign  ((size_t) numBins, 0.0f);
    smoothedGainDb.assign ((size_t) numBins, 0.0f);
    gainLin.assign        ((size_t) numBins, 1.0f);

    for (auto& b : bands)
    {
        b.weight.assign   ((size_t) numBins, 0.0f);
        b.envelope.assign ((size_t) numBins, 0.0f);
        b.keyIn.assign    ((size_t) fftSize, 0.0f);   // nur bei Sidechain benutzt
        b.active = false;
        b.settings.freq = -1.0f;   // erzwingt Neuberechnung beim naechsten setBand
        b.firstBin = 0;
        b.lastBin = -1;
    }

    if (displayGainDb == nullptr)
        displayGainDb = std::make_unique<std::atomic<float>[]> ((size_t) maxDisplayBins);

    displayBinHz.store (getBinWidthHz());
    displayNumBins.store (numBins);

    reset();
}

void SpectralDynamics::reset()
{
    for (auto& v : inBuf)  std::fill (v.begin(), v.end(), 0.0f);
    for (auto& v : outBuf) std::fill (v.begin(), v.end(), 0.0f);

    fillPos = fftSize - hopSize;
    readPos = 0;

    for (auto& b : bands)
    {
        std::fill (b.envelope.begin(), b.envelope.end(), 0.0f);
        std::fill (b.keyIn.begin(), b.keyIn.end(), 0.0f);
    }

    if (displayGainDb != nullptr)
        for (int k = 0; k < maxDisplayBins; ++k)
            displayGainDb[(size_t) k].store (0.0f, std::memory_order_relaxed);

    for (int b = 0; b < numSlots; ++b)
    {
        bandGainDisplay[(size_t) b].store (0.0f, std::memory_order_relaxed);
        bandLevelDisplay[(size_t) b].store (-100.0f, std::memory_order_relaxed);
    }
}

void SpectralDynamics::setBand (int index, const BandSettings& s, bool active)
{
    auto& b = bands[(size_t) index];

    if (! active)
    {
        if (b.active)
        {
            b.active = false;
            std::fill (b.envelope.begin(), b.envelope.end(), 0.0f);
            bandGainDisplay[(size_t) index].store (0.0f, std::memory_order_relaxed);
            bandLevelDisplay[(size_t) index].store (-100.0f, std::memory_order_relaxed);
        }

        return;
    }

    // Die Form haengt nur von Typ, Ordnung, Freq, Q und dem Vorzeichen der Range ab
    const bool shapeChanged = ! b.active
                           || b.settings.type != s.type || b.settings.slopeIndex != s.slopeIndex
                           || ! juce::exactlyEqual (b.settings.freq, s.freq)
                           || ! juce::exactlyEqual (b.settings.q, s.q)
                           || (b.settings.range < 0.0f) != (s.range < 0.0f)
                           || b.settings.rangeMode != s.rangeMode
                           || ! juce::exactlyEqual (b.settings.rangeLo, s.rangeLo)
                           || ! juce::exactlyEqual (b.settings.rangeHi, s.rangeHi)
                           || b.settings.smoothLo != s.smoothLo || b.settings.smoothHi != s.smoothHi;

    if (! b.active)
        std::fill (b.envelope.begin(), b.envelope.end(), 0.0f);

    // Sidechain an/aus: Erkennung startet neu (anderes Signal)
    if (! b.active || b.settings.externalKey != s.externalKey)
    {
        std::fill (b.envelope.begin(), b.envelope.end(), 0.0f);
        std::fill (b.keyIn.begin(), b.keyIn.end(), 0.0f);
    }

    b.active   = true;
    b.settings = s;

    // Hop-Abstand als Zeitschritt der Huellkurve
    const double hopMs = 1000.0 * hopSize / sampleRate;
    b.attackCoeff  = (float) std::exp (-hopMs / juce::jmax (0.01, (double) s.attack));
    b.releaseCoeff = (float) std::exp (-hopMs / juce::jmax (0.01, (double) s.release));

    if (! shapeChanged)
        return;

    // Gewicht pro Bin = Kurvenform des Bands (in dB) bei voller Range, normiert auf 0..1.
    // Der statische Gain spielt keine Rolle, nur die Form.
    BandSettings shape = s;
    shape.gain = 0.0f;
    const float refDb = s.range < 0.0f ? -12.0f : 12.0f;

    BandStages stages;

    if (s.rangeMode)
        computeRangeShapeStages (shape, sampleRate, stages, refDb);   // Bereich: innen voll, aussen nichts
    else
        computeBandStages (shape, sampleRate, stages, refDb);

    b.firstBin = numBins;
    b.lastBin  = -1;
    float maxWeight = 0.0f;
    const double binHz = getBinWidthHz();

    for (int k = 0; k < numBins; ++k)
    {
        // Bin 0 (Gleichanteil) bekommt die Werte von Bin 1, sonst waere die Frequenz 0 Hz
        const double f = juce::jmax (1, k) * binHz;
        const double db = juce::Decibels::gainToDecibels (stages.getMagnitudeForFrequency (f, sampleRate));
        float w = juce::jlimit (0.0f, 1.0f, (float) (db / refDb));

        if (w < minWeight)
            w = 0.0f;

        b.weight[(size_t) k] = w;

        if (w > 0.0f)
        {
            b.firstBin = juce::jmin (b.firstBin, k);
            b.lastBin  = k;
            maxWeight  = juce::jmax (maxWeight, w);
        }
    }

    b.detectWeight = 0.5f * maxWeight;
}

void SpectralDynamics::process (float* const* channels, int numCh, int numSamples, const float* const* keys)
{
    numCh = juce::jmin (numCh, numChannels);

    if (numCh <= 0 || fft == nullptr)
        return;

    // Baender, die ihren Pegel am Signal einer Sidechain-Quelle erkennen
    numKeyBands = 0;

    for (int bi = 0; bi < numSlots; ++bi)
        if (bands[(size_t) bi].active && bands[(size_t) bi].settings.externalKey)
            keyBands[(size_t) numKeyBands++] = bi;

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < numCh; ++ch)
        {
            inBuf[(size_t) ch][(size_t) fillPos] = channels[ch][i];
            channels[ch][i] = outBuf[(size_t) ch][(size_t) readPos];
        }

        for (int n = 0; n < numKeyBands; ++n)
        {
            const int bi = keyBands[(size_t) n];
            const float* key = keys != nullptr ? keys[bi] : nullptr;
            bands[(size_t) bi].keyIn[(size_t) fillPos] = key != nullptr ? key[i] : 0.0f;
        }

        ++fillPos;
        ++readPos;

        if (fillPos == fftSize)
            processFrame();
    }
}

void SpectralDynamics::processFrame()
{
    const int numCh = (int) inBuf.size();

    // 1) Fenster + FFT pro Kanal
    for (int ch = 0; ch < numCh; ++ch)
    {
        auto& data = fftBuf[(size_t) ch];
        const auto& in = inBuf[(size_t) ch];

        for (int n = 0; n < fftSize; ++n)
            data[(size_t) n] = in[(size_t) n] * window[(size_t) n];

        std::fill (data.begin() + fftSize, data.end(), 0.0f);
        fft->performRealOnlyForwardTransform (data.data(), true);
    }

    // 2) Pegel pro Bin, Stereo gekoppelt (der lautere Kanal zaehlt)
    for (int k = 0; k < numBins; ++k)
    {
        float mag = 0.0f;

        for (int ch = 0; ch < numCh; ++ch)
        {
            const float re = fftBuf[(size_t) ch][(size_t) (2 * k)];
            const float im = fftBuf[(size_t) ch][(size_t) (2 * k + 1)];
            mag = juce::jmax (mag, std::sqrt (re * re + im * im));
        }

        binLevelDb[(size_t) k] = juce::Decibels::gainToDecibels (mag * levelNorm, -100.0f);
    }

    // 3) Gain-Aenderung pro Bin: Summe der Beitraege aller Spectral-Baender (in dB)
    std::fill (gainDb.begin(), gainDb.end(), 0.0f);
    bool anyActive = false;

    for (int bi = 0; bi < numSlots; ++bi)
    {
        auto& b = bands[(size_t) bi];

        if (! b.active)
            continue;

        anyActive = true;
        float strongest = 0.0f, loudest = -100.0f;

        // Sidechain: Pegel pro Bin aus dem Spektrum des Quell-Signals statt aus dem eigenen
        const bool external = b.settings.externalKey;

        if (external)
        {
            for (int n = 0; n < fftSize; ++n)
                keyFft[(size_t) n] = b.keyIn[(size_t) n] * window[(size_t) n];

            std::fill (keyFft.begin() + fftSize, keyFft.end(), 0.0f);
            fft->performRealOnlyForwardTransform (keyFft.data(), true);

            for (int k = b.firstBin; k <= b.lastBin; ++k)
            {
                const float re = keyFft[(size_t) (2 * k)];
                const float im = keyFft[(size_t) (2 * k + 1)];
                keyLevelDb[(size_t) k] = juce::Decibels::gainToDecibels (std::sqrt (re * re + im * im) * levelNorm, -100.0f);
            }
        }

        const auto& level = external ? keyLevelDb : binLevelDb;

        for (int k = b.firstBin; k <= b.lastBin; ++k)
        {
            const float w = b.weight[(size_t) k];

            if (w <= 0.0f)
                continue;

            // Huellkurve auf dem linearen Pegel, wie bei der normalen Dynamik
            const float x = juce::Decibels::decibelsToGain (level[(size_t) k], -100.0f);
            float& env = b.envelope[(size_t) k];
            env = x + (x > env ? b.attackCoeff : b.releaseCoeff) * (env - x);

            const float levelDb = juce::Decibels::gainToDecibels (env, -100.0f);
            const float db = w * dynamicGainForLevel (b.settings, levelDb);
            gainDb[(size_t) k] += db;

            if (std::abs (db) > std::abs (strongest))
                strongest = db;

            if (w >= b.detectWeight)
                loudest = juce::jmax (loudest, levelDb);
        }

        bandGainDisplay[(size_t) bi].store (strongest, std::memory_order_relaxed);
        bandLevelDisplay[(size_t) bi].store (loudest, std::memory_order_relaxed);
    }

    // 4) Gain auf die Nachbar-Bins ausdehnen, dann leicht glaetten (weniger "Zwitschern")
    //    und anwenden. Ein Ton verteilt sich wegen des Fensters immer auf mehrere Bins
    //    (Hauptkeule +-2 Bins). Ohne Ausdehnen bekamen die Nachbar-Bins weniger Gain-Aenderung
    //    als der lauteste Bin (dort ist der Pegel niedriger bzw. das Band-Gewicht kleiner), der
    //    Ton wurde nur teilweise geregelt: bei 1 kHz ca. 9 statt 12 dB, bei 40 Hz nur ca. 6 dB,
    //    weil schmale Baender im Bass kaum breiter als ein Bin sind.
    if (anyActive)
    {
        for (int k = 0; k < numBins; ++k)
        {
            float strongest = gainDb[(size_t) k];

            for (int n : { k - 1, k + 1 })
                if (n >= 0 && n < numBins && std::abs (gainDb[(size_t) n]) > std::abs (strongest))
                    strongest = gainDb[(size_t) n];

            dilatedGainDb[(size_t) k] = strongest;
        }

        for (int k = 0; k < numBins; ++k)
        {
            const float l = dilatedGainDb[(size_t) juce::jmax (0, k - 1)];
            const float r = dilatedGainDb[(size_t) juce::jmin (numBins - 1, k + 1)];
            smoothedGainDb[(size_t) k] = 0.25f * l + 0.5f * dilatedGainDb[(size_t) k] + 0.25f * r;
            gainLin[(size_t) k] = juce::Decibels::decibelsToGain (smoothedGainDb[(size_t) k]);
        }

        for (int ch = 0; ch < numCh; ++ch)
        {
            auto& data = fftBuf[(size_t) ch];

            for (int k = 0; k < numBins; ++k)
            {
                data[(size_t) (2 * k)]     *= gainLin[(size_t) k];
                data[(size_t) (2 * k + 1)] *= gainLin[(size_t) k];
            }
        }
    }
    else
    {
        std::fill (smoothedGainDb.begin(), smoothedGainDb.end(), 0.0f);
    }

    for (int k = 0; k < numBins; ++k)
        displayGainDb[(size_t) k].store (smoothedGainDb[(size_t) k], std::memory_order_relaxed);

    // 5) Zurueck in den Zeitbereich, Synthese-Fenster, Overlap-Add
    for (int ch = 0; ch < numCh; ++ch)
    {
        auto& data = fftBuf[(size_t) ch];
        fft->performRealOnlyInverseTransform (data.data());

        auto& out = outBuf[(size_t) ch];

        // Akkumulator um einen Hop weiterschieben (der vordere Teil wurde gerade ausgegeben)
        std::copy (out.begin() + hopSize, out.end(), out.begin());
        std::fill (out.end() - hopSize, out.end(), 0.0f);

        for (int n = 0; n < fftSize; ++n)
            out[(size_t) n] += data[(size_t) n] * window[(size_t) n] * outputNorm;

        // Eingangsfenster ebenfalls um einen Hop weiterschieben
        auto& in = inBuf[(size_t) ch];
        std::copy (in.begin() + hopSize, in.end(), in.begin());
    }

    for (int n = 0; n < numKeyBands; ++n)
    {
        auto& in = bands[(size_t) keyBands[(size_t) n]].keyIn;
        std::copy (in.begin() + hopSize, in.end(), in.begin());
    }

    fillPos = fftSize - hopSize;
    readPos = 0;
}

float SpectralDynamics::getDisplayGainDb (double frequency) const
{
    const int n = displayNumBins.load (std::memory_order_relaxed);

    if (n <= 1 || displayGainDb == nullptr)
        return 0.0f;

    const double pos = frequency / displayBinHz.load (std::memory_order_relaxed);
    const int k = juce::jlimit (0, n - 2, (int) pos);
    const float frac = juce::jlimit (0.0f, 1.0f, (float) (pos - k));

    const float a = displayGainDb[(size_t) k].load (std::memory_order_relaxed);
    const float b = displayGainDb[(size_t) k + 1].load (std::memory_order_relaxed);
    return a + frac * (b - a);
}
