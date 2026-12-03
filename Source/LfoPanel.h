#pragma once

#include "PluginProcessor.h"
#include <array>
#include <functional>
#include <memory>

// LFO-Bereich rechts im Fenster: Reiter "1 2 3 4", Anzeige der Wellenform mit laufendem Punkt,
// Form, Umschalter Hz / Sync (Tempo der DAW), Geschwindigkeit bzw. Notenwert und Phase.
// Die LFOs gehoeren zur ganzen Instanz (alle EQs), die Baender waehlen sie im ModPanel aus.
class LfoPanel : public juce::Component,
                 private juce::Timer
{
public:
    explicit LfoPanel (EQAudioProcessor&);
    ~LfoPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showLfo (int lfo);

private:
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
    juce::ComboBox shapeBox;
    juce::TextButton hzButton, syncButton;
    juce::Slider rate, division, phase;
    juce::Label rateLabel, phaseLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> shapeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rateAtt, divAtt, phaseAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LfoPanel)
};

//==============================================================================
// Kleines Fenster (ueber dem Bandbereich) zum Zuweisen eines LFOs an ein Band:
// Quelle (Aus / LFO 1..4) und Tiefe pro Ziel (Freq, Gain, Q, Thresh, Range).
class ModPanel : public juce::Component
{
public:
    ModPanel (EQAudioProcessor&, int stage, int slot, bool rangeMode);
    ~ModPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    int getSlot() const { return slot; }
    std::function<void()> onClose;

    static constexpr int panelWidth = 270;
    int getPreferredHeight() const;

private:
    EQAudioProcessor& processor;
    const int stage, slot;

    juce::Label title;
    juce::TextButton closeButton;
    juce::ComboBox sourceBox;
    std::array<juce::Label, numModTargets> labels;
    std::array<juce::Slider, numModTargets> depths;
    std::vector<int> targets;   // Ziele, die es bei diesem Band gibt

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> sourceAtt;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, numModTargets> depthAtts;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModPanel)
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
