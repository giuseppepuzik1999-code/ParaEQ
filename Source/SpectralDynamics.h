#pragma once

#include "PluginProcessor.h"
#include <atomic>
#include <memory>
#include <vector>

//==============================================================================
// Spektrale Dynamik ("Spectral"-Modus eines Bands)
//
// Normale Dynamik veraendert den Gain des ganzen Bands. Im Spectral-Modus wird das Signal
// dagegen per FFT in viele schmale Frequenzbereiche ("Bins") zerlegt. Jeder Bin hat seine
// eigene Pegelerkennung mit Attack/Release: Nur die Frequenzen, die den Threshold
// ueberschreiten, werden abgesenkt (bzw. angehoben), alles andere im Band bleibt unberuehrt.
// Wie stark ein Bin reagieren darf, bestimmt die Form des Bands (Mitte = volle Range,
// Flanken = weniger, ausserhalb = gar nicht).
//
// Technik: STFT mit Hann-Fenster (Analyse und Synthese), 75 % Ueberlappung, Overlap-Add.
// Ohne Gain-Aenderung kommt das Signal exakt (nur verzoegert) wieder heraus.
// Verzoegerung = FFT-Groesse, wird dem Host als Latenz gemeldet.
//
// Alle Baender im Spectral-Modus teilen sich eine gemeinsame FFT. Der statische Gain der
// Baender laeuft weiter ueber die normalen Filter, hier entsteht nur der dynamische Anteil.
class SpectralDynamics
{
public:
    SpectralDynamics() = default;

    // FFT-Groesse passend zur Samplerate: ca. 43 ms Fenster (2048 bei 44,1/48 kHz)
    static int fftOrderForSampleRate (double sampleRate);

    void prepare (double sampleRate, int maxChannels);
    void reset();

    int getLatencySamples() const noexcept { return fftSize; }
    int getFftSize() const noexcept { return fftSize; }
    int getNumBins() const noexcept { return numBins; }
    double getBinWidthHz() const noexcept { return sampleRate / (double) fftSize; }

    // Neue Einstellungen eines Bands. active = Band ist an, im Spectral-Modus und hat Range != 0.
    // Kommt ohne Speicherallokation aus (laeuft im Audio-Thread).
    void setBand (int band, const BandSettings& settings, bool active);

    // Bearbeitet die Kanaele "in place" (Ausgang ist um getLatencySamples() verzoegert).
    // keys: pro Band das Signal des Sidechain-Quell-Bands (nur bei Baendern mit externalKey,
    // sonst nullptr). Solche Baender erkennen den Pegel pro Frequenz an diesem Signal.
    void process (float* const* channels, int numChannels, int numSamples,
                  const float* const* keys = nullptr);

    // Anzeige (thread-sicher lesbar): momentane Gain-Aenderung aller Spectral-Baender bei einer
    // Frequenz, sowie pro Band die staerkste Gain-Aenderung und der hoechste erkannte Pegel.
    float getDisplayGainDb (double frequency) const;
    float getBandGainDb (int band) const  { return bandGainDisplay[(size_t) band].load (std::memory_order_relaxed); }
    float getBandLevelDb (int band) const { return bandLevelDisplay[(size_t) band].load (std::memory_order_relaxed); }

private:
    void processFrame();

    struct Band
    {
        bool active = false;
        BandSettings settings;
        int firstBin = 0, lastBin = -1;     // Bereich mit Gewicht > 0
        float detectWeight = 0.5f;          // ab diesem Gewicht zaehlt ein Bin fuer die Pegelanzeige
        float attackCoeff = 0.0f, releaseCoeff = 0.0f;
        std::vector<float> weight;          // 0..1 pro Bin (Form des Bands)
        std::vector<float> envelope;        // Huellkurve pro Bin (linear)
        std::vector<float> keyIn;           // Sidechain: Eingangsfenster des Quell-Signals
    };

    double sampleRate = 44100.0;
    int fftOrder = 11, fftSize = 2048, hopSize = 512, numBins = 1025;
    int numChannels = 0;

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    float levelNorm = 1.0f;     // Bin-Betrag -> Amplitude eines Sinus (0 dBFS = 1.0)
    float outputNorm = 1.0f;    // Ausgleich der Fensterueberlappung

    // pro Kanal: Eingangsfenster (letzte fftSize Samples), Ausgangs-Akkumulator, FFT-Puffer
    std::vector<std::vector<float>> inBuf, outBuf, fftBuf;
    int fillPos = 0;            // Schreibposition im Eingangsfenster
    int readPos = 0;            // Leseposition im Ausgangs-Akkumulator

    std::vector<float> binLevelDb;      // erkannter Pegel pro Bin (Stereo gekoppelt)
    std::vector<float> keyLevelDb;      // Sidechain: Pegel pro Bin des Quell-Signals (ein Band nach dem anderen)
    std::vector<float> keyFft;          // FFT-Puffer dafuer
    std::array<int, numSlots> keyBands {};   // Baender mit Sidechain (fuer process)
    int numKeyBands = 0;
    std::vector<float> gainDb, dilatedGainDb, smoothedGainDb, gainLin;

    std::array<Band, numSlots> bands;

    // Anzeige
    std::unique_ptr<std::atomic<float>[]> displayGainDb;
    std::atomic<int> displayNumBins { 0 };
    std::atomic<double> displayBinHz { 1.0 };
    std::array<std::atomic<float>, numSlots> bandGainDisplay {};
    std::array<std::atomic<float>, numSlots> bandLevelDisplay {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectralDynamics)
};
