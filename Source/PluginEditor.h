#pragma once

#include "PluginProcessor.h"
#include "AnalyzerComponent.h"
#include <array>
#include <memory>

class EQAudioProcessorEditor : public juce::AudioProcessorEditor,
                               private juce::AudioProcessorParameter::Listener
{
public:
    explicit EQAudioProcessorEditor (EQAudioProcessor&);
    ~EQAudioProcessorEditor() override;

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

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EQAudioProcessorEditor)
};
