#pragma once

#include "PluginProcessor.h"
#include <array>
#include <functional>

// Makro-Leiste unten im Fenster: vier Drehregler (0..100 %) mit eigenem Namen (Doppelklick auf den
// Namen = umbenennen) und je einem Griff. Den Griff zieht man wie beim LFO auf einen Regler
// (Freq, Gain, Q, Thresh, Range); dann bewegt das Makro diesen Regler. Ein Makro kann beliebig
// viele Regler steuern (auch in verschiedenen Baendern und EQs). Die Tiefe pro Regler steht im
// Rechtsklick-Menue des Reglers. Der kleine Amount-Regler rechts in jeder Zelle (wie beim LFO)
// skaliert die Wirkung des Makros auf allen Zielen zugleich (0 = aus, negativ = gegenlaeufig).
class MacroPanel : public juce::Component,
                   private juce::Timer
{
public:
    explicit MacroPanel (EQAudioProcessor&);
    ~MacroPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Ziehen am Griff: source = Modulationsquelle (macroSource (m)), released = losgelassen
    std::function<void (int source, const juce::MouseEvent& e, bool released)> onModDrag;

private:
    struct DragHandle : public juce::Component, public juce::SettableTooltipClient
    {
        DragHandle (MacroPanel& o, int m) : owner (o), macro (m) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        MacroPanel& owner;
        const int macro;
        bool dragging = false;
    };

    struct Cell
    {
        juce::Slider knob, amount;
        juce::Label name, value, amountLabel;
        std::unique_ptr<DragHandle> handle;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment, amountAttachment;
        int targets = -1;   // Anzahl zugewiesener Regler (fuer die Anzeige)
        juce::Rectangle<int> bounds;
    };

    void timerCallback() override;
    void updateValueText (int macro);
    int countTargets (int macro) const;

    EQAudioProcessor& processor;
    std::array<Cell, numMacros> cells;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MacroPanel)
};
