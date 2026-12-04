#pragma once

#include "PluginProcessor.h"
#include "InstanceRegistry.h"
#include <functional>
#include <memory>
#include <vector>

// Uebersicht aller ParaEQ-Instanzen im Projekt (ueber "Vergleich" in der Instanzen-Leiste):
//  - Liste in frei waehlbarer Reihenfolge (Pfeile hoch/runter oder "Nach Name sortieren")
//  - Instanzen aus- und wieder einblenden (Haekchen)
//  - die Spektren (RTA nach dem EQ) und EQ-Kurven aller sichtbaren Instanzen untereinander,
//    mit gleicher Frequenzachse, damit man sie direkt vergleichen kann
//  - kleiner Master-RTA oben: Summe aller eingeblendeten Instanzen (nur Anzeige, abschaltbar)
//  - "Oeffnen" zeigt die Instanz im aktuellen Fenster zum Bearbeiten
//  - Klick auf ein Band: unten erscheint ein Feld mit allen Reglern dieses Bands (seit v0.14.0)
class InstanceOverview : public juce::Component,
                         private juce::ChangeListener,
                         private InstanceRegistry::Listener,
                         private juce::Timer
{
public:
    explicit InstanceOverview (EQAudioProcessor& ownProcessor);
    ~InstanceOverview() override;

    // Benutzer will eine Instanz bearbeiten
    std::function<void (EQAudioProcessor&)> onOpenInstance;

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

    // Gemeinsame Frequenzachse aller Spektren (Bereich der Spektren innerhalb einer Zeile)
    static constexpr int listWidth = 240;
    static float freqToX (float freq, float width);

    class Row;
    class LinkLayer;
    class MasterRta;
    class EditPanel;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void instanceAboutToBeRemoved (EQAudioProcessor&) override;
    void timerCallback() override;

    void rebuildRows (const EQAudioProcessor* excluded = nullptr);
    void repaintLinks();
    void layoutRows();
    void bandSelectionChanged (Row&);
    void rowDeleted (Row&);   // Band in einer Zeile ausgewaehlt (oder Auswahl aufgehoben)

    EQAudioProcessor& own;

    juce::TextButton sortButton { "Nach Name sortieren" };
    juce::TextButton showAllButton { "Alle einblenden" };
    juce::ToggleButton masterToggle { "Master-RTA" };
    juce::Rectangle<int> hintArea;
    static constexpr int masterHeight = 92;

    juce::Viewport viewport;
    juce::Component rowHolder;
    std::vector<std::unique_ptr<Row>> rows;
    std::unique_ptr<LinkLayer> linkLayer;
    std::unique_ptr<MasterRta> masterRta;   // kleiner Master-RTA (nur Anzeige)
    std::unique_ptr<EditPanel> editPanel;   // Regler fuer das ausgewaehlte Band (unten)
    static constexpr int editPanelHeight = 206;

    juce::dsp::FFT fft { 13 };   // 8192 Samples, wie der Haupt-Analyzer

    // Sidechain per Rechtsklick-Ziehen: von der Quelle (Band) zur Maus (Koordinaten von rowHolder)
    struct LinkDrag
    {
        bool active = false;
        const EQAudioProcessor* source = nullptr;
        int stage = 0, slot = 0;
        juce::Point<float> to;
    };

    LinkDrag linkDrag;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InstanceOverview)
};
