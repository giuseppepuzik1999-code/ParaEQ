#pragma once

#include "PluginProcessor.h"
#include "InstanceRegistry.h"
#include <functional>

// Leiste oben im Plugin-Fenster: Button "Instanzen" mit dem Menue aller ParaEQ-Instanzen
// im Projekt, Name der angezeigten Instanz (Doppelklick = umbenennen) und - wenn gerade
// eine andere Instanz bearbeitet wird - ein Button zurueck zur eigenen.
class InstanceBar : public juce::Component,
                    private juce::ChangeListener
{
public:
    explicit InstanceBar (EQAudioProcessor& ownProcessor);
    ~InstanceBar() override;

    // Welche Instanz das Fenster gerade zeigt (eigene oder eine andere)
    void setViewedInstance (EQAudioProcessor&);

    // Benutzer hat im Menue eine Instanz gewaehlt
    std::function<void (EQAudioProcessor&)> onInstanceChosen;

    // Vergleichsansicht (alle Instanzen untereinander) ein-/ausschalten
    std::function<void (bool)> onOverviewToggled;
    void setOverviewShown (bool);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void showMenu();
    void refresh();
    bool isForeign() const { return viewed != &own; }

    EQAudioProcessor& own;
    EQAudioProcessor* viewed = nullptr;

    juce::TextButton menuButton { juce::String::fromUTF8 ("Instanzen \xe2\x96\xbe") };
    juce::TextButton overviewButton { "Vergleich" };
    juce::Label nameLabel;
    juce::TextButton backButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InstanceBar)
};
