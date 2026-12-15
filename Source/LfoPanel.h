#pragma once

#include "PluginProcessor.h"
#include <array>
#include <functional>
#include <memory>

// LFO-Bereich rechts im Fenster: Reiter "1 2 3 4", Anzeige der Wellenform mit laufendem Punkt,
// Form, Umschalter Hz / Sync (Tempo der DAW), Geschwindigkeit bzw. Notenwert, Amount (Staerke auf
// allen zugewiesenen Reglern, 0 = aus) und Phase.
// Die LFOs gehoeren zur ganzen Instanz (alle EQs). Zugewiesen werden sie per Drag & Drop:
// den Griff oben rechts auf einen Regler ziehen (onModDrag meldet die Bewegung an die Oberflaeche).
// Seit v0.17 sind Rate (bzw. Notenwert), Amount und Phase selbst Ziele: einen anderen LFO oder ein
// Makro darauf ziehen. Faehrt man beim Ziehen ueber einen Reiter, zeigt das Feld diesen LFO.
class LfoPanel : public juce::Component,
                 private juce::Timer
{
public:
    explicit LfoPanel (EQAudioProcessor&);
    ~LfoPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showLfo (int lfo);
    int getShownLfo() const { return current; }

    // Regler eines LFO-Ziels des angezeigten LFOs (Rate: je nach Modus Hz-Regler oder Notenwert)
    juce::Slider* getTargetSlider (int target);

    // Reiter unter einer Position (eigene Koordinaten), -1 = keiner
    int tabAt (juce::Point<int> pos) const;
    juce::Rectangle<int> getTabBounds (int lfo) const { return tabs[(size_t) lfo].getBounds(); }

    // Rechtsklick auf einen modulierten LFO-Regler (target = LfoModTarget)
    std::function<void (int target, juce::Slider&)> onModMenu;

    // Ziehen am Griff: e = Mausereignis (vom Griff), released = losgelassen (dann zuweisen)
    std::function<void (int lfo, const juce::MouseEvent& e, bool released)> onModDrag;

    // Ein anderer LFO-Reiter wurde gewaehlt (Farbe der Oberkante des Felds)
    std::function<void()> onLfoShown;

private:
    struct DragHandle : public juce::Component, public juce::SettableTooltipClient
    {
        explicit DragHandle (LfoPanel& o) : owner (o) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        LfoPanel& owner;
        bool dragging = false;
        int source = 0;   // beim Ziehen festgehalten (der angezeigte LFO kann wechseln)
    };

    // Ringe um modulierte LFO-Regler (wie ModRingOverlay bei den Baendern)
    struct RingOverlay : public juce::Component
    {
        explicit RingOverlay (LfoPanel& o) : owner (o) { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics&) override;
        LfoPanel& owner;
    };

    void mouseDown (const juce::MouseEvent&) override;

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
    RingOverlay rings { *this };
    juce::ComboBox shapeBox;
    juce::TextButton hzButton, syncButton;
    juce::Slider rate, division, phase, amount;
    juce::Label rateLabel, phaseLabel, amountLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> shapeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rateAtt, divAtt, phaseAtt, amountAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LfoPanel)
};

//==============================================================================
// Ring bzw. Balken fuer die Modulation an einem Regler zeichnen: lo/hi = Bereich, now = momentaner Wert
// (alles auf dem Reglerweg 0..1). offset = Lage des Reglers in g (Koordinaten des Zeichnenden).
void paintModRing (juce::Graphics& g, juce::Slider& s, juce::Point<int> offset, juce::Colour colour,
                   float lo, float hi, float now);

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
