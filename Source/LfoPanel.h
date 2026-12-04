#pragma once

#include "PluginProcessor.h"
#include <array>
#include <functional>
#include <memory>

// LFO-Bereich rechts im Fenster: Reiter "1 2 3 4", Anzeige der Wellenform mit laufendem Punkt,
// Form, Umschalter Hz / Sync (Tempo der DAW), Geschwindigkeit bzw. Notenwert und Phase.
// Die LFOs gehoeren zur ganzen Instanz (alle EQs). Zugewiesen werden sie per Drag & Drop:
// den Griff oben rechts auf einen Regler ziehen (onModDrag meldet die Bewegung an die Oberflaeche).
class LfoPanel : public juce::Component,
                 private juce::Timer
{
public:
    explicit LfoPanel (EQAudioProcessor&);
    ~LfoPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showLfo (int lfo);

    // Ziehen am Griff: e = Mausereignis (vom Griff), released = losgelassen (dann zuweisen)
    std::function<void (int lfo, const juce::MouseEvent& e, bool released)> onModDrag;

private:
    struct DragHandle : public juce::Component, public juce::SettableTooltipClient
    {
        explicit DragHandle (LfoPanel& o) : owner (o) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        LfoPanel& owner;
        bool dragging = false;
    };

    struct WaveDisplay : public juce::Component
    {
        explicit WaveDisplay (LfoPanel& o) : owner (o) {}
        void paint (juce::Graphics&) override;
        LfoPanel& owner;
    };

    void timerCallback() override;
    void updateSyncView();
    void setSync (bool sync);

    EQAudioProcessor& processor;
    int current = 0;

    std::array<juce::TextButton, numLfos> tabs;
    WaveDisplay wave { *this };
    DragHandle dragHandle { *this };
    juce::ComboBox shapeBox;
    juce::TextButton hzButton, syncButton;
    juce::Slider rate, division, phase;
    juce::Label rateLabel, phaseLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> shapeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rateAtt, divAtt, phaseAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LfoPanel)
};

//==============================================================================
// Kleiner Knopf oben links an einem modulierten Regler (wie in Serum): zeigt den LFO in seiner
// Farbe und stellt die Tiefe ein (bipolar -100 .. +100 % des Reglerwegs).
//   Ziehen = Tiefe, Doppelklick = 0, Rechtsklick = Menue (Entfernen, Umkehren, anderer LFO)
class ModDepthKnob : public juce::Slider
{
public:
    ModDepthKnob (EQAudioProcessor&, int stage, int slot, int target, const juce::String& targetName);
    ~ModDepthKnob() override;

    static constexpr int size = 15;

    // Sichtbarkeit und Farbe an die Zuweisung anpassen (Timer der Oberflaeche)
    void refresh (bool sliderVisible);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    juce::String getTooltip() override;

private:
    void showMenu();

    EQAudioProcessor& processor;
    const int stage, slot, target;
    const juce::String targetName;
    int lfo = -1;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModDepthKnob)
};

//==============================================================================
// Durchsichtige Ebene ueber einer Band-Spalte: zeichnet um jeden modulierten Regler einen
// Ring in der Farbe des LFOs (Bereich der Modulation + Punkt fuer den momentanen Wert).
class ModRingOverlay : public juce::Component
{
public:
    ModRingOverlay (EQAudioProcessor&, int stage, int slot);

    // Regler pro Ziel (nullptr = gibt es nicht)
    std::array<juce::Slider*, numModTargets> sliders {};

    void paint (juce::Graphics&) override;

    // Neu zeichnen, wenn moduliert wird (oder gerade nicht mehr)
    void refresh();

private:
    EQAudioProcessor& processor;
    const int stage, slot;
    bool wasActive = false;
};
