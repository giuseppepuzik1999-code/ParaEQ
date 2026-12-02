#pragma once

#include "PluginProcessor.h"
#include "AnalyzerComponent.h"
#include "InstanceBar.h"
#include "InstanceOverview.h"
#include <array>
#include <memory>

// Die gesamte Oberflaeche in ihrer Grundgroesse (baseWidth x baseHeight).
// Das eigentliche Plugin-Fenster (EQAudioProcessorEditor unten) vergroessert oder
// verkleinert sie als Ganzes, dadurch skalieren alle Elemente inklusive Schrift mit.
class EditorContent : public juce::Component,
                      private juce::AudioProcessorParameter::Listener
{
public:
    static constexpr int baseWidth  = 1120;
    static constexpr int baseHeight = 880;

    explicit EditorContent (EQAudioProcessor&);
    ~EditorContent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Klicks auf die Bedienelemente eines Bands waehlen dieses Band aus
    void mouseDown (const juce::MouseEvent&) override;

private:
    using SliderAttachment   = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment   = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboBoxAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    struct BandUI
    {
        juce::ToggleButton onButton;
        juce::ComboBox typeBox;
        juce::Slider freq, slope, gain, q, thresh, range, attack, release;   // gain = Fader, slope = Filterordnung
        juce::Label freqLabel, slopeLabel, gainLabel, qLabel, threshLabel, rangeLabel, attackLabel, releaseLabel;

        std::unique_ptr<ButtonAttachment> onAtt;
        std::unique_ptr<ComboBoxAttachment> typeAtt;
        std::unique_ptr<SliderAttachment> freqAtt, slopeAtt, gainAtt, qAtt, threshAtt, rangeAtt, attackAtt, releaseAtt;
    };

    void setupKnob (juce::Slider&, juce::Label&, const juce::String& labelText);
    void updateBandEnablement (int band);
    void selectBand (int band);
    void registerForSelection (juce::Component&, int band);

    // Typwechsel durch den Benutzer erkennen (nur dann wird Q/Resonanz angepasst,
    // nicht beim Laden eines Presets oder bei Automation)
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int parameterIndex, bool gestureIsStarting) override;
    void handleUserTypeChange (int band, int oldType, int newType);
    void setQ (int band, float q);

    EQAudioProcessor& audioProcessor;

    AnalyzerComponent analyzer;
    std::array<BandUI, numBands> bands;
    std::array<juce::Rectangle<int>, numBands> columnBounds;
    int selectedBand = 0;

    std::array<juce::RangedAudioParameter*, numBands> typeParams {};
    std::array<int, numBands> typeAtGestureStart {};
    std::array<float, numBands> qBeforeCut {};   // Q vor dem Wechsel auf einen Cut-Filter, < 0 = keiner

    juce::Slider outGain;
    juce::Label outGainLabel;

    // Attachments zuletzt deklarieren, damit sie vor den Bedienelementen zerstoert werden
    std::unique_ptr<SliderAttachment> outGainAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorContent)
};

//==============================================================================
// Das Plugin-Fenster: in der Groesse veraenderbar (Ziehen an der rechten unteren Ecke
// oder am Fensterrand der DAW). Das Seitenverhaeltnis bleibt fest, die Groesse wird im
// Projekt gespeichert und beim naechsten Oeffnen wiederhergestellt.
//
// Ueber das Instanzen-Menue oben links kann das Fenster auch eine andere ParaEQ-Instanz
// im Projekt anzeigen und bearbeiten (siehe InstanceBar / InstanceRegistry).
class EQAudioProcessorEditor : public juce::AudioProcessorEditor,
                               private InstanceRegistry::Listener
{
public:
    static constexpr double minScale = 0.6;   // kleinste Groesse: 60 %
    static constexpr double maxScale = 2.0;   // groesste Groesse: 200 %

    explicit EQAudioProcessorEditor (EQAudioProcessor&);
    ~EQAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // Oberflaeche fuer eine (eigene oder andere) Instanz neu aufbauen
    void showInstance (EQAudioProcessor&);
    void setOverviewShown (bool);
    void instanceAboutToBeRemoved (EQAudioProcessor&) override;

    EQAudioProcessor& audioProcessor;          // die eigene Instanz (Fenstergroesse usw.)
    EQAudioProcessor* viewed = nullptr;        // die gerade angezeigte Instanz
    std::unique_ptr<EditorContent> content;
    InstanceBar instanceBar;
    InstanceOverview overview;   // Vergleich aller Instanzen, liegt bei Bedarf ueber der Oberflaeche
    bool restoringSize = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EQAudioProcessorEditor)
};
