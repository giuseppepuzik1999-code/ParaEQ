#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>

// Ringpuffer mit den letzten Samples (Mono, nach dem EQ) fuer die Vergleichsansicht
// im Instanzen-Menue. Anders als der SampleFifo des Analyzers koennen beliebig viele
// Fenster gleichzeitig lesen, ohne sich gegenseitig Daten wegzunehmen.
// Geschrieben wird nur, solange mindestens ein Fenster zuschaut (numReaders > 0).
class SpectrumTap
{
public:
    static constexpr int size = 8192;

    void addReader()    { numReaders.fetch_add (1); }
    void removeReader() { numReaders.fetch_sub (1); }

    // Audio-Thread
    void push (const juce::AudioBuffer<float>& buffer) noexcept
    {
        if (numReaders.load (std::memory_order_relaxed) <= 0 || buffer.getNumChannels() == 0)
            return;

        const float* left  = buffer.getReadPointer (0);
        const float* right = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);
        int pos = writePos.load (std::memory_order_relaxed);

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            data[(size_t) pos].store (0.5f * (left[i] + right[i]), std::memory_order_relaxed);
            pos = (pos + 1) & (size - 1);
        }

        writePos.store (pos, std::memory_order_release);
        samplesWritten.fetch_add ((juce::uint32) buffer.getNumSamples(), std::memory_order_relaxed);
    }

    // GUI-Thread: die letzten 'size' Samples in zeitlicher Reihenfolge
    void read (std::array<float, (size_t) size>& dest) const noexcept
    {
        const int pos = writePos.load (std::memory_order_acquire);

        for (int i = 0; i < size; ++i)
            dest[(size_t) i] = data[(size_t) ((pos + i) & (size - 1))].load (std::memory_order_relaxed);
    }

    // Zaehler, an dem man erkennt, ob seit dem letzten Lesen neues Audio kam
    juce::uint32 getSamplesWritten() const noexcept { return samplesWritten.load (std::memory_order_relaxed); }

private:
    std::array<std::atomic<float>, (size_t) size> data {};
    std::atomic<int> writePos { 0 };
    std::atomic<juce::uint32> samplesWritten { 0 };
    std::atomic<int> numReaders { 0 };
};
