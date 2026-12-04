#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <complex>

//==============================================================================
// Filterentwurf der Baender ("analog-matched")
//
// Die klassischen Biquad-Formeln (RBJ Audio EQ Cookbook) entstehen per bilinearer
// Transformation. Die staucht den Frequenzgang zur halben Abtastrate hin zusammen: Bei
// 44,1/48 kHz wird z. B. ein Peak bei 10 kHz oberhalb der Mitte deutlich schmaler und ein
// High Cut steiler, als eingestellt ("Cramping"). Analoge EQs und die meisten modernen
// Plugin-EQs haben das nicht.
//
// Hier werden deshalb alle Stufen so entworfen, dass ihr Betragsfrequenzgang dem analogen
// Vorbild bis nahe an die halbe Abtastrate folgt (Martin Vicanek, "Matched Second Order
// Digital Filters", 2016):
//   - Pole per Impulsinvarianz (z = e^(sT)), dadurch liegen Resonanzen genau richtig,
//   - Zaehler so, dass der Betrag bei 0 Hz, bei der halben Abtastrate und an einer
//     dritten Stelle exakt mit dem analogen Filter uebereinstimmt.
// Bei tiefen und mittleren Frequenzen ist das Ergebnis praktisch identisch mit den
// klassischen Formeln, Unterschiede gibt es nur in den Hoehen (dort aber in Richtung "analog").
//
// Shelves hoeherer Ordnung: Butterworth-artige Shelving-Filter nach Holters/Zoelzer
// ("Parametric Higher-Order Shelving Filters", 2006). Die eingestellte Flankensteilheit macht
// den Uebergang wirklich steiler (vorher: Reihenschaltung gleicher 12-dB-Shelves, dadurch
// waren 24..96 dB/Okt kaum steiler als 12 dB/Okt). Q wirkt wie beim 12-dB-Shelf (RBJ-Q) auf
// das resonanteste Pol-/Nullstellenpaar, dadurch ist die Ueberhoehung bei allen Steilheiten gleich.

constexpr int maxStages = 8;   // 16. Ordnung = 8 Biquads

// Normierte Koeffizienten einer Filterstufe (a0 = 1). Stufen 1. Ordnung haben b2 = a2 = 0.
// In double: Bei tiefen Frequenzen (besonders bei 96/192 kHz) weichen float-Koeffizienten
// merklich von der gewuenschten Kurve ab (z. B. Low Shelf 60 Hz bei 192 kHz um 0,4 dB).
// Standardwert = Stufe ohne Wirkung (Ausgang = Eingang).
struct StageCoeffs
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

    // Formate wie bei juce::dsp::IIR::ArrayCoefficients: { b0, b1, b2, a0, a1, a2 } bzw. { b0, b1, a0, a1 }
    template <typename T>
    static StageCoeffs fromArray (const std::array<T, 6>& c)
    {
        const double n = 1.0 / (double) c[3];
        return { c[0] * n, c[1] * n, c[2] * n, c[4] * n, c[5] * n };
    }

    template <typename T>
    static StageCoeffs fromArray (const std::array<T, 4>& c)
    {
        const double n = 1.0 / (double) c[2];
        return { c[0] * n, c[1] * n, 0.0, c[3] * n, 0.0 };
    }

    double getMagnitudeForFrequency (double frequency, double sampleRate) const
    {
        const auto w = juce::MathConstants<double>::twoPi * frequency / sampleRate;
        const std::complex<double> z1 = std::polar (1.0, -w);
        const std::complex<double> z2 = z1 * z1;

        const auto num = b0 + b1 * z1 + b2 * z2;
        const auto den = 1.0 + a1 * z1 + a2 * z2;
        return std::abs (num / den);
    }
};

// Ein Band besteht aus bis zu 8 in Reihe geschalteten Filterstufen (Biquads bzw. 1. Ordnung).
struct BandStages
{
    int numStages = 0;
    std::array<StageCoeffs, maxStages> stages {};

    void add (const StageCoeffs& c)
    {
        if (numStages < maxStages)
            stages[(size_t) numStages++] = c;
    }

    double getMagnitudeForFrequency (double frequency, double sampleRate) const
    {
        double magnitude = 1.0;

        for (int i = 0; i < numStages; ++i)
            magnitude *= stages[(size_t) i].getMagnitudeForFrequency (frequency, sampleRate);

        return magnitude;
    }
};

namespace FilterDesign
{
    // Glocke (Peak). Q wie im RBJ-Kochbuch: Bandbreite zwischen den Punkten mit halbem Gain (in dB),
    // unabhaengig vom Gain; Anhebung und gleich starke Absenkung sind spiegelbildlich.
    // gainDb = 0 ergibt exakt eine Stufe ohne Wirkung.
    StageCoeffs peak (double sampleRate, double freq, double q, double gainDb);

    // Tief-/Hochpass 2. Ordnung mit der Guete q (bei der Grenzfrequenz |H| = q, 0.7071 = Butterworth)
    StageCoeffs lowPass  (double sampleRate, double freq, double q);
    StageCoeffs highPass (double sampleRate, double freq, double q);

    // Tief-/Hochpass 1. Ordnung (-3 dB bei freq)
    StageCoeffs firstOrderLowPass  (double sampleRate, double freq);
    StageCoeffs firstOrderHighPass (double sampleRate, double freq);

    // Shelf der Ordnung order (1..16, 6 dB/Okt pro Ordnung) mit gainDb unterhalb (Low Shelf) bzw.
    // oberhalb (High Shelf) von freq. Bei freq liegt immer genau der halbe Gain (in dB) an.
    // q wirkt ab Ordnung 2 (0.7071 = ohne Ueberhoehung, Ordnung 2 = RBJ-Shelf mit diesem Q).
    // Haengt immer gleich viele Stufen an (auch bei 0 dB), damit die Filterzustaende passen,
    // wenn sich der Gain laufend aendert (Dynamik).
    void addShelf (BandStages& result, double sampleRate, double freq, double gainDb, int order, double q, bool highShelf);

    // Butterworth-Kaskade der Ordnung order (1..16). resoFactor multipliziert die Guete der
    // resonantesten Stufe (1 = reines Butterworth, -3 dB bei freq).
    void addCut (BandStages& result, double sampleRate, double freq, int order, double resoFactor, bool highPass);

    // Zum Pruefen (Tests): analoger Betragsfrequenzgang (linear) der Vorbilder bei frequency
    double analogPeakMagnitude  (double frequency, double freq, double q, double gainDb);
    double analogShelfMagnitude (double frequency, double freq, double gainDb, int order, double q, bool highShelf);
    double analogCutMagnitude   (double frequency, double freq, int order, double resoFactor, bool highPass);
}
