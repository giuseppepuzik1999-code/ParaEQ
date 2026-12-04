#pragma once

#include "PluginProcessor.h"
#include "AnalyzerComponent.h"
#include "InstanceBar.h"
#include "InstanceOverview.h"
#include "StageTabs.h"
#include "LfoPanel.h"
#include <array>
#include <functional>
#include <memory>

// Die gesamte Oberflaeche in ihrer Grundgroesse (baseWidth x baseHeight).
// Das eigentliche Plugin-Fenster (EQAudioProcessorEditor unten) vergroessert oder
// verkleinert sie als Ganzes, dadurch skalieren alle Elemente inklusive Schrift mit.
//
// Aufbau des Bandbereichs unter dem Analyzer:
//   [Low Cut] [Band | Band | Band | ... | + Band] [High Cut] [Output]
// Ueber dem Analyzer liegen die Reiter der EQs in Reihe (StageTabs, gehoeren zum Fenster).
// Die Baender liegen in einem waagerecht scrollbaren Bereich, damit auch viele Baender Platz haben.
class EditorContent : public juce::Component,
                      private juce::Timer
{
public:
    static constexpr int baseWidth  = 1120;
    static constexpr int baseHeight = 880;
    static constexpr int tabsTop = 40, tabsHeight = 30;   // Bereich der EQ-Reiter

    // stage = welcher der EQs in Reihe angezeigt wird (0 = EQ 1)
    EditorContent (EQAudioProcessor&, int stage);
    ~EditorContent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Klicks auf die Bedienelemente eines Bands waehlen dieses Band aus
    void mouseDown (const juce::MouseEvent&) override;

private:
    using SliderAttachment   = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment   = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct BandUI
    {
        juce::ToggleButton onButton;
        juce::TextButton removeButton;     // "x": Band entfernen (nicht bei Low/High Cut)
        juce::TextButton spectralButton;   // Spectral-Modus der Dynamik an/aus
        juce::TextButton smoothButton;     // Range-Modus: weicher Uebergang zu den Nachbarbereichen
        std::unique_ptr<ModRingOverlay> modRings;   // Ringe um modulierte Regler
        std::array<std::unique_ptr<ModDepthKnob>, numModTargets> depthKnobs;   // Tiefe pro Regler (oben links)
        juce::ComboBox typeBox;
        juce::Slider freq, slope, gain, q, thresh, range, attack, release;   // gain = Fader, slope = Filterordnung
        juce::Label freqLabel, slopeLabel, gainLabel, qLabel, threshLabel, rangeLabel, attackLabel, releaseLabel;

        std::unique_ptr<ButtonAttachment> onAtt, spectralAtt, smoothAtt;
        std::unique_ptr<SliderAttachment> freqAtt, slopeAtt, gainAtt, qAtt, threshAtt, rangeAtt, attackAtt, releaseAtt;
    };

    // Waagerecht scrollbarer Bereich mit den Band-Spalten
    struct BandStrip : public juce::Component
    {
        std::function<void (juce::Graphics&)> onPaint;
        void paint (juce::Graphics& g) override { if (onPaint) onPaint (g); }
    };

    void setupBand (int slot);
    void setupKnob (juce::Component& parent, juce::Slider&, juce::Label&, const juce::String& labelText);
    void updateBandEnablement (int band);
    void selectBand (int band);
    void registerForSelection (juce::Component&, int band);

    void timerCallback() override;
    void layoutBands();
    void layoutColumn (int slot, juce::Rectangle<int> column);
    void paintColumn (juce::Graphics&, int slot) const;
    void syncTypeBox (int band);
    void addBandFromButton();
    std::array<int, maxBands> computeColumnOrder() const;
    std::array<int, maxBands> columnOrder {};
    void applyMode();          // Node-/Range-Modus: passende Bedienelemente zeigen
    void updateRangeEdges();   // Range-Modus: unterster Bereich hat keine einstellbare Grenze
    // LFO per Drag & Drop: Ziel unter einer Position (in eigenen Koordinaten)
    struct ModTargetHit { int slot = -1, target = -1; juce::Slider* slider = nullptr; };
    juce::Slider* getModTargetSlider (int slot, int target);
    ModTargetHit findModTarget (juce::Point<int>);
    void handleModDrag (int lfo, const juce::MouseEvent&, bool released);
    void positionDepthKnobs (int slot);
    void refreshDepthKnobs (int slot);

    // Durchsichtige Ebene ueber allem, solange ein LFO gezogen wird
    struct DragOverlay : public juce::Component
    {
        explicit DragOverlay (EditorContent& o) : owner (o) { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics&) override;
        EditorContent& owner;
        int lfo = -1;
        juce::Point<int> mouse;
        ModTargetHit hit;
    };

    EQAudioProcessor& audioProcessor;
    const int stage;

    AnalyzerComponent analyzer;
    std::array<BandUI, numSlots> bands;
    std::array<juce::Rectangle<int>, numSlots> columnBounds;   // im Koordinatensystem des Elternteils
    int selectedBand = 0;

    juce::Viewport viewport;
    BandStrip strip;
    juce::TextButton addButton;
    std::array<bool, maxBands> usedState {};
    bool syncingType = false;
    bool rangeView = false;    // dieser EQ ist im Range-Modus

    juce::Slider outGain;
    juce::Label outGainLabel;

    LfoPanel lfoPanel;                    // LFOs der Instanz (rechts unter Output)
    DragOverlay dragOverlay { *this };    // Anzeige beim Ziehen eines LFOs auf einen Regler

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
    // Oberflaeche fuer eine (eigene oder andere) Instanz neu aufbauen.
    // Gezeigt wird der EQ, der bei der Instanz zuletzt offen war (editorStage).
    void showInstance (EQAudioProcessor&);
    void showStage (int stage);
    void setOverviewShown (bool);
    void instanceAboutToBeRemoved (EQAudioProcessor&) override;

    EQAudioProcessor& audioProcessor;          // die eigene Instanz (Fenstergroesse usw.)
    EQAudioProcessor* viewed = nullptr;        // die gerade angezeigte Instanz
    int viewedStage = -1;                      // der gerade angezeigte EQ dieser Instanz
    std::unique_ptr<EditorContent> content;
    InstanceBar instanceBar;
    StageTabs stageTabs;         // Reiter fuer die EQs in Reihe
    InstanceOverview overview;   // Vergleich aller Instanzen, liegt bei Bedarf ueber der Oberflaeche
    juce::TooltipWindow tooltips { this, 500 };   // Hinweise beim Ueberfahren mit der Maus
    bool restoringSize = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EQAudioProcessorEditor)
};
