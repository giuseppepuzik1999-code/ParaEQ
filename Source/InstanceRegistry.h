#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include <memory>
#include <optional>
#include <vector>

// Liste aller ParaEQ-Instanzen, die gerade im selben Programm (DAW-Prozess) laufen.
// Jede Instanz traegt sich im Konstruktor ein und im Destruktor wieder aus.
// Darueber kann jedes Plugin-Fenster die anderen Instanzen anzeigen und bearbeiten.
//
// Einschraenkung: Laeuft eine Instanz in einem eigenen Prozess (z. B. FL Studio
// "Make bridged" oder "Use separate process"), ist sie hier nicht sichtbar.
class InstanceRegistry : public juce::ChangeBroadcaster   // Aenderung an Liste oder Namen (asynchron)
{
public:
    static InstanceRegistry& get();

    // Wird synchron auf dem Message-Thread aufgerufen, kurz bevor eine Instanz geloescht wird.
    // Fenster, die diese Instanz gerade anzeigen, muessen sie dann sofort loslassen.
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void instanceAboutToBeRemoved (EQAudioProcessor&) = 0;
    };

    void addListener (Listener* l)    { listeners.add (l); }
    void removeListener (Listener* l) { listeners.remove (l); }

    void add (EQAudioProcessor&);
    void remove (EQAudioProcessor&);

    // Alle Instanzen in der vom Benutzer festgelegten Reihenfolge (neue kommen ans Ende)
    std::vector<EQAudioProcessor*> getInstances() const;
    bool contains (const EQAudioProcessor*) const;

    // Laufende Nummer (1, 2, 3 ...) fuer Instanzen ohne Namen
    int getNumberOf (const EQAudioProcessor&) const;

    // Name fuer Menue und Fenster: eigener Name > Spurname aus der DAW > "ParaEQ <Nummer>"
    juce::String getDisplayName (const EQAudioProcessor&) const;

    // Eigener Name (vom Benutzer vergeben, wird im Projekt gespeichert). Leer = keiner.
    juce::String getCustomName (const EQAudioProcessor&) const;
    void setCustomName (const EQAudioProcessor&, const juce::String&);

    // Spurname und -farbe, sofern die DAW sie mitteilt (darf von jedem Thread kommen)
    void setTrackInfo (const EQAudioProcessor&, const juce::String& name, std::optional<juce::Colour>);
    std::optional<juce::Colour> getTrackColour (const EQAudioProcessor&) const;

    // Ausblenden: ausgeblendete Instanzen erscheinen nicht im Vergleich und nur im
    // Untermenue "Ausgeblendet", koennen dort aber jederzeit wieder eingeblendet werden.
    bool isHidden (const EQAudioProcessor&) const;
    void setHidden (const EQAudioProcessor&, bool);

    // Reihenfolge aendern: eine Instanz um 'delta' Plaetze nach oben (-) oder unten (+)
    void move (const EQAudioProcessor&, int delta);
    void sortByName();

    // Name, Position und Ausblenden mit dem Projekt speichern (Attribute im Plugin-Zustand)
    void saveToXml (const EQAudioProcessor&, juce::XmlElement&) const;
    void loadFromXml (const EQAudioProcessor&, juce::XmlElement&);

    //--------------------------------------------------------------------------
    // Sidechain zwischen Instanzen

    // Feste Kennung der Instanz (wird im Projekt gespeichert, damit Verbindungen nach dem
    // Laden wieder zur richtigen Instanz finden). Kopien einer Spur bekommen eine neue.
    juce::String getUid (const EQAudioProcessor&) const;
    EQAudioProcessor* findByUid (const juce::String& uid) const;

    // Pegel-Austausch der Instanz (bleibt bis zum Programmende gueltig)
    SidechainBus* getBus (const EQAudioProcessor&) const;
    SidechainBus* findBusByUid (const juce::String& uid) const;

    // Alle Instanzen suchen ihre Sidechain-Quellen neu
    void resolveAllSidechains();

    // Namen haben sich geaendert -> alle offenen Fenster asynchron neu zeichnen
    void notifyChanged() { sendChangeMessage(); }

private:
    InstanceRegistry() = default;

    mutable juce::CriticalSection lock;
    struct Entry
    {
        EQAudioProcessor* processor = nullptr;
        juce::String customName, trackName;
        std::optional<juce::Colour> trackColour;
        double sortKey = 0.0;
        bool hidden = false;
        int creationIndex = 0;
        juce::String uid;
        SidechainBus* bus = nullptr;
    };

    // Busse werden nie geloescht, nur an neue Instanzen weitergegeben
    std::vector<std::unique_ptr<SidechainBus>> busPool;
    std::vector<SidechainBus*> freeBuses;

    std::vector<Entry*> sortedEntries();   // Aufrufer haelt den Lock
    void renumber();                       // sortKey = 0, 1, 2 ... in aktueller Reihenfolge
    int nextCreationIndex = 0;

    Entry* find (const EQAudioProcessor&);
    const Entry* find (const EQAudioProcessor&) const;

    std::vector<Entry> instances;
    juce::ListenerList<Listener> listeners;
};
