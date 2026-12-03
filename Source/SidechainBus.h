#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <memory>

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

    //==========================================================================
    // Spectral-Modus beim Ziel: Es braucht nicht nur den Pegel, sondern das gefilterte Signal
    // der Quelle selbst (Mono), um daraus per FFT den Pegel pro Frequenz zu bestimmen.
    // Der Ringpuffer dafuer wird erst angelegt, wenn ein Ziel die Quelle verbindet
    // (Message-Thread), und danach nie wieder freigegeben.
    static constexpr int audioRingSize = 16384;   // Samples (Potenz von 2)

    std::atomic<std::atomic<float>*> audio { nullptr };
    std::atomic<juce::uint32> audioWritten { 0 };       // Anzahl geschriebener Samples
    std::atomic<juce::uint32> audioRequestedMs { 0 };   // wann ein Spectral-Ziel zuletzt gelesen hat

    void ensureAudioBuffer()
    {
        const juce::SpinLock::ScopedLockType sl (audioAllocLock);

        if (audioStorage == nullptr)
        {
            audioStorage = std::make_unique<std::atomic<float>[]> ((size_t) audioRingSize);

            for (int i = 0; i < audioRingSize; ++i)
                audioStorage[(size_t) i].store (0.0f, std::memory_order_relaxed);

            audio.store (audioStorage.get(), std::memory_order_release);
        }
    }

    bool isAudioRequested (juce::uint32 nowMs) const noexcept
    {
        const auto r = audioRequestedMs.load (std::memory_order_relaxed);
        return r != 0 && nowMs - r < 2000;
    }

    void writeAudio (const float* data, int num) noexcept
    {
        auto* a = audio.load (std::memory_order_acquire);

        if (a == nullptr)
            return;

        const auto w = audioWritten.load (std::memory_order_relaxed);

        for (int i = 0; i < num; ++i)
            a[(w + (juce::uint32) i) & (juce::uint32) (audioRingSize - 1)].store (data[i], std::memory_order_relaxed);

        audioWritten.store (w + (juce::uint32) num, std::memory_order_release);
    }

private:
    std::unique_ptr<std::atomic<float>[]> audioStorage;
    juce::SpinLock audioAllocLock;
};

// Alle Keys einer Instanz: [EQ][Band], nur normale Baender (keine Low/High-Cut-Filter)
template <int numStages, int numBands>
struct SidechainBusT
{
    std::array<SidechainKey, (size_t) (numStages * numBands)> keys;

    SidechainKey& key (int stage, int band) noexcept { return keys[(size_t) (stage * numBands + band)]; }
};
