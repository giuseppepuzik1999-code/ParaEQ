#include "InstanceRegistry.h"

InstanceRegistry& InstanceRegistry::get()
{
    // Gemeinsam fuer alle Instanzen im selben Prozess (die Plugin-DLL wird nur einmal geladen)
    static InstanceRegistry registry;
    return registry;
}

InstanceRegistry::Entry* InstanceRegistry::find (const EQAudioProcessor& p)
{
    for (auto& e : instances)
        if (e.processor == &p)
            return &e;

    return nullptr;
}

const InstanceRegistry::Entry* InstanceRegistry::find (const EQAudioProcessor& p) const
{
    for (auto& e : instances)
        if (e.processor == &p)
            return &e;

    return nullptr;
}

void InstanceRegistry::add (EQAudioProcessor& p)
{
    {
        const juce::ScopedLock sl (lock);

        if (find (p) == nullptr)
        {
            Entry e;
            e.processor = &p;
            e.creationIndex = nextCreationIndex++;
            e.uid = juce::Uuid().toString();

            if (freeBuses.empty())
            {
                busPool.push_back (std::make_unique<SidechainBus>());
                e.bus = busPool.back().get();
            }
            else
            {
                e.bus = freeBuses.back();
                freeBuses.pop_back();
            }

            // Wiederverwendeter Bus: niemand liest ihn gerade
            for (auto& k : e.bus->keys)
                k.requestedMs.store (0);

            // Neue Instanzen ans Ende der Liste
            e.sortKey = 0.0;
            for (auto& other : instances)
                e.sortKey = juce::jmax (e.sortKey, other.sortKey + 1.0);

            instances.push_back (e);
        }
    }

    notifyChanged();
}

void InstanceRegistry::remove (EQAudioProcessor& p)
{
    // Zuerst die Fenster informieren, die diese Instanz gerade anzeigen (synchron,
    // solange die Instanz noch vollstaendig existiert)
    // (DAWs loeschen Plugins auf dem Message-Thread; ohne Message-Thread gibt es keine Fenster)
    if (juce::MessageManager::existsAndIsCurrentThread())
        listeners.call ([&p] (Listener& l) { l.instanceAboutToBeRemoved (p); });

    {
        const juce::ScopedLock sl (lock);

        if (auto* e = find (p); e != nullptr && e->bus != nullptr)
            freeBuses.push_back (e->bus);

        instances.erase (std::remove_if (instances.begin(), instances.end(),
                                         [&p] (const Entry& e) { return e.processor == &p; }),
                         instances.end());
    }

    // Ziele, die auf diese Instanz gehoert haben, lassen ihren Bus los
    resolveAllSidechains();
    notifyChanged();
}

std::vector<InstanceRegistry::Entry*> InstanceRegistry::sortedEntries()
{
    std::vector<Entry*> result;

    for (auto& e : instances)
        result.push_back (&e);

    std::stable_sort (result.begin(), result.end(), [] (const Entry* a, const Entry* b)
    {
        if (! juce::exactlyEqual (a->sortKey, b->sortKey))
            return a->sortKey < b->sortKey;

        return a->creationIndex < b->creationIndex;
    });

    return result;
}

void InstanceRegistry::renumber()
{
    double key = 0.0;

    for (auto* e : sortedEntries())
        e->sortKey = key++;
}

std::vector<EQAudioProcessor*> InstanceRegistry::getInstances() const
{
    const juce::ScopedLock sl (lock);
    std::vector<EQAudioProcessor*> result;

    for (auto* e : const_cast<InstanceRegistry*> (this)->sortedEntries())
        result.push_back (e->processor);

    return result;
}

bool InstanceRegistry::isHidden (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);
    auto* e = find (p);
    return e != nullptr && e->hidden;
}

void InstanceRegistry::setHidden (const EQAudioProcessor& p, bool shouldBeHidden)
{
    {
        const juce::ScopedLock sl (lock);

        if (auto* e = find (p))
            e->hidden = shouldBeHidden;
    }

    notifyChanged();
}

void InstanceRegistry::move (const EQAudioProcessor& p, int delta)
{
    {
        const juce::ScopedLock sl (lock);
        renumber();

        auto order = sortedEntries();
        const int count = (int) order.size();

        for (int i = 0; i < count; ++i)
        {
            if (order[(size_t) i]->processor != &p)
                continue;

            const int target = juce::jlimit (0, count - 1, i + delta);
            auto* moved = order[(size_t) i];
            order.erase (order.begin() + i);
            order.insert (order.begin() + target, moved);
            break;
        }

        double key = 0.0;
        for (auto* e : order)
            e->sortKey = key++;
    }

    notifyChanged();
}

