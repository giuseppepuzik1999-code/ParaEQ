#pragma once

#include "PluginProcessor.h"
#include <array>
#include <functional>
#include <vector>

// Farbe eines Bands, wird im Analyzer und im Bandbereich darunter benutzt.
// Low Cut / High Cut sind hellgrau, die Baender bekommen verteilte Farbtoene.
inline juce::Colour bandColour (int slot)
{
    if (isCutSlot (slot))
        return juce::Colour (0xffc5ccd6);

    // Goldener Winkel: auch benachbarte Baender haben deutlich verschiedene Farben
    const float hue = std::fmod (0.02f + 0.381966f * (float) slot, 1.0f);
    return juce::Colour::fromHSV (hue, 0.6f, 0.95f, 1.0f);
}

// Zeigt das Echtzeit-Spektrum (Pre und Post EQ), die Summenkurve aller EQ-Baender
// (inkl. der momentanen Gain-Aenderung der Dynamik) und verschiebbare Band-Punkte.
class AnalyzerComponent : public juce::Component,
                          private juce::Timer
{
public:
    // stage = welcher EQ (0 = EQ 1) angezeigt und bearbeitet wird
    AnalyzerComponent (EQAudioProcessor&, int stage);
    ~AnalyzerComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    // Ausgewaehltes Band (wird im Analyzer und im Bandbereich hervorgehoben)
    void setSelectedBand (int band);
    int getSelectedBand() const { return selectedBand; }
    std::function<void (int)> onBandSelected;

    // Band hinzufuegen/entfernen ueber den Analyzer (Doppelklick, Rechtsklick-Menue)
    void addBandAt (float freq, float gainDb);
    void removeBand (int slot);
    std::function<void()> onBandsChanged;

    // Sichtbarer Frequenzbereich (beruecksichtigt den Zoom)
    float getViewMinFreq() const;
    float getViewMaxFreq() const;

private:
    static constexpr int fftOrder = 13;                 // 8192 Samples
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int numBins = fftSize / 2;
    static constexpr int numCurvePoints = 300;

    // Ein Spektrum (Pre oder Post)
    struct Track
    {
        std::array<float, (size_t) fftSize> history {};
        std::array<float, (size_t) numBins> smoothedDb {};
        std::array<float, (size_t) numBins> peakDb {};          // Peak-Hold (faellt langsam ab)
        // Aufsummierte Leistung der Bins (fuer Glaettung und Oktav-Balken): sum[i] = Summe Bins < i
        std::array<double, (size_t) numBins + 1> powerSum {};
        std::array<double, (size_t) numBins + 1> peakPowerSum {};
        int writePos = 0;
        bool wasActive = true;
    };

public:
    // Darstellungsstile des RTA (Reihenfolge = gespeicherte Zahl, nicht umsortieren!)
    enum RtaStyle { styleStandard = 0, styleLine, styleFilled, styleHeat, styleBars, styleLed,
                    styleSpectrogram, numRtaStyles };
    static juce::String rtaStyleName (int style);

private:

    // Eintraege der Legende, ein Klick blendet die jeweilige Kurve ein oder aus
    // legendScale: Umschalter Log/Lin fuer die Frequenzachse (unten links)
    // legendZoom: Zoom der Frequenzachse ein/aus, legendZoomReset: Zoom auf den ganzen Bereich
    // legendStyle: Stil-Auswahl des RTA (Mausrad = Stil wechseln, Klick = Menue mit allen Optionen)
    // legendPeak: Peak-Hold ein/aus
    enum LegendItem { legendNone = -1, legendPre = 0, legendPost = 1, legendScale = 2,
                      legendZoom = 3, legendZoomReset = 4, legendStyle = 5, legendPeak = 6 };

    void timerCallback() override;
    void updateTrack (Track&, SampleFifo&, bool active);
    void updateResponse();

    // Pegel (dBFS) des Spektrums zwischen zwei Frequenzen, inkl. Glaettung und Neigung.
    // peak = Peak-Hold-Kurve statt der aktuellen; bandEnergy = Leistung im Band aufsummieren
    // (wie ein Hardware-RTA mit Terzbaendern) statt Maximum/Mittelwert.
    float spectrumDb (const Track&, float fLo, float fHi, bool peak, bool bandEnergy = false) const;
    float tiltDb (float freq) const;
    float trackDbAtX (const Track&, float x, bool peak) const;
    void updatePowerSums (Track&);

    int rtaStyle() const;
    float rtaFloorDb() const;
    void setRtaOption (std::atomic<int>& option, int value);
    void showRtaMenu();

    juce::Path trackPath (const Track&, bool peak) const;
    void drawTrack (juce::Graphics&, const Track&, juce::Colour, bool emphasised) const;
    void drawPeakLine (juce::Graphics&, const Track&, juce::Colour) const;
    void drawOctaveBars (juce::Graphics&, const Track&, juce::Colour, bool led) const;
    void drawSpectrogram (juce::Graphics&);
    void updateSpectrogram (const Track&);
    static juce::Colour heatColour (float level01);
    void drawBandChips (juce::Graphics&) const;
    void drawLegend (juce::Graphics&) const;
    void drawThreshold (juce::Graphics&, int band, juce::Point<float> nodePos) const;
    juce::Rectangle<float> chipBounds (int band) const;
    int findChipAt (juce::Point<float> position) const;
    bool isLinearView() const;

    juce::Rectangle<float> legendBounds (int item) const;
    int findLegendAt (juce::Point<float> position) const;
    bool isTrackVisible (int item) const;
    void toggleTrack (int item);

    double getSampleRate() const;
    float freqToX (float freq) const;
    float freqAtX (float x) const;
    float eqDbToY (float db) const;
    float specDbToY (float db) const;

    // Sichtbare Info-Felder/Punkte: Low Cut, die benutzten Baender, High Cut
    std::vector<int> visibleSlots() const;
    bool isNodeVisible (int slot) const;

    bool isZoomed() const;
    void setZoomRange (float lo, float hi);
    void zoomAround (float x, float factor);
    void showContextMenu (const juce::MouseEvent&, int band);
    void drawFrequencyGrid (juce::Graphics&) const;

    // Range-Modus: Bereiche von tief nach hoch mit ihren Grenzen
    struct RangeInfo
    {
        int slot;
        float lo, hi;        // sichtbare Grenzen (unterster/oberster bis 20 Hz/20 kHz)
        bool lowest;         // unterster Bereich: hat keine verschiebbare untere Grenze
        bool enabled;        // eingeschaltet (aus = 0 dB)
    };

    bool isRangeView() const;
    std::vector<RangeInfo> getRanges() const;
    int findRangeEdgeAt (juce::Point<float> position) const;   // Slot, dessen untere Grenze dort liegt
    bool rangeSmooth (int slot) const;
    // foreground = false: Flaechen (unter der Kurve), true: Linien, Griffe, Grenzen (darueber)
    void drawRanges (juce::Graphics&, bool foreground) const;
    void drawCutShading (juce::Graphics&) const;
    void cutLimits (float& lo, float& hi) const;
    static constexpr float rangeGrabDistance = 40.0f;

    juce::Point<float> nodePosition (int band) const;
    int findBandAt (juce::Point<float> position) const;
    juce::RangedAudioParameter* getParam (int band, const char* suffix) const;

    EQAudioProcessor& audioProcessor;
    const int stage;
    std::atomic<float>* rtaPre  = nullptr;
    std::atomic<float>* rtaPost = nullptr;
    std::atomic<float>* viewLinear = nullptr;

    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize,
                                                 juce::dsp::WindowingFunction<float>::hann };

    Track preTrack, postTrack;

    // Spektrogramm: Ringpuffer, jede Zeile = ein Zeitpunkt, neueste Zeile oben
    juce::Image spectroImage;
    int spectroRow = 0;
    int spectroSignature = 0;   // aendert sich mit Breite/Zoom/Log-Lin -> Bild neu anfangen
    std::array<float, (size_t) fftSize * 2> fftData {};
    std::array<float, (size_t) numCurvePoints> responseDb {};        // inkl. momentaner Dynamik
    std::array<float, (size_t) numCurvePoints> staticResponseDb {};  // nur die eingestellten Gains
    bool anyDynamicActive = false;

    juce::Rectangle<float> plot;

    int hoverBand = -1;
    int hoverLegend = legendNone;
    int selectedBand = 0;
    int draggedBand = -1;
    int draggedEdge = -1, hoverEdge = -1;      // Range-Modus: angefasste Grenze
    float edgeLimitLo = 20.0f, edgeLimitHi = 20000.0f;
    bool freqGestureActive = false;
    bool gainGestureActive = false;
    bool panning = false;
    float panStartMin = 0.0f, panStartMax = 0.0f;
    juce::Point<float> dragOffset;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AnalyzerComponent)
};
