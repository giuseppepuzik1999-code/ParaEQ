#pragma once

#include "PluginProcessor.h"
#include <functional>

// Farbe pro EQ (Reiter, Instanzen-Uebersicht)
inline juce::Colour stageColour (int stage)
{
    static const juce::Colour colours[] = { juce::Colour (0xff5ec8ff), juce::Colour (0xffffb454),
                                            juce::Colour (0xff9be07a), juce::Colour (0xffe58fff) };
    return colours[juce::jlimit (0, 3, stage)];
}

// Reiter oben im Plugin-Fenster: ein Reiter pro EQ in Reihe ("EQ 1", "EQ 2", ...).
//  - Klick auf einen Reiter zeigt diesen EQ im Fenster
//  - Punkt links im Reiter: EQ an/aus (Bypass)
//  - "x" im ausgewaehlten Reiter entfernt den EQ, "+ EQ" haengt einen neuen an
//  - Rechtsklick: Duplizieren, nach links/rechts verschieben, an/aus, entfernen
// Das Signal laeuft von links nach rechts durch die EQs, danach kommt der Output-Regler.
class StageTabs : public juce::Component,
                  private juce::Timer
{
public:
    StageTabs();
    ~StageTabs() override;

    // Instanz und angezeigter EQ
    void setTarget (EQAudioProcessor&, int stage);

    // Benutzer will einen anderen EQ sehen (auch nach Entfernen/Verschieben)
    std::function<void (int)> onStageChosen;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

    static constexpr int tabWidth = 128;

private:
    void timerCallback() override;
    void choose (int stage);
    void showMenu (int stage);

    juce::Rectangle<int> tabBounds (int stage) const;
    juce::Rectangle<int> powerBounds (int stage) const;
    juce::Rectangle<int> closeBounds (int stage) const;
    int tabAt (juce::Point<int>) const;

    EQAudioProcessor* processor = nullptr;
    int current = 0;
    int hoverTab = -1;

    // zuletzt gezeichneter Zustand (Aenderungen durch Automation/Undo erkennen)
    int lastCount = 0;
    std::array<bool, maxEqStages> lastOn {};
    int lastLatency = 0;

    juce::TextButton addButton { "+ EQ" };

    // Modus des angezeigten EQs: Punkte (Node) oder Frequenzbereiche (Range)
    juce::TextButton nodeButton { "Node" }, rangeButton { "Range" };
    std::array<bool, maxEqStages> lastRange {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StageTabs)
};
