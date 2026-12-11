#pragma once

#include "PluginProcessor.h"
#include "AnalyzerComponent.h"
#include "InstanceBar.h"
#include "InstanceOverview.h"
#include "StageTabs.h"
#include "LfoPanel.h"
#include "MacroPanel.h"
#include "ParaLookAndFeel.h"
#include <array>
#include <functional>
#include <memory>
#include <vector>

// Die gesamte Oberflaeche in ihrer Grundgroesse (baseWidth x baseHeight).
// Das eigentliche Plugin-Fenster (EQAudioProcessorEditor unten) vergroessert oder
// verkleinert sie als Ganzes, dadurch skalieren alle Elemente inklusive Schrift mit.
//
// Aufbau seit v0.14.0 (wie bei Waves F6: ein Parameterbereich fuer das ausgewaehlte Band):
//   Kopfzeile (Instanzen, Titel, Vergleich, Output) und EQ-Reiter (gehoeren zum Fenster)
//   grosser Analyzer
//   Bandleiste: [LC] [Band] [Band] ... [+ Band]                      [HC]
//   [ FILTER: Freq / Gain / Q / Order ] [ DYNAMIK: Thresh / Range / Att / Rel ] [ LFO ]
//   [ MAKROS: 1 2 3 4 ]                                       (seit v0.16, Fenster dafuer hoeher)
// Fuer jedes Band gibt es weiterhin eigene Bedienelemente (BandUI), sichtbar sind aber nur die
// des ausgewaehlten Bands. Ausgewaehlt wird per Klick in die Bandleiste oder auf den Punkt im Analyzer.
class EditorContent : public juce::Component,
                      private juce::Timer
{
public:
    static constexpr int baseWidth  = 1120;
    static constexpr int baseHeight = 970;   // bis v0.15: 880 (ohne Makro-Leiste)
    static constexpr int tabsTop = 40, tabsHeight = 30;   // Bereich der EQ-Reiter

    // stage = welcher der EQs in Reihe angezeigt wird (0 = EQ 1)
    EditorContent (EQAudioProcessor&, int stage);
    ~EditorContent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Rechtsklick auf einen modulierten Regler: Menue (LFO/Makro entfernen, umstellen, Makro-Tiefe)
    void mouseDown (const juce::MouseEvent&) override;

private:
    using SliderAttachment   = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment   = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct BandUI
    {
        juce::ToggleButton onButton;       // leuchtendes Kaestchen + Name des Bands
        juce::TextButton removeButton;     // Band entfernen (nicht bei Low/High Cut)
        juce::TextButton spectralButton;   // Spectral-Modus der Dynamik an/aus
        juce::TextButton smoothButton;     // Range-Modus: weicher Uebergang zu den Nachbarbereichen
        std::unique_ptr<ModRingOverlay> modRings;   // Ringe um modulierte Regler
        juce::ComboBox typeBox;
        juce::Slider freq, slope, gain, q, thresh, range, attack, release;   // slope = Filterordnung
        juce::Label freqLabel, slopeLabel, gainLabel, qLabel, threshLabel, rangeLabel, attackLabel, releaseLabel;

        std::unique_ptr<ButtonAttachment> onAtt, spectralAtt, smoothAtt;
        std::unique_ptr<SliderAttachment> freqAtt, slopeAtt, gainAtt, qAtt, threshAtt, rangeAtt, attackAtt, releaseAtt;
    };

    // Leiste unter dem Analyzer: ein Feld pro Band (Kaestchen = an/aus, Klick = auswaehlen)
    struct BandBar : public juce::Component,
                     public juce::SettableTooltipClient
    {
        explicit BandBar (EditorContent& o) : owner (o) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;

        struct Chip { int slot; juce::Rectangle<int> bounds; };   // slot -1 = "+ Band"
        std::vector<Chip> chips() const;
        static juce::Rectangle<int> ledArea (juce::Rectangle<int> chip) { return chip.withWidth (26); }

        EditorContent& owner;
        int hover = -2;
    };

    void setupBand (int slot);
    void setupKnob (juce::Slider&, juce::Label&, const juce::String& labelText, juce::Colour, bool bipolar);
    void updateBandEnablement (int band);
    void selectBand (int band);
    void toggleBandOn (int slot);

    void timerCallback() override;
    void updateBands();        // benutzte Baender neu einlesen (hinzugefuegt/entfernt, Moduswechsel)
    void updatePanel();        // Bedienelemente des ausgewaehlten Bands zeigen und anordnen
    void layoutSelected (int slot);
    void syncTypeBox (int band);
    void addBandFromButton();
    std::array<int, maxBands> computeColumnOrder() const;
    std::array<int, maxBands> columnOrder {};
    void applyMode();          // Node-/Range-Modus: passende Beschriftungen
    void updateRangeEdges();   // Range-Modus: unterster Bereich hat keine einstellbare Grenze
    void updateSidechainButton();
    void showSidechainMenu();
    juce::String bandTitle (int slot) const;

    // LFO oder Makro per Drag & Drop: Ziel unter einer Position (in eigenen Koordinaten)
    // Ziel: Band-Regler (slot >= 0, target = ModTarget) oder LFO-Regler (lfo >= 0, target = LfoModTarget)
    struct ModTargetHit { int slot = -1, target = -1; juce::Slider* slider = nullptr; int lfo = -1;
                          bool valid() const { return slot >= 0 || lfo >= 0; } };
    juce::Slider* getModTargetSlider (int slot, int target);
    ModTargetHit findModTarget (juce::Point<int>);
    void handleModDrag (int source, const juce::MouseEvent&, bool released);   // source: LFO oder Makro
    bool showModMenu (const juce::MouseEvent&);   // Rechtsklick auf einen modulierten Regler
    void showLfoModMenu (int target, juce::Slider&);   // Rechtsklick auf einen modulierten LFO-Regler
    juce::Rectangle<int> areaOf (const juce::Component&) const;   // Lage in eigenen Koordinaten

    // Durchsichtige Ebene ueber allem, solange ein LFO oder Makro gezogen wird
    struct DragOverlay : public juce::Component
    {
        explicit DragOverlay (EditorContent& o) : owner (o) { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics&) override;
        EditorContent& owner;
        int lfo = -1;   // Modulationsquelle (LFO oder Makro)
        juce::Point<int> mouse;
        ModTargetHit hit;
    };

    // Felder unten (Grundgroesse 1120 x 970)
    const juce::Rectangle<int> filterArea   { 12, 508, 470, 360 };
    const juce::Rectangle<int> dynamicsArea { 490, 508, 372, 360 };
    const juce::Rectangle<int> lfoArea      { 870, 508, 238, 360 };
    const juce::Rectangle<int> meterArea    { 786, 590, 60, 236 };
    const juce::Rectangle<int> macroArea    { 12, 876, 1096, 82 };

    EQAudioProcessor& audioProcessor;
    const int stage;

    AnalyzerComponent analyzer;
    BandBar bandBar { *this };
    std::array<BandUI, numSlots> bands;
    int selectedBand = 0;

    std::array<bool, maxBands> usedState {};
    bool syncingType = false;
    bool rangeView = false;    // dieser EQ ist im Range-Modus

    juce::TextButton sidechainButton;   // zeigt die Sidechain-Quelle, Klick = trennen
    juce::String sidechainText;

    juce::Slider outGain;      // "OUT 0.0 dB" oben rechts

    LfoPanel lfoPanel;                    // LFOs der Instanz (rechts unten)
    MacroPanel macroPanel;                // Makros der Instanz (Leiste ganz unten)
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

    // Aussehen: wird vor allen Bedienelementen als Standard gesetzt (auch fuer Menues und Hinweise)
    juce::SharedResourcePointer<ParaLookAndFeel> lookAndFeel;
    const bool lookAndFeelInstalled = installLookAndFeel();
    bool installLookAndFeel();
    static int openEditors;   // offene EQT-Fenster (alle Instanzen teilen das Aussehen)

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