void InstanceRegistry::sortByName()
{
    {
        const juce::ScopedLock sl (lock);
        auto order = sortedEntries();

        // Anzeigenamen vorher bestimmen (getDisplayName nimmt selbst den Lock, das ist erlaubt)
        std::vector<std::pair<juce::String, Entry*>> named;

        for (auto* e : order)
            named.emplace_back (getDisplayName (*e->processor), e);

        std::stable_sort (named.begin(), named.end(), [] (const auto& a, const auto& b)
        {
            return a.first.compareNatural (b.first) < 0;   // "ParaEQ 2" vor "ParaEQ 10"
        });

        double key = 0.0;
        for (auto& n : named)
            n.second->sortKey = key++;
    }

    notifyChanged();
}

void InstanceRegistry::saveToXml (const EQAudioProcessor& p, juce::XmlElement& xml) const
{
    const juce::ScopedLock sl (lock);

    if (auto* e = find (p))
    {
        if (e->customName.isNotEmpty())
            xml.setAttribute ("instanceName", e->customName);

        xml.setAttribute ("instanceOrder", e->sortKey);

        if (e->hidden)
            xml.setAttribute ("instanceHidden", 1);

        xml.setAttribute ("instanceUid", e->uid);
    }
}

void InstanceRegistry::loadFromXml (const EQAudioProcessor& p, juce::XmlElement& xml)
{
    {
        const juce::ScopedLock sl (lock);

        if (auto* e = find (p))
        {
            e->customName = xml.getStringAttribute ("instanceName").trim();
            e->hidden = xml.getIntAttribute ("instanceHidden", 0) != 0;

            if (xml.hasAttribute ("instanceOrder"))
                e->sortKey = xml.getDoubleAttribute ("instanceOrder");

            // Gespeicherte Kennung uebernehmen, ausser eine andere laufende Instanz hat sie schon
            // (z. B. Spur in der DAW kopiert: die Kopie behaelt ihre neue Kennung)
            const auto uid = xml.getStringAttribute ("instanceUid");
            const bool taken = std::any_of (instances.begin(), instances.end(), [&] (const Entry& other)
            {
                return other.processor != &p && other.uid == uid;
            });

            if (uid.isNotEmpty() && ! taken)
                e->uid = uid;
        }
    }

    // Diese Eintraege gehoeren nicht zu den Parametern
    for (auto* attribute : { "instanceName", "instanceOrder", "instanceHidden", "instanceUid" })
        xml.removeAttribute (attribute);

    resolveAllSidechains();
    notifyChanged();
}

bool InstanceRegistry::contains (const EQAudioProcessor* p) const
{
    const juce::ScopedLock sl (lock);
    return p != nullptr && find (*p) != nullptr;
}

int InstanceRegistry::getNumberOf (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);

    for (size_t i = 0; i < instances.size(); ++i)
        if (instances[i].processor == &p)
            return (int) i + 1;

    return 0;
}

juce::String InstanceRegistry::getDisplayName (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);

    if (auto* e = find (p))
    {
        if (e->customName.isNotEmpty()) return e->customName;
        if (e->trackName.isNotEmpty())  return e->trackName;
    }

    for (size_t i = 0; i < instances.size(); ++i)
        if (instances[i].processor == &p)
            return "ParaEQ " + juce::String ((int) i + 1);

    return "ParaEQ";
}

juce::String InstanceRegistry::getCustomName (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);
    auto* e = find (p);
    return e != nullptr ? e->customName : juce::String();
}

void InstanceRegistry::setCustomName (const EQAudioProcessor& p, const juce::String& name)
{
    {
        const juce::ScopedLock sl (lock);

        if (auto* e = find (p))
            e->customName = name.trim();
    }

    notifyChanged();
}

void InstanceRegistry::setTrackInfo (const EQAudioProcessor& p, const juce::String& name,
                                     std::optional<juce::Colour> colour)
{
    {
        const juce::ScopedLock sl (lock);

        if (auto* e = find (p))
        {
            e->trackName = name.trim();
            e->trackColour = colour;
        }
    }

    notifyChanged();   // sendChangeMessage ist von jedem Thread aus erlaubt
}

std::optional<juce::Colour> InstanceRegistry::getTrackColour (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);
    auto* e = find (p);
    return e != nullptr ? e->trackColour : std::nullopt;
}

juce::String InstanceRegistry::getUid (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);
    auto* e = find (p);
    return e != nullptr ? e->uid : juce::String();
}

EQAudioProcessor* InstanceRegistry::findByUid (const juce::String& uid) const
{
    const juce::ScopedLock sl (lock);

    for (auto& e : instances)
        if (e.uid == uid)
            return e.processor;

    return nullptr;
}

SidechainBus* InstanceRegistry::getBus (const EQAudioProcessor& p) const
{
    const juce::ScopedLock sl (lock);
    auto* e = find (p);
    return e != nullptr ? e->bus : nullptr;
}

SidechainBus* InstanceRegistry::findBusByUid (const juce::String& uid) const
{
    const juce::ScopedLock sl (lock);

    for (auto& e : instances)
        if (e.uid == uid)
            return e.bus;

    return nullptr;
}

void InstanceRegistry::resolveAllSidechains()
{
    // Ohne den Lock aufrufen: die Instanzen fragen selbst wieder hier nach
    for (auto* p : getInstances())
        p->resolveSidechains();
}
