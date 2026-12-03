#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <atomic>

// Sidechain zwischen Instanzen (und zwischen EQs/Baendern derselben Instanz):
// Jede Instanz hat einen SidechainBus. Darin legt sie fuer jedes Band jedes EQs den Pegel
// ab, den ihr Sidechain-Filter erkennt ("Key"), aber nur, solange ein anderes Band ihn liest.
// Das lesende Band (Ziel) benutzt diesen Pegel dann statt seines eigenen fuer Threshold/Range.
//
// Austausch ohne Locks: Die Quelle schreibt pro Abschnitt von Dynamics::blockSize Samples
// den Spitzenwert in einen Ringpuffer und erhoeht danach einen Zaehler (release). Das Ziel
// liest den Zaehler (acquire) und dann die letzten Werte. Die Busse werden nie geloescht
// (nur wiederverwendet), deshalb kann ein Audio-Thread nie auf freigegebenen Speicher zugreifen.
//
// Reihenfolge: Die DAW bestimmt, welche Spur zuerst gerechnet wird. Rechnet die Quelle (Kick)
// vor dem Ziel (Bass), passt der Pegel genau zum aktuellen Block. Sonst bekommt das Ziel den
// Pegel aus dem vorherigen Block, also eine Puffergroesse spaeter (z. B. 512 Samples = 11 ms).
struct SidechainKey
{
    static constexpr int ringSize = 512;   // Abschnitte (512 x 16 = 8192 Samples)

    std::array<std::atomic<float>, (size_t) ringSize> peaks {};
    std::atomic<juce::uint32> written { 0 };       // Anzahl geschriebener Abschnitte
    std::atomic<juce::uint32> requestedMs { 0 };   // wann ein Ziel zuletzt gelesen hat (ms-Zaehler)

    void write (float peak) noexcept
    {
        const auto w = written.load (std::memory_order_relaxed);
        peaks[(size_t) (w & (ringSize - 1))].store (peak, std::memory_order_relaxed);
        written.store (w + 1, std::memory_order_release);
    }

    // Wird gerade gelesen? (Die Quelle rechnet den Key nur dann, spart Rechenzeit)
    bool isRequested (juce::uint32 nowMs) const noexcept
    {
        const auto r = requestedMs.load (std::memory_order_relaxed);
        return r != 0 && nowMs - r < 2000;
    }
};

// Alle Keys einer Instanz: [EQ][Band], nur normale Baender (keine Low/High-Cut-Filter)
template <int numStages, int numBands>
struct SidechainBusT
{
    std::array<SidechainKey, (size_t) (numStages * numBands)> keys;

    SidechainKey& key (int stage, int band) noexcept { return keys[(size_t) (stage * numBands + band)]; }
};
