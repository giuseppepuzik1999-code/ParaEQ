// Automatische Tests fuer ParaEQ (laufen in der CI-Pipeline bei jeder Aenderung).
// Sie benutzen den echten Plugin-Code, schicken Testsignale durch processBlock und
// pruefen, ob das Ergebnis stimmt. Start: ctest --test-dir build -C Release --output-on-failure

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "InstanceRegistry.h"
#include "InstanceOverview.h"
#include "LfoPanel.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <iostream>
#include <complex>
#include <map>

namespace
{

    // Maus-Ereignis an eine Komponente schicken (Position in deren Koordinaten)
    enum class MouseStep { down, drag, up };

    void sendMouse (juce::Component& c, MouseStep step, juce::Point<float> pos, juce::Point<float> downPos, bool right = false)
    {
        const auto mods = right ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier;
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), pos, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                  &c, &c, now, downPos, now, 1, step != MouseStep::down && pos != downPos);

        if (step == MouseStep::down)      c.mouseDown (e);
        else if (step == MouseStep::drag) c.mouseDrag (e);
        else                              c.mouseUp (e);
    }

    void findComponents (juce::Component& parent, const std::function<bool (juce::Component&)>& match, std::vector<juce::Component*>& result)
    {
        for (auto* child : parent.getChildren())
        {
            if (match (*child))
                result.push_back (child);

            findComponents (*child, match, result);
        }
    }
    void setParam (EQAudioProcessor& proc, const juce::String& id, float value)
    {
        auto* p = proc.apvts.getParameter (id);
        jassert (p != nullptr);
        p->setValueNotifyingHost (p->convertTo0to1 (value));
    }

    // Schickt einen Sinus durch den Prozessor und misst den Pegel am Ausgang (dB, relativ
    // zum Eingang). Gemessen wird erst am Ende, wenn Filter und Glaettung eingeschwungen sind.
    float measureGainDb (EQAudioProcessor& proc, float freqHz, float amplitude = 0.25f,
                         double sampleRate = 48000.0, int blockSize = 512)
    {
        const int numChannels = proc.getTotalNumOutputChannels();
        proc.setRateAndBufferSizeDetails (sampleRate, blockSize);
        proc.prepareToPlay (sampleRate, blockSize);

        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        juce::MidiBuffer midi;

        const int totalSamples  = (int) sampleRate * 2;      // 2 Sekunden
        const int measureFrom   = totalSamples - (int) (sampleRate / 4);
        const double phaseInc   = juce::MathConstants<double>::twoPi * freqHz / sampleRate;
        double phase = 0.0, sumIn = 0.0, sumOut = 0.0;

        for (int start = 0; start < totalSamples; start += blockSize)
        {
            const int n = juce::jmin (blockSize, totalSamples - start);
            buffer.setSize (numChannels, n, false, false, true);

            std::vector<float> input ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                input[(size_t) i] = amplitude * (float) std::sin (phase);
                phase += phaseInc;
            }

            for (int ch = 0; ch < numChannels; ++ch)
                buffer.copyFrom (ch, 0, input.data(), n);

            proc.processBlock (buffer, midi);

            for (int i = 0; i < n; ++i)
            {
                if (start + i < measureFrom)
                    continue;

                sumIn  += (double) input[(size_t) i] * input[(size_t) i];
                sumOut += (double) buffer.getSample (0, i) * buffer.getSample (0, i);
            }
        }

        return (float) (10.0 * std::log10 (sumOut / sumIn));
    }

    // Pegel (dB) einer einzelnen Frequenz in einem Signalabschnitt (Goertzel / Einzel-DFT
    // mit Hann-Fenster), damit sich zwei gleichzeitige Toene getrennt messen lassen
    double toneLevelDb (const std::vector<float>& x, size_t from, size_t len, double freqHz, double sampleRate)
    {
        std::complex<double> acc { 0.0, 0.0 };
        double wsum = 0.0;

        for (size_t n = 0; n < len; ++n)
        {
            const double w = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (double) n / (double) len);
            acc += (double) x[from + n] * w * std::polar (1.0, -juce::MathConstants<double>::twoPi * freqHz * (double) n / sampleRate);
            wsum += w;
        }

        return 20.0 * std::log10 (2.0 * std::abs (acc) / wsum + 1.0e-12);
    }

    // Schickt ein Signal (Stereo, beide Kanaele gleich) blockweise durch den Prozessor
    std::vector<float> runSignal (EQAudioProcessor& proc, const std::vector<float>& input,
                                  double sampleRate = 48000.0, int blockSize = 480)
    {
        proc.setRateAndBufferSizeDetails (sampleRate, blockSize);
        proc.prepareToPlay (sampleRate, blockSize);

        const int numChannels = proc.getTotalNumOutputChannels();
        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        juce::MidiBuffer midi;
        std::vector<float> output (input.size());

        for (size_t start = 0; start < input.size(); start += (size_t) blockSize)
        {
            const int n = (int) juce::jmin ((size_t) blockSize, input.size() - start);
            buffer.setSize (numChannels, n, false, false, true);

            for (int ch = 0; ch < numChannels; ++ch)
                buffer.copyFrom (ch, 0, input.data() + start, n);

            proc.processBlock (buffer, midi);
            std::copy (buffer.getReadPointer (0), buffer.getReadPointer (0) + n, output.begin() + (long) start);
        }

        return output;
    }

    // Zwei Toene: 1 kHz laut (-6 dBFS) und 1,3 kHz leise (-46 dBFS), 2 Sekunden
    std::vector<float> twoTones (double sampleRate = 48000.0)
    {
        std::vector<float> x ((size_t) (2 * sampleRate));

        for (size_t n = 0; n < x.size(); ++n)
        {
            const double t = (double) n / sampleRate;
            x[n] = (float) (0.5 * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * t)
                          + 0.005 * std::sin (juce::MathConstants<double>::twoPi * 1300.0 * t));
        }

        return x;
    }

    void setupDynamicBand (EQAudioProcessor& proc, bool spectralMode)
    {
        setParam (proc, paramId (3, "used"), 1.0f);
        setParam (proc, paramId (3, "on"), 1.0f);
        setParam (proc, paramId (3, "type"), (float) typePeak);
        setParam (proc, paramId (3, "freq"), 1150.0f);
        setParam (proc, paramId (3, "q"), 1.0f);
        setParam (proc, paramId (3, "gain"), 0.0f);
        setParam (proc, paramId (3, "thresh"), -30.0f);
        setParam (proc, paramId (3, "range"), -12.0f);
        setParam (proc, paramId (3, "spectral"), spectralMode ? 1.0f : 0.0f);
    }

    // Einfache DAW-Position fuer Tempo-Sync-Tests
    struct TestPlayHead : public juce::AudioPlayHead
    {
        double bpm = 120.0, ppq = 0.0;
        bool playing = true;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (bpm);
            info.setPpqPosition (ppq);
            info.setIsPlaying (playing);
            info.setTimeSignature (TimeSignature { 4, 4 });
            return info;
        }
    };

    // Sinus durch den Prozessor schicken, Ausgang (Kanal 0) zurueckgeben
    std::vector<float> runSine (EQAudioProcessor& proc, float freqHz, double seconds, float amplitude = 0.25f,
                                double sampleRate = 48000.0, int blockSize = 512, TestPlayHead* playHead = nullptr)
    {
        const int numChannels = proc.getTotalNumOutputChannels();
        proc.setPlayHead (playHead);
        proc.setRateAndBufferSizeDetails (sampleRate, blockSize);
        proc.prepareToPlay (sampleRate, blockSize);

        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        juce::MidiBuffer midi;
        const int total = (int) (sampleRate * seconds);
        const double inc = juce::MathConstants<double>::twoPi * freqHz / sampleRate;
        double phase = 0.0;
        std::vector<float> out;

        for (int start = 0; start < total; start += blockSize)
        {
            const int n = juce::jmin (blockSize, total - start);
            buffer.setSize (numChannels, n, false, false, true);

            for (int i = 0; i < n; ++i)
            {
                const float x = amplitude * (float) std::sin (phase);
                phase += inc;
                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.setSample (ch, i, x);
            }

            proc.processBlock (buffer, midi);

            if (playHead != nullptr)
                playHead->ppq += (double) n / sampleRate * playHead->bpm / 60.0;

            for (int i = 0; i < n; ++i)
                out.push_back (buffer.getSample (0, i));
        }

        proc.setPlayHead (nullptr);
        return out;
    }

    // Pegel (dB relativ zur Amplitude) in 10-ms-Fenstern ab "from" Samples: kleinster und groesster Wert
    std::pair<float, float> levelSpreadDb (const std::vector<float>& y, size_t from, float amplitude, double sampleRate = 48000.0)
    {
        const size_t win = (size_t) (sampleRate * 0.01);
        float lo = 1000.0f, hi = -1000.0f;

        for (size_t s = from; s + win <= y.size(); s += win)
        {
            double sum = 0.0;
            for (size_t i = s; i < s + win; ++i)
                sum += (double) y[i] * y[i];

            const float db = (float) (10.0 * std::log10 (sum / (double) win / (0.5 * amplitude * amplitude) + 1e-20));
            lo = juce::jmin (lo, db);
            hi = juce::jmax (hi, db);
        }

        return { lo, hi };
    }
}

//==============================================================================
class ParaEQTests : public juce::UnitTest
{
public:
    ParaEQTests() : juce::UnitTest ("ParaEQ", "ParaEQ") {}

    void runTest() override
    {
        beginTest ("Grundeinstellung laesst ein 1-kHz-Signal unveraendert durch");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("Peak-Band +6 dB bei 1 kHz hebt genau dort um 6 dB an");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (3, "used"), 1.0f);   // Band 4 hinzufuegen
            setParam (proc, paramId (3, "on"), 1.0f);
            setParam (proc, paramId (3, "type"), (float) typePeak);
            setParam (proc, paramId (3, "freq"), 1000.0f);
            setParam (proc, paramId (3, "gain"), 6.0f);
            setParam (proc, paramId (3, "q"), 1.0f);

            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 6.0f, 0.3f);
            expectWithinAbsoluteError (measureGainDb (proc, 50.0f), 0.0f, 0.5f);   // weit weg: kaum Wirkung
        }

        beginTest ("Low Cut bei 1 kHz daempft 50 Hz stark");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);
            setParam (proc, paramId (lowCutSlot, "freq"), 1000.0f);

            expectLessThan (measureGainDb (proc, 50.0f), -20.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 10000.0f), 0.0f, 0.5f);
        }

        beginTest ("High Cut bei 2 kHz daempft 15 kHz stark");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (highCutSlot, "on"), 1.0f);      // seit v0.15 beim Einfuegen aus
            setParam (proc, paramId (highCutSlot, "freq"), 2000.0f);
            setParam (proc, paramId (highCutSlot, "slope"), 3.0f);   // 24 dB/oct

            expectLessThan (measureGainDb (proc, 15000.0f), -40.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 100.0f), 0.0f, 0.5f);
        }

        beginTest ("Jedes Band kann Low Cut (Hochpass) oder High Cut (Tiefpass) sein");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (highCutSlot, "on"), 0.0f);

            // Band 1: Peak mit schmalem Q und +12 dB -> Low Cut. Q wird auf "flach" zurueckgesetzt,
            // Gain und Dynamik wirken bei Cuts nicht.
            setParam (proc, paramId (0, "freq"), 1000.0f);
            setParam (proc, paramId (0, "q"), 5.0f);
            setParam (proc, paramId (0, "gain"), 12.0f);
            setParam (proc, paramId (0, "range"), -12.0f);
            proc.setBandType (0, 0, typeLowCut);

            auto s = proc.getBandSettings (0, 0);
            expectEquals (s.type, (int) typeLowCut);
            expectWithinAbsoluteError (s.q, flatCutQ, 0.01f);
            expect (! hasDynamics (s));
            expectLessThan (measureGainDb (proc, 50.0f), -20.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 10000.0f), 0.0f, 0.5f);

            // Band 2: High Cut 2 kHz, 24 dB/oct
            setParam (proc, paramId (1, "freq"), 2000.0f);
            setParam (proc, paramId (1, "slope"), 3.0f);
            proc.setBandType (0, 1, typeHighCut);
            expectLessThan (measureGainDb (proc, 15000.0f), -40.0f);

            // Low Cut -> High Cut: Resonanz bleibt (beides Cuts); Cut -> Peak: Q wieder 1
            setParam (proc, paramId (0, "q"), 2.0f);
            proc.setBandType (0, 0, typeHighCut);
            expectWithinAbsoluteError (proc.getBandSettings (0, 0).q, 2.0f, 0.01f);
            proc.setBandType (0, 0, typePeak);
            expectWithinAbsoluteError (proc.getBandSettings (0, 0).q, 1.0f, 0.01f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 12.0f, 0.5f);   // Gain wirkt wieder

            // Speichern/Laden behaelt den Typ
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto loadedOwner = std::make_unique<EQAudioProcessor>();
            loadedOwner->setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (loadedOwner->getBandSettings (0, 1).type, (int) typeHighCut);

            // Range-Modus: normale Baender sind Bereiche, der Cut-Typ wirkt dort nicht
            proc.setRangeMode (0, true);
            setParam (proc, paramId (0, "gain"), 0.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 15000.0f), 0.0f, 0.5f);
        }

        beginTest ("Standard: 3 Baender, Low Cut und High Cut vorhanden");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            expectEquals (proc.getNumUsedBands (0), defaultNumBands);

            for (int b = 0; b < maxBands; ++b)
                expect (proc.isBandUsed (0, b) == (b < defaultNumBands), "Band " + juce::String (b + 1));

            expect (proc.getBandSettings (0, lowCutSlot).type == typeLowCut);
            expect (proc.getBandSettings (0, highCutSlot).type == typeHighCut);
            expect (proc.isBandUsed (0, lowCutSlot) && proc.isBandUsed (0, highCutSlot));
        }

        beginTest ("Band hinzufuegen und entfernen");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;

            // Unbenutztes Band hat keine Wirkung, auch wenn seine Werte etwas einstellen
            setParam (proc, paramId (defaultNumBands, "gain"), 12.0f);
            setParam (proc, paramId (defaultNumBands, "freq"), 1000.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);

            // Hinzufuegen nimmt das erste freie Band und setzt seine alten Werte zurueck
            const int band = proc.addBand (0, 3000.0f, 6.0f);
            expectEquals (band, defaultNumBands);
            expectEquals (proc.getNumUsedBands (0), defaultNumBands + 1);
            expectWithinAbsoluteError (measureGainDb (proc, 3000.0f), 6.0f, 0.3f);
            expectWithinAbsoluteError (proc.getBandSettings (0, band).gain, 6.0f, 0.01f);   // alte +12 dB sind weg

            proc.removeBand (0, band);
            expectEquals (proc.getNumUsedBands (0), defaultNumBands);
            expectWithinAbsoluteError (measureGainDb (proc, 3000.0f), 0.0f, 0.2f);

            // Alle Plaetze belegt: weiteres Hinzufuegen geht nicht
            while (proc.addBand (0, 500.0f) >= 0) {}
            expectEquals (proc.getNumUsedBands (0), maxBands);
            expectEquals (proc.addBand (0, 500.0f), -1);
        }

        beginTest ("Alte Projekte (bis 0.6) laden: Cut-Baender werden zu Low/High Cut");
        {
            // Zustand wie ihn Version 0.6 gespeichert hat: 8 Baender, Band 1 = Low Cut 80 Hz,
            // Band 3 = Peak +6 dB bei 1 kHz, Band 8 = High Cut (aus), Rest aus
            juce::XmlElement xml ("PARAMETERS");
            xml.setAttribute ("editorWidth", 1300);

            auto add = [&xml] (const juce::String& id, double value)
            {
                auto* e = xml.createNewChildElement ("PARAM");
                e->setAttribute ("id", id);
                e->setAttribute ("value", value);
            };

            for (int b = 0; b < 8; ++b)
            {
                const int type = b == 0 ? typeLowCut : b == 7 ? typeHighCut : typePeak;
                add (paramId (b, "on"),    b == 0 || b == 2 ? 1.0 : 0.0);
                add (paramId (b, "type"),  type);
                add (paramId (b, "slope"), b == 0 ? 3.0 : 1.0);
                add (paramId (b, "freq"),  b == 0 ? 80.0 : b == 2 ? 1000.0 : 5000.0);
                add (paramId (b, "gain"),  b == 2 ? 6.0 : 0.0);
                add (paramId (b, "q"),     b == 2 ? 1.0 : 0.71);
            }

            add (ParamIDs::outGain, 0.0);

            juce::MemoryBlock oldState;
            juce::AudioProcessor::copyXmlToBinary (xml, oldState);

            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& proc = *procOwner;
            proc.addBand (0, 200.0f, 12.0f);   // vorher etwas verstellen: darf nicht stehen bleiben
            proc.setStateInformation (oldState.getData(), (int) oldState.getSize());

            expectEquals (proc.editorWidth.load(), 1300);
            expectEquals (proc.getNumUsedBands (0), 1);   // nur das eingeschaltete Peak-Band
            expect (proc.isBandUsed (0, 2));

            const auto lc = proc.getBandSettings (0, lowCutSlot);
            expect (lc.on);
            expectWithinAbsoluteError (lc.freq, 80.0f, 0.01f);
            expectEquals (lc.slopeIndex, 3);

            expect (! proc.getBandSettings (0, highCutSlot).on);   // war im alten Projekt aus

            // Klang wie vorher: +6 dB bei 1 kHz, 30 Hz stark abgesenkt
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 6.0f, 0.3f);
            expectLessThan (measureGainDb (proc, 30.0f), -20.0f);
        }

        beginTest ("Alte Projekte ohne Low Cut: fester Low Cut bleibt aus");
        {
            juce::XmlElement xml ("PARAMETERS");

            for (int b = 0; b < 8; ++b)
            {
                auto* on = xml.createNewChildElement ("PARAM");
                on->setAttribute ("id", paramId (b, "on"));
                on->setAttribute ("value", 0.0);
                auto* type = xml.createNewChildElement ("PARAM");
                type->setAttribute ("id", paramId (b, "type"));
                type->setAttribute ("value", (double) typePeak);
            }

            juce::MemoryBlock oldState;
            juce::AudioProcessor::copyXmlToBinary (xml, oldState);

            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& proc = *procOwner;
            proc.setStateInformation (oldState.getData(), (int) oldState.getSize());

            expectEquals (proc.getNumUsedBands (0), 0);
            expect (! proc.getBandSettings (0, lowCutSlot).on);
            expect (! proc.getBandSettings (0, highCutSlot).on);
        }

        beginTest ("Zoom des Analyzers wird im Projekt gespeichert");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.zoomOn.store (true);
            proc.zoomMinFreq.store (200.0f);
            proc.zoomMaxFreq.store (2000.0f);

            juce::MemoryBlock state;
            proc.getStateInformation (state);

            auto restoredOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& restored = *restoredOwner;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expect (restored.zoomOn.load());
            expectWithinAbsoluteError (restored.zoomMinFreq.load(), 200.0f, 0.01f);
            expectWithinAbsoluteError (restored.zoomMaxFreq.load(), 2000.0f, 0.01f);
            expectEquals (restored.getNumUsedBands (0), defaultNumBands);
        }

        beginTest ("RTA-Stil und -Optionen werden im Projekt gespeichert, alte Projekte bleiben Standard");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            expectEquals (proc.rtaStyle.load(), 0);

            proc.rtaStyle.store (6);
            proc.rtaSpeed.store (2);
            proc.rtaTilt.store (2);
            proc.rtaSmoothing.store (3);
            proc.rtaRange.store (0);
            proc.rtaPeakHold.store (true);

            juce::MemoryBlock state;
            proc.getStateInformation (state);

            auto restoredOwner = std::make_unique<EQAudioProcessor>();
            auto& restored = *restoredOwner;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.rtaStyle.load(), 6);
            expectEquals (restored.rtaSpeed.load(), 2);
            expectEquals (restored.rtaTilt.load(), 2);
            expectEquals (restored.rtaSmoothing.load(), 3);
            expectEquals (restored.rtaRange.load(), 0);
            expect (restored.rtaPeakHold.load());

            // Die RTA-Attribute duerfen nicht als Parameter im Zustand landen
            expect (restored.apvts.state.getProperty ("rtaStyle").isVoid());

            // Projekt ohne RTA-Eintraege (vor 0.16): Standardwerte
            auto fresh = std::make_unique<EQAudioProcessor>();
            juce::MemoryBlock freshState;
            fresh->getStateInformation (freshState);
            auto xml = juce::AudioProcessor::getXmlFromBinary (freshState.getData(), (int) freshState.getSize());
            for (auto* attr : { "rtaStyle", "rtaSpeed", "rtaTilt", "rtaSmoothing", "rtaRange", "rtaPeakHold" })
                xml->removeAttribute (attr);
            juce::MemoryBlock oldState;
            juce::AudioProcessor::copyXmlToBinary (*xml, oldState);
            restored.setStateInformation (oldState.getData(), (int) oldState.getSize());
            expectEquals (restored.rtaStyle.load(), 0);
            expectEquals (restored.rtaRange.load(), 1);
            expect (! restored.rtaPeakHold.load());
        }

        beginTest ("Output Gain -6 dB");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, ParamIDs::outGain, -6.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), -6.0f, 0.2f);
        }

        beginTest ("Dynamik: lautes Signal ueber dem Threshold wird abgesenkt");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (3, "used"), 1.0f);   // Band 4 hinzufuegen
            setParam (proc, paramId (3, "on"), 1.0f);
            setParam (proc, paramId (3, "type"), (float) typePeak);
            setParam (proc, paramId (3, "freq"), 1000.0f);
            setParam (proc, paramId (3, "gain"), 0.0f);
            setParam (proc, paramId (3, "thresh"), -40.0f);
            setParam (proc, paramId (3, "range"), -12.0f);

            const float loud  = measureGainDb (proc, 1000.0f, 0.5f);     // ca. -6 dBFS, weit ueber -40
            const float quiet = measureGainDb (proc, 1000.0f, 0.001f);   // ca. -60 dBFS, unter -40

            expectLessThan (loud, -3.0f);
            expectWithinAbsoluteError (quiet, 0.0f, 0.5f);
        }

        beginTest ("LFO: Wellenformen bleiben zwischen -1 und +1");
        {
            for (int shape = 0; shape < numLfoShapes; ++shape)
                for (int i = 0; i < 2000; ++i)
                {
                    const float v = lfoShapeValue (shape, i * 0.0137, 1);
                    expect (v >= -1.0001f && v <= 1.0001f, "Form " + juce::String (shape));
                }

            expectWithinAbsoluteError (lfoShapeValue (lfoSine, 0.25, 1), 1.0f, 1.0e-5f);
            expectWithinAbsoluteError (lfoShapeValue (lfoSawUp, 0.75, 1), 0.5f, 1.0e-5f);
            expectEquals (lfoShapeValue (lfoSampleHold, 3.1, 1), lfoShapeValue (lfoSampleHold, 3.9, 1));
        }

        beginTest ("LFO auf Gain: Pegel schwankt, eingestellter Gain bleibt unveraendert");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (1, "freq"), 1000.0f);
            setParam (proc, paramId (1, "gain"), 0.0f);
            setParam (proc, modSourceId (0, 1), 1.0f);          // LFO 1
            setParam (proc, modDepthId (0, 1, modGain), 25.0f); // +-25 % von 36 dB = +-9 dB
            setParam (proc, lfoParamId (0, "rate"), 2.0f);

            const auto y = runSine (proc, 1000.0f, 1.5);
            const auto [lo, hi] = levelSpreadDb (y, 24000, 0.25f);
            expectWithinAbsoluteError (hi, 9.0f, 1.0f);
            expectWithinAbsoluteError (lo, -9.0f, 1.0f);
            expectEquals (proc.getBandSettings (0, 1).gain, 0.0f);

            // Quelle aus: wieder flach
            setParam (proc, modSourceId (0, 1), 0.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("LFO auf Range (Dynamik) und Q: wirkt, auch wenn Range selbst auf Off steht");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (1, "freq"), 1000.0f);
            setParam (proc, paramId (1, "thresh"), -40.0f);
            setParam (proc, modSourceId (0, 1), 2.0f);           // LFO 2
            setParam (proc, modDepthId (0, 1, modRange), -60.0f);
            setParam (proc, modDepthId (0, 1, modQ), 30.0f);
            setParam (proc, lfoParamId (1, "rate"), 3.0f);
            setParam (proc, lfoParamId (1, "shape"), (float) lfoTriangle);

            const auto y = runSine (proc, 1000.0f, 1.5, 0.5f);
            const auto [lo, hi] = levelSpreadDb (y, 24000, 0.5f);
            expectLessThan (lo, -6.0f);              // zeitweise deutlich abgesenkt
            expectGreaterThan (hi, lo + 5.0f);       // und wieder (fast) unveraendert
        }

        beginTest ("LFO Tempo-Sync: Phase folgt der Position der DAW");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, lfoParamId (0, "sync"), 1.0f);
            setParam (proc, lfoParamId (0, "div"), (float) defaultLfoDivision);   // 1/4 = eine Periode pro Schlag

            TestPlayHead head;
            head.bpm = 120.0;
            head.ppq = 8.25;
            runSine (proc, 1000.0f, 0.5, 0.25f, 48000.0, 480, &head);   // 0.5 s = 1 Schlag

            // Nach genau einem Schlag wieder bei Phase 0.25
            expectWithinAbsoluteError (proc.getLfoPhase (0), 0.25f, 0.01f);

            // 1 Takt: Periode = 4 Schlaege
            setParam (proc, lfoParamId (0, "div"), 3.0f);
            head.ppq = 2.0;
            runSine (proc, 1000.0f, 0.5, 0.25f, 48000.0, 480, &head);
            expectWithinAbsoluteError (proc.getLfoPhase (0), 0.75f, 0.01f);

            expectEquals (lfoDivisions[(size_t) defaultLfoDivision].amount, 1.0);
        }

        beginTest ("LFO auf Freq im Range-Modus und auf Low Cut: stabil, keine NaN");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRangeMode (0, true);
            setParam (proc, paramId (1, "gain"), 6.0f);
            setParam (proc, modSourceId (0, 1), 3.0f);
            setParam (proc, modDepthId (0, 1, modFreq), 100.0f);
            setParam (proc, lfoParamId (2, "rate"), 20.0f);
            setParam (proc, lfoParamId (2, "shape"), (float) lfoSampleHold);
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);
            setParam (proc, modSourceId (0, lowCutSlot), 4.0f);
            setParam (proc, modDepthId (0, lowCutSlot, modFreq), 80.0f);
            setParam (proc, modDepthId (0, lowCutSlot, modQ), 50.0f);
            setParam (proc, lfoParamId (3, "rate"), 30.0f);

            const auto y = runSine (proc, 300.0f, 1.0, 0.5f, 48000.0, 333);
            bool finite = true;
            float peak = 0.0f;

            for (float v : y)
            {
                finite = finite && std::isfinite (v);
                peak = juce::jmax (peak, std::abs (v));
            }

            expect (finite);
            expectLessThan (peak, 8.0f);

            std::array<BandSettings, numSlots> live;
            expect (proc.getModulatedStageSettings (0, live));
        }

        beginTest ("LFO-Zuordnung wird mit dem Projekt gespeichert und beim Kopieren eines EQs mitgenommen");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, modSourceId (0, 2), 2.0f);
            setParam (proc, modDepthId (0, 2, modQ), -40.0f);
            setParam (proc, lfoParamId (1, "sync"), 1.0f);

            juce::MemoryBlock state;
            proc.getStateInformation (state);

            auto otherOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& other = *otherOwner;
            other.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (other.getBandMod (0, 2).lfo[(size_t) modQ], 1);
            expectWithinAbsoluteError (other.getBandMod (0, 2).depth[(size_t) modQ], -0.4f, 0.001f);

            const int copy = other.duplicateStage (0);
            expectEquals (other.getBandMod (copy, 2).lfo[(size_t) modQ], 1);
        }

        beginTest ("LFO per Drag & Drop: eigener LFO pro Regler, Entfernen, alte Bandquelle als Rueckfall");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;

            // Zwei Regler desselben Bands mit verschiedenen LFOs
            proc.assignLfo (0, 0, modFreq, 0);
            proc.assignLfo (0, 0, modGain, 2);
            auto m = proc.getBandMod (0, 0);
            expectEquals (m.lfo[(size_t) modFreq], 0);
            expectEquals (m.lfo[(size_t) modGain], 2);
            expectWithinAbsoluteError (m.depth[(size_t) modGain], 0.5f, 0.001f);   // +-50 % bei Amount 100 %
            expect (m.uses (0) && m.uses (2) && ! m.uses (1));
            expect (! m.isAssigned (modQ));

            // Wechsel des LFOs; die Staerke kommt vom Amount des LFOs
            proc.assignLfo (0, 0, modGain, 1);
            m = proc.getBandMod (0, 0);
            expectEquals (m.lfo[(size_t) modGain], 1);
            setParam (proc, lfoParamId (1, "amount"), -40.0f);
            m = proc.getBandMod (0, 0);
            expectWithinAbsoluteError (m.depth[(size_t) modGain], -0.2f, 0.001f);   // 50 % * -40 %
            expectWithinAbsoluteError (m.depth[(size_t) modFreq], 0.5f, 0.001f);    // LFO 1 unberuehrt

            // Amount 0 = LFO aus: zugewiesen, bewegt aber nichts
            setParam (proc, lfoParamId (1, "amount"), 0.0f);
            m = proc.getBandMod (0, 0);
            expect (m.isAssigned (modGain) && ! m.modulates (modGain));
            expect (! proc.isLfoUsed (1));

            // Tiefe 0: bleibt zugewiesen (Knopf sichtbar), moduliert aber nicht
            setParam (proc, modDepthId (0, 0, modGain), 0.0f);
            m = proc.getBandMod (0, 0);
            expect (m.isAssigned (modGain) && ! m.modulates (modGain));

            proc.removeLfo (0, 0, modGain);
            proc.removeLfo (0, 0, modFreq);
            m = proc.getBandMod (0, 0);
            expect (! m.isAssigned (modGain) && ! m.isAssigned (modFreq) && ! m.isActive());

            // Projekt aus v0.12: Quelle fuers ganze Band, Tiefe pro Regler
            setParam (proc, modSourceId (0, 1), 4.0f);   // LFO 4
            setParam (proc, modDepthId (0, 1, modThresh), 30.0f);
            m = proc.getBandMod (0, 1);
            expectEquals (m.lfo[(size_t) modThresh], 3);
            expect (! m.isAssigned (modGain));
            proc.removeLfo (0, 1, modThresh);
            expect (! proc.getBandMod (0, 1).isActive());
        }

        beginTest ("Makro auf Gain: 0 % = Grundwert, 100 % = Grundwert + Tiefe, Tiefe auch negativ");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (1, "freq"), 1000.0f);
            setParam (proc, paramId (1, "gain"), 0.0f);

            proc.assignLfo (0, 1, modGain, macroSource (0));
            auto m = proc.getBandMod (0, 1);
            expectEquals (m.lfo[(size_t) modGain], macroSource (0));
            expect (m.modulates (modGain));
            expect (proc.isModSourceUsed (macroSource (0)) && ! proc.isModSourceUsed (macroSource (1)));

            // Makro auf 0: nichts passiert
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);

            const auto& range = modTargetRange (modGain);
            auto expected = [&range] (float depth, float macro)
            {
                return range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, range.convertTo0to1 (0.0f) + depth * macro));
            };

            proc.setModDepth (0, 1, modGain, 20.0f);
            setParam (proc, macroParamId (0), 100.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), expected (0.2f, 1.0f), 0.3f);
            setParam (proc, macroParamId (0), 50.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), expected (0.2f, 0.5f), 0.3f);

            // Negative Tiefe: Makro senkt ab
            proc.setModDepth (0, 1, modGain, -20.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), expected (-0.2f, 0.5f), 0.3f);
            expectEquals (proc.getBandSettings (0, 1).gain, 0.0f);   // eingestellter Gain unveraendert

            // Analyzer-Kurve zeigt den modulierten Wert
            {
                juce::AudioBuffer<float> buf (2, 512);
                buf.clear();
                juce::MidiBuffer midi;
                proc.processBlock (buf, midi);
                std::array<BandSettings, numSlots> live;
                expect (proc.getModulatedStageSettings (0, live));
                expectWithinAbsoluteError (live[1].gain, expected (-0.2f, 0.5f), 0.05f);
            }

            // LFO-Amount wirkt nicht auf Makros
            setParam (proc, lfoParamId (0, "amount"), 0.0f);
            expectWithinAbsoluteError (proc.getBandMod (0, 1).depth[(size_t) modGain], -0.2f, 0.001f);
            setParam (proc, lfoParamId (0, "amount"), 100.0f);

            // Makro-Amount skaliert die Wirkung auf allen Zielen (0 = aus, negativ = gegenlaeufig)
            expectWithinAbsoluteError (proc.apvts.getRawParameterValue (macroAmountParamId (0))->load(), 100.0f, 0.01f);
            setParam (proc, macroAmountParamId (0), 50.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), expected (-0.2f, 0.25f), 0.3f);
            setParam (proc, macroAmountParamId (0), 0.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
            setParam (proc, macroAmountParamId (0), -100.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), expected (-0.2f, -0.5f), 0.3f);
            expectWithinAbsoluteError (proc.getModSourceOutput (macroSource (0)), -0.5f, 0.01f);
            expect (proc.getBandMod (0, 1).modulates (modGain));   // bleibt zugewiesen
            setParam (proc, macroAmountParamId (0), 100.0f);

            proc.removeLfo (0, 1, modGain);
            expect (! proc.getBandMod (0, 1).isActive());
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("Makros: ein Makro auf mehrere Regler, Tiefe bleibt beim Umstellen, Speichern/Laden mit Namen");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);   // Low Cut ist standardmaessig aus
            proc.assignLfo (0, 0, modFreq, macroSource (2));
            proc.assignLfo (0, 1, modQ, macroSource (2));
            proc.assignLfo (0, lowCutSlot, modFreq, macroSource (2));
            proc.assignLfo (0, 1, modGain, 0);   // LFO 1 daneben
            expectWithinAbsoluteError (proc.getModDepth (0, 0, modFreq), EQAudioProcessor::assignedDepth, 0.01f);

            proc.setModDepth (0, 0, modFreq, -35.0f);
            proc.assignLfo (0, 0, modFreq, macroSource (2));   // nochmal dasselbe Makro: Tiefe bleibt
            expectWithinAbsoluteError (proc.getModDepth (0, 0, modFreq), -35.0f, 0.01f);
            proc.assignLfo (0, 0, modFreq, macroSource (3));   // anderes Makro: Tiefe bleibt
            expectWithinAbsoluteError (proc.getModDepth (0, 0, modFreq), -35.0f, 0.01f);
            proc.assignLfo (0, 0, modFreq, 1);                 // auf einen LFO: Standardtiefe
            expectWithinAbsoluteError (proc.getModDepth (0, 0, modFreq), EQAudioProcessor::assignedDepth, 0.01f);
            proc.assignLfo (0, 0, modFreq, macroSource (2));

            proc.setMacroName (2, "  Bass Druck ");
            expectEquals (proc.getMacroName (2), juce::String ("Bass Druck"));
            expectEquals (proc.getMacroName (0), juce::String ("Makro 1"));
            setParam (proc, macroParamId (2), 70.0f);

            juce::MemoryBlock state;
            proc.getStateInformation (state);

            auto otherOwner = std::make_unique<EQAudioProcessor>();
            auto& other = *otherOwner;
            other.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (other.getMacroName (2), juce::String ("Bass Druck"));
            expectWithinAbsoluteError (other.apvts.getRawParameterValue (macroParamId (2))->load(), 70.0f, 0.01f);
            expectEquals (other.getBandMod (0, 0).lfo[(size_t) modFreq], macroSource (2));
            expectEquals (other.getBandMod (0, 1).lfo[(size_t) modQ], macroSource (2));
            expectEquals (other.getBandMod (0, lowCutSlot).lfo[(size_t) modFreq], macroSource (2));
            expectEquals (other.getBandMod (0, 1).lfo[(size_t) modGain], 0);

            // Name zuruecksetzen
            other.setMacroName (2, "");
            expectEquals (other.getMacroName (2), juce::String ("Makro 3"));

            // Mit Makros und LFO zugleich abspielen: stabil
            const auto y = runSine (other, 300.0f, 0.5);
            bool finite = true;
            for (float v : y)
                finite = finite && std::isfinite (v);
            expect (finite);
        }

        beginTest ("LFO-Regler modulierbar: Makro auf Rate, Notenwert, Phase und Amount");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;

            // Ohne Modulation: 1 Hz -> eine Periode pro Sekunde
            setParam (proc, lfoParamId (0, "rate"), 1.0f);
            runSine (proc, 1000.0f, 0.1);
            double c0 = proc.getLfoCycles (0);
            runSine (proc, 1000.0f, 1.0);
            expectWithinAbsoluteError (proc.getLfoCycles (0) - c0, 1.0, 0.02);

            // Makro 1 auf Rate von LFO 1, Tiefe +25 % Reglerweg, Makro auf 100 %
            proc.assignLfoTargetMod (0, lfoModRate, macroSource (0));
            proc.setLfoTargetModDepth (0, lfoModRate, 25.0f);
            expectEquals (proc.getLfoTargetMod (0, lfoModRate).source, macroSource (0));
            expect (proc.isModSourceUsed (macroSource (0)));
            setParam (proc, macroParamId (0), 100.0f);

            const float fastRate = lfoRateRange().convertFrom0to1 (lfoRateRange().convertTo0to1 (1.0f) + 0.25f);
            runSine (proc, 1000.0f, 0.1);
            c0 = proc.getLfoCycles (0);
            runSine (proc, 1000.0f, 1.0);
            expectWithinAbsoluteError (proc.getLfoCycles (0) - c0, (double) fastRate, 0.05 * fastRate);
            expectEquals (proc.apvts.getRawParameterValue (lfoParamId (0, "rate"))->load(), 1.0f);   // Regler unveraendert

            // Sync: Notenwert springt in Stufen (1/4 -> 1/8 bei 120 BPM: 4 statt 2 Perioden pro Sekunde)
            setParam (proc, lfoParamId (0, "sync"), 1.0f);
            setParam (proc, lfoParamId (0, "div"), (float) defaultLfoDivision);
            proc.setLfoTargetModDepth (0, lfoModRate, 100.0f * 2.0f / (float) (numLfoDivisions - 1));
            runSine (proc, 1000.0f, 0.1);
            c0 = proc.getLfoCycles (0);
            runSine (proc, 1000.0f, 1.0);
            expectWithinAbsoluteError (proc.getLfoCycles (0) - c0, 4.0, 0.05);
            setParam (proc, lfoParamId (0, "sync"), 0.0f);

            // Phase: Makro 2 verschiebt um 90 Grad
            proc.assignLfoTargetMod (0, lfoModPhase, macroSource (1));
            proc.setLfoTargetModDepth (0, lfoModPhase, 25.0f);
            setParam (proc, macroParamId (1), 100.0f);
            runSine (proc, 1000.0f, 0.1);
            expectWithinAbsoluteError (proc.getLfoOffsetNow (0), 0.25f, 0.01f);

            // Amount: LFO 1 auf Gain, Amount-Regler auf 0, Makro 3 holt ihn auf 100 % hoch
            setParam (proc, paramId (1, "freq"), 1000.0f);
            proc.removeLfoTargetMod (0, lfoModRate);
            proc.removeLfoTargetMod (0, lfoModPhase);
            expect (! proc.getLfoTargetMod (0, lfoModRate).modulates());
            setParam (proc, lfoParamId (0, "rate"), 2.0f);
            setParam (proc, lfoParamId (0, "amount"), 0.0f);
            proc.assignLfo (0, 1, modGain, 0);
            proc.setModDepth (0, 1, modGain, 25.0f);   // +-25 % von 36 dB = +-9 dB

            auto y = runSine (proc, 1000.0f, 1.5);
            auto spread = levelSpreadDb (y, 24000, 0.25f);
            expectWithinAbsoluteError (spread.second, 0.0f, 0.3f);   // Amount 0: nichts
            expectWithinAbsoluteError (spread.first, 0.0f, 0.3f);

            proc.assignLfoTargetMod (0, lfoModAmount, macroSource (2));
            proc.setLfoTargetModDepth (0, lfoModAmount, 50.0f);   // Reglerweg 0.5 -> 1.0 = +100 %
            setParam (proc, macroParamId (2), 100.0f);
            y = runSine (proc, 1000.0f, 1.5);
            spread = levelSpreadDb (y, 24000, 0.25f);
            expectWithinAbsoluteError (spread.second, 9.0f, 1.0f);
            expectWithinAbsoluteError (spread.first, -9.0f, 1.0f);
            expectWithinAbsoluteError (proc.getLfoAmountNow (0), 1.0f, 0.01f);

            // Speichern/Laden nimmt die Modulation der LFO-Regler mit
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto otherOwner = std::make_unique<EQAudioProcessor>();
            otherOwner->setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (otherOwner->getLfoTargetMod (0, lfoModAmount).source, macroSource (2));
            expectWithinAbsoluteError (otherOwner->getLfoTargetMod (0, lfoModAmount).depth, 0.5f, 0.001f);
        }

        beginTest ("LFO-Regler: LFO moduliert LFO, keine Selbstmodulation, Kreise bleiben stabil");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;

            // Selbstmodulation wird ignoriert (per Zuweisung und auch direkt ueber den Parameter)
            proc.assignLfoTargetMod (1, lfoModRate, 1);
            expectEquals (proc.getLfoTargetMod (1, lfoModRate).source, -1);
            setParam (proc, lfoModSourceId (1, lfoModRate), 2.0f);   // "LFO 2" auf LFO 2
            setParam (proc, lfoModDepthId (1, lfoModRate), 50.0f);
            expectEquals (proc.getLfoTargetMod (1, lfoModRate).source, -1);
            expect (! EQAudioProcessor::canModulateLfo (1, 1) && EQAudioProcessor::canModulateLfo (0, 1)
                    && EQAudioProcessor::canModulateLfo (macroSource (0), 1));

            // LFO 1 -> Rate von LFO 2 und LFO 2 -> Rate von LFO 1 (Kreis), dazu Phase und Amount
            proc.assignLfoTargetMod (1, lfoModRate, 0);
            proc.assignLfoTargetMod (0, lfoModRate, 1);
            proc.assignLfoTargetMod (0, lfoModAmount, 1);
            proc.assignLfoTargetMod (1, lfoModPhase, 0);
            expectWithinAbsoluteError (proc.getLfoTargetMod (1, lfoModRate).depth, 0.5f, 0.001f);   // Standardtiefe
            expect (proc.isLfoUsed (0) && proc.isLfoUsed (1));

            setParam (proc, lfoParamId (0, "rate"), 5.0f);
            setParam (proc, lfoParamId (1, "rate"), 0.5f);
            setParam (proc, paramId (1, "freq"), 1000.0f);
            proc.assignLfo (0, 1, modGain, 0);

            const auto y = runSine (proc, 1000.0f, 2.0, 0.25f, 48000.0, 333);
            bool finite = true;
            for (auto v : y)
                finite = finite && std::isfinite (v) && std::abs (v) < 4.0f;
            expect (finite);
            expect (std::isfinite (proc.getLfoCycles (0)) && std::isfinite (proc.getLfoCycles (1)));

            // Die Rate von LFO 2 schwankt durch LFO 1: in 2 s mehr bzw. weniger als 1 Periode
            const double c0 = proc.getLfoCycles (1);
            runSine (proc, 1000.0f, 2.0);
            const double cycles = proc.getLfoCycles (1) - c0;
            expect (cycles > 0.05 && cycles < 30.0);

            proc.removeLfoTargetMod (1, lfoModRate);
            expectEquals (proc.getLfoTargetMod (1, lfoModRate).source, -1);
        }

        beginTest ("LFO-Regler per Drag & Drop: Reiter schaltet um, Ziel Amount, nicht auf sich selbst");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            proc.editorLfo.store (0);

            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
            editor->setSize (editor->getWidth(), editor->getHeight());

            std::vector<juce::Component*> found;
            findComponents (*editor, [] (juce::Component& c) { return dynamic_cast<LfoPanel*> (&c) != nullptr; }, found);
            expectEquals ((int) found.size(), 1);
            auto& panel = *dynamic_cast<LfoPanel*> (found.front());

            // Griff des LFOs: Komponente mit Hand-Cursor im LFO-Feld
            auto findHandle = [&panel]() -> juce::Component*
            {
                for (auto* c : panel.getChildren())
                    if (c->getMouseCursor() == juce::MouseCursor (juce::MouseCursor::DraggingHandCursor))
                        return c;
                return nullptr;
            };

            auto* handle = findHandle();
            expect (handle != nullptr);

            auto dragTo = [&] (juce::Point<int> panelPoint, bool release, juce::Point<float> start)
            {
                const auto p = handle->getLocalPoint (&panel, panelPoint).toFloat();
                sendMouse (*handle, release ? MouseStep::up : MouseStep::drag, p, start);
            };

            if (handle != nullptr)
            {
                const auto start = handle->getLocalBounds().getCentre().toFloat();
                sendMouse (*handle, MouseStep::down, start, start);

                // LFO 1 ueber den Reiter von LFO 2 ziehen: das Feld zeigt LFO 2
                dragTo (panel.getTabBounds (1).getCentre(), false, start);
                expectEquals (panel.getShownLfo(), 1);

                // ... und auf Amount von LFO 2 fallen lassen
                const auto amountCentre = panel.getTargetSlider (lfoModAmount)->getBounds().getCentre();
                dragTo (amountCentre, false, start);
                dragTo (amountCentre, true, start);
                expectEquals (proc.getLfoTargetMod (1, lfoModAmount).source, 0);

                // Griff zeigt jetzt LFO 2: auf die eigenen Regler geht nicht
                const auto rateCentre = panel.getTargetSlider (lfoModRate)->getBounds().getCentre();
                const auto start2 = handle->getLocalBounds().getCentre().toFloat();
                sendMouse (*handle, MouseStep::down, start2, start2);
                dragTo (rateCentre, false, start2);
                dragTo (rateCentre, true, start2);
                expectEquals (proc.getLfoTargetMod (1, lfoModRate).source, -1);
            }

            // Optional Bilder fuer die Doku: EQT_SCREENSHOT_DIR=<Ordner>
            if (const auto dir = juce::SystemStats::getEnvironmentVariable ("EQT_SCREENSHOT_DIR", {}); dir.isNotEmpty())
            {
                proc.assignLfoTargetMod (1, lfoModRate, macroSource (0));
                proc.setLfoTargetModDepth (1, lfoModRate, 30.0f);
                setParam (proc, macroParamId (0), 70.0f);
                proc.assignLfoTargetMod (1, lfoModPhase, 2);
                setParam (proc, lfoParamId (1, "rate"), 0.5f);
                setParam (proc, lfoParamId (0, "rate"), 0.7f);
                setParam (proc, lfoParamId (1, "amount"), 30.0f);
                proc.assignLfo (0, 1, modGain, 1);
                proc.assignLfo (0, 1, modFreq, 0);
                runSine (proc, 1000.0f, 0.43);

                auto save = [&] (const juce::String& name)
                {
                    const auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
                    juce::File file (juce::File (dir).getChildFile (name));
                    file.deleteFile();
                    juce::FileOutputStream out (file);
                    juce::PNGImageFormat().writeImageToStream (img, out);
                };

                save ("lfo_regler_moduliert.png");

                // Makro-Amount (seit v0.17): Makro 1 auf Gain von Band 2, Amount verschieden
                proc.assignLfo (0, 2, modGain, macroSource (0));
                proc.setModDepth (0, 2, modGain, 40.0f);
                setParam (proc, macroAmountParamId (0), 60.0f);
                setParam (proc, macroAmountParamId (1), -40.0f);
                setParam (proc, macroAmountParamId (2), 0.0f);
                setParam (proc, macroParamId (1), 40.0f);
                runSine (proc, 1000.0f, 0.2);
                editor->repaint();
                save ("makro_amount.png");

                std::vector<juce::Component*> macroPanels;
                findComponents (*editor, [] (juce::Component& c) { return dynamic_cast<MacroPanel*> (&c) != nullptr; }, macroPanels);

                if (! macroPanels.empty())
                {
                    const auto img = macroPanels.front()->createComponentSnapshot (macroPanels.front()->getLocalBounds(), true, 2.0f);
                    juce::File file (juce::File (dir).getChildFile ("makro_amount_leiste.png"));
                    file.deleteFile();
                    juce::FileOutputStream out (file);
                    juce::PNGImageFormat().writeImageToStream (img, out);
                }

                setParam (proc, macroAmountParamId (0), 100.0f);
                setParam (proc, macroAmountParamId (1), 100.0f);
                setParam (proc, macroAmountParamId (2), 100.0f);
                setParam (proc, macroParamId (1), 0.0f);

                // Beim Ziehen von Makro 2 ueber LFO 3: Ziele leuchten
                panel.showLfo (2);
                found.clear();
                findComponents (*editor, [] (juce::Component& c) { return dynamic_cast<MacroPanel*> (&c) != nullptr; }, found);

                if (! found.empty())
                {
                    std::vector<juce::Component*> handles;
                    findComponents (*found.front(), [] (juce::Component& c)
                                    { return c.getMouseCursor() == juce::MouseCursor (juce::MouseCursor::DraggingHandCursor); }, handles);

                    if (handles.size() >= 2)
                    {
                        auto& mh = *handles[1];
                        const auto st = mh.getLocalBounds().getCentre().toFloat();
                        const auto target = mh.getLocalPoint (&panel, panel.getTargetSlider (lfoModAmount)->getBounds().getCentre().translated (14, -12)).toFloat();
                        sendMouse (mh, MouseStep::down, st, st);
                        sendMouse (mh, MouseStep::drag, target, st);
                        save ("lfo_regler_ziehen.png");
                        sendMouse (mh, MouseStep::up, st, st);   // zurueck auf den Griff: keine Zuweisung
                    }
                }
            }

            proc.editorBeingDeleted (editor.get());
        }

        beginTest ("LFO-Anzeige: Zufallsform passt auch nach vielen Perioden zur Position (Punkt auf der Linie)");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, lfoParamId (0, "shape"), (float) lfoRandom);
            setParam (proc, lfoParamId (0, "rate"), 7.0f);
            runSine (proc, 300.0f, 2.0);   // ca. 14 Perioden

            const double cycles = proc.getLfoCycles (0);
            expectGreaterThan (cycles, 10.0);
            expectWithinAbsoluteError (lfoShapeValue (lfoRandom, cycles, 1), proc.getLfoValue (0), 0.05f);
        }

        beginTest ("Spectral-Modus: Latenz wird gemeldet (nur wenn ein Band Spectral ist)");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            expectEquals (proc.getLatencySamples(), 0);

            setupDynamicBand (proc, true);
            proc.prepareToPlay (48000.0, 512);
            expectEquals (proc.getLatencySamples(), 2048);

            proc.prepareToPlay (96000.0, 512);
            expectEquals (proc.getLatencySamples(), 4096);

            // Umschalten im ersten Block (z. B. Projekt laden): sofort
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            buffer.clear();
            setParam (proc, paramId (3, "spectral"), 0.0f);
            proc.processBlock (buffer, midi);
            expectEquals (proc.getLatencySamples(), 0);

            // Waehrend des Abspielens: erst wird der Ausgang ausgeblendet (10 ms), dann umgeschaltet
            setParam (proc, paramId (3, "spectral"), 1.0f);
            proc.processBlock (buffer, midi);
            expectEquals (proc.getLatencySamples(), 0);

            for (int i = 0; i < 4; ++i)
                proc.processBlock (buffer, midi);

            expectEquals (proc.getLatencySamples(), 4096);
        }

        beginTest ("Spectral-Modus ohne Gain-Aenderung: Signal kommt exakt (verzoegert) wieder heraus");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setupDynamicBand (proc, true);
            setParam (proc, paramId (3, "thresh"), 0.0f);   // nichts ueberschreitet den Threshold
            setParam (proc, paramId (lowCutSlot, "on"), 0.0f);  // Low/High Cut der Grundeinstellung aus,
            setParam (proc, paramId (highCutSlot, "on"), 0.0f); // damit nur die FFT im Spiel ist

            juce::Random rng (7);
            std::vector<float> input (48000);
            for (auto& v : input)
                v = (rng.nextFloat() * 2.0f - 1.0f) * 0.25f;

            const auto output = runSignal (proc, input);
            const int latency = proc.getLatencySamples();
            float maxError = 0.0f;

            for (size_t n = (size_t) latency; n < input.size(); ++n)
                maxError = juce::jmax (maxError, std::abs (output[n] - input[n - (size_t) latency]));

            expectEquals (latency, 2048);
            expectLessThan (maxError, 1.0e-4f);
        }

        beginTest ("Spectral-Modus: nur die laute Frequenz wird abgesenkt, die leise im selben Band nicht");
        {
            const double sr = 48000.0;
            const auto input = twoTones (sr);
            const size_t from = (size_t) sr, len = 16384;   // eingeschwungener Teil

            const double in1000 = toneLevelDb (input, from, len, 1000.0, sr);
            const double in1300 = toneLevelDb (input, from, len, 1300.0, sr);

            auto spectralProcOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& spectralProc = *spectralProcOwner;
            setupDynamicBand (spectralProc, true);
            const auto outSpectral = runSignal (spectralProc, input, sr);

            auto bandProcOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& bandProc = *bandProcOwner;
            setupDynamicBand (bandProc, false);
            const auto outBand = runSignal (bandProc, input, sr);

            const double spec1000 = toneLevelDb (outSpectral, from, len, 1000.0, sr) - in1000;
            const double spec1300 = toneLevelDb (outSpectral, from, len, 1300.0, sr) - in1300;
            const double band1000 = toneLevelDb (outBand, from, len, 1000.0, sr) - in1000;
            const double band1300 = toneLevelDb (outBand, from, len, 1300.0, sr) - in1300;

            std::cout << "  Spectral: 1 kHz " << spec1000 << " dB, 1,3 kHz " << spec1300 << " dB" << std::endl;
            std::cout << "  Ganzes Band: 1 kHz " << band1000 << " dB, 1,3 kHz " << band1300 << " dB" << std::endl;

            expectLessThan (spec1000, -6.0);                         // laute Frequenz deutlich runter
            expectWithinAbsoluteError (spec1300, 0.0, 1.0);          // leise Frequenz bleibt
            expectLessThan (band1300, -6.0);                         // normaler Modus zieht alles mit
        }

        beginTest ("Zufaellige Einstellungen mit Automation: keine NaN/Inf, Filter bleiben stabil");
        {
            juce::Random rng;

            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
            {
                for (int blockSize : { 1, 64, 441, 2048 })
                {
                    auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
                    auto& proc = *procOwner;
                    rng.setSeed (1234);   // fester Startwert: immer gleiche "Zufalls"-Werte

                    // Neuere Parameter (Makro-Amount, v0.17) bekommen eigene Zufallswerte, damit die
                    // Folge fuer die aelteren Parameter gleich bleibt wie vorher
                    juce::Random rngNew (4321);
                    auto isNewParam = [] (juce::AudioProcessorParameter* p)
                    {
                        if (auto* wp = dynamic_cast<juce::RangedAudioParameter*> (p))
                            return wp->getParameterID().endsWith ("_amount") && wp->getParameterID().startsWith ("macro");
                        return false;
                    };
                    auto randomise = [&] (juce::AudioProcessorParameter* p)
                    {
                        p->setValueNotifyingHost (isNewParam (p) ? rngNew.nextFloat() : rng.nextFloat());
                    };

                    for (auto* p : proc.getParameters())
                        randomise (p);

                    proc.setRateAndBufferSizeDetails (sr, blockSize);
                    proc.prepareToPlay (sr, blockSize);

                    juce::AudioBuffer<float> buffer (2, blockSize);
                    juce::MidiBuffer midi;
                    bool allFinite = true;
                    float peak = 0.0f;

                    const int numBlocks = juce::jmax (1, (int) (sr / 2) / blockSize);   // ca. 0,5 s
                    const int automationEvery = (int) (sr * 0.05);                       // alle 50 ms
                    int nextAutomation = automationEvery;

                    for (int blk = 0; blk < numBlocks; ++blk)
                    {
                        // Regelmaessig Parameter waehrend des Abspielens aendern (Automation)
                        if (blk * blockSize >= nextAutomation)
                        {
                            nextAutomation += automationEvery;

                            for (auto* p : proc.getParameters())
                            {
                                if (isNewParam (p))
                                {
                                    if (rngNew.nextInt (4) == 0)
                                        p->setValueNotifyingHost (rngNew.nextFloat());
                                }
                                else if (rng.nextInt (4) == 0)
                                {
                                    p->setValueNotifyingHost (rng.nextFloat());
                                }
                            }
                        }

                        for (int ch = 0; ch < 2; ++ch)
                            for (int i = 0; i < blockSize; ++i)
                                buffer.setSample (ch, i, rng.nextFloat() * 2.0f - 1.0f);

                        proc.processBlock (buffer, midi);

                        for (int ch = 0; ch < 2; ++ch)
                            for (int i = 0; i < blockSize; ++i)
                            {
                                const float s = buffer.getSample (ch, i);
                                allFinite = allFinite && std::isfinite (s);
                                peak = juce::jmax (peak, std::abs (s));
                            }
                    }

                    // Stabilitaet: Nach dem Signal drei Sekunden Stille. Ein stabiler Filter
                    // klingt aus, ein instabiler schwingt weiter oder wird immer lauter.
                    // (Extreme Einstellungen duerfen sehr laut sein, aber nicht "weiterlaufen".)
                    float tail = 0.0f;

                    for (int blk = 0; blk < juce::jmax (1, (int) (3 * sr) / blockSize); ++blk)
                    {
                        buffer.clear();
                        proc.processBlock (buffer, midi);
                        tail = buffer.getMagnitude (0, 0, blockSize);
                        allFinite = allFinite && std::isfinite (tail);
                    }

                    const auto where = juce::String (sr) + " Hz, Block " + juce::String (blockSize);
                    expect (allFinite, "NaN/Inf bei " + where);
                    expectLessThan (tail, 1.0e-3f, "Filter klingt nicht aus bei " + where
                                                     + " (Spitze vorher: " + juce::String (peak) + ")");
                }
            }
        }

        beginTest ("Stille rein, Stille raus");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            for (int b = 0; b < numSlots; ++b)
            {
                setParam (proc, paramId (b, "on"), 1.0f);

                if (! isCutSlot (b))
                    setParam (proc, paramId (b, "used"), 1.0f);
            }

            proc.setRateAndBufferSizeDetails (48000.0, 256);
            proc.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;

            for (int i = 0; i < 100; ++i)
            {
                buffer.clear();
                proc.processBlock (buffer, midi);
            }

            expectLessThan (buffer.getMagnitude (0, 256), 1.0e-6f);
        }

        beginTest ("Mono-Betrieb funktioniert");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            juce::AudioProcessor::BusesLayout mono;
            mono.inputBuses.add (juce::AudioChannelSet::mono());
            mono.outputBuses.add (juce::AudioChannelSet::mono());

            expect (proc.setBusesLayout (mono));
            expectEquals (proc.getTotalNumOutputChannels(), 1);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("Speichern und Laden (Projekt in der DAW) stellt alle Parameter wieder her");
        {
            auto originalOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& original = *originalOwner;
            juce::Random rng (99);

            // Wert einmal "einrasten" lassen (Schalter kennen nur 0 und 1)
            for (auto* p : original.getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
                    rp->setValueNotifyingHost (rp->convertTo0to1 (rp->convertFrom0to1 (rng.nextFloat())));

            juce::MemoryBlock state;
            original.getStateInformation (state);

            auto restoredOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& restored = *restoredOwner;
            restored.setStateInformation (state.getData(), (int) state.getSize());

            auto& a = original.getParameters();
            auto& b = restored.getParameters();
            expectEquals (a.size(), b.size());

            for (int i = 0; i < juce::jmin (a.size(), b.size()); ++i)
                expectWithinAbsoluteError (b[i]->getValue(), a[i]->getValue(), 1.0e-4f,
                                           "Parameter " + b[i]->getName (64));
        }

        beginTest ("EQs in Reihe: Standard ist ein EQ, neue EQs klingen neutral");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            expectEquals (proc.getNumStages(), 1);
            expect (proc.isStageOn (0));

            const float lowOneStage = measureGainDb (proc, 30.0f);   // Low Cut 20 Hz von EQ 1
            expectEquals (proc.addStage(), 1);
            expectEquals (proc.getNumStages(), 2);
            expectWithinAbsoluteError (measureGainDb (proc, 30.0f), lowOneStage, 0.05f);   // kein zweiter Low Cut
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
            expect (! proc.getBandSettings (1, lowCutSlot).on);
            expectEquals (proc.getNumUsedBands (1), defaultNumBands);

            while (proc.addStage() >= 0) {}
            expectEquals (proc.getNumStages(), maxEqStages);
            expectEquals (proc.addStage(), -1);
        }

        beginTest ("EQs in Reihe: Gains addieren sich, Bypass und Entfernen");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.addStage();
            setParam (proc, paramId (0, 1, "gain"), 6.0f);   // EQ 1, Band 2 (Peak 1 kHz)
            setParam (proc, paramId (1, 1, "gain"), 4.0f);   // EQ 2, Band 2 (Peak 1 kHz)
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 10.0f, 0.3f);

            proc.setStageOn (1, false);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 6.0f, 0.3f);
            proc.setStageOn (1, true);

            // Dritten EQ anhaengen, dann EQ 1 entfernen: EQ 2 und 3 ruecken nach
            expectEquals (proc.addStage(), 2);
            setParam (proc, paramId (2, 1, "gain"), -2.0f);
            proc.removeStage (0);
            expectEquals (proc.getNumStages(), 2);
            expectWithinAbsoluteError (proc.getBandSettings (0, 1).gain, 4.0f, 0.01f);
            expectWithinAbsoluteError (proc.getBandSettings (1, 1).gain, -2.0f, 0.01f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 2.0f, 0.3f);

            // Verschieben und Duplizieren
            expectEquals (proc.moveStage (1, -1), 0);
            expectWithinAbsoluteError (proc.getBandSettings (0, 1).gain, -2.0f, 0.01f);
            expectWithinAbsoluteError (proc.getBandSettings (1, 1).gain, 4.0f, 0.01f);
            expectEquals (proc.duplicateStage (0), 1);
            expectEquals (proc.getNumStages(), 3);
            expectWithinAbsoluteError (proc.getBandSettings (1, 1).gain, -2.0f, 0.01f);
            expectWithinAbsoluteError (proc.getBandSettings (2, 1).gain, 4.0f, 0.01f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.3f);
        }

        beginTest ("EQs in Reihe: Spectral-Latenz addiert sich");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setupDynamicBand (proc, true);
            proc.addStage();
            setParam (proc, paramId (1, 3, "used"), 1.0f);
            setParam (proc, paramId (1, 3, "range"), -6.0f);
            setParam (proc, paramId (1, 3, "spectral"), 1.0f);
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            expectEquals (proc.getLatencySamples(), 4096);

            // Abgeschalteter EQ verzoegert nicht
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            buffer.clear();
            proc.setStageOn (1, false);
            proc.processBlock (buffer, midi);
            expectEquals (proc.getLatencySamples(), 2048);

            // Waehrend des Abspielens wieder an: nach dem Ausblenden (10 ms) wieder beide
            proc.setStageOn (1, true);

            for (int i = 0; i < 4; ++i)
                proc.processBlock (buffer, midi);

            expectEquals (proc.getLatencySamples(), 4096);
        }

        beginTest ("EQs in Reihe: Speichern/Laden, alte Projekte haben einen EQ");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.addStage();
            setParam (proc, paramId (1, 1, "gain"), 5.0f);
            proc.editorStage.store (1);

            juce::MemoryBlock data;
            proc.getStateInformation (data);

            auto loadedOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& loaded = *loadedOwner;
            loaded.setStateInformation (data.getData(), (int) data.getSize());
            expectEquals (loaded.getNumStages(), 2);
            expectEquals (loaded.editorStage.load(), 1);
            expectWithinAbsoluteError (loaded.getBandSettings (1, 1).gain, 5.0f, 0.01f);

            // Zustand ohne eq_count (Version 0.9): ein EQ, auch wenn vorher mehr eingestellt waren
            auto xml = loaded.apvts.copyState().createXml();
            for (auto* child : xml->getChildWithTagNameIterator ("PARAM"))
                if (child->getStringAttribute ("id") == ParamIDs::eqCount
                    || child->getStringAttribute ("id").startsWith ("e2_") || child->getStringAttribute ("id").startsWith ("eq"))
                    child->setAttribute ("id", "removed");
            xml->setAttribute ("stateVersion", 2);
            juce::MemoryBlock oldData;
            juce::AudioProcessor::copyXmlToBinary (*xml, oldData);

            loaded.setStateInformation (oldData.getData(), (int) oldData.getSize());
            expectEquals (loaded.getNumStages(), 1);
            expect (loaded.isStageOn (0));
        }

        beginTest ("Range-Modus: Bereiche mit eigenem Gain, gleicher Gain = exakt flach");
        {
            // Standard: Baender bei 100 Hz, 1 kHz, 8 kHz -> Bereiche bis 1 kHz, 1-8 kHz, ab 8 kHz
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (lowCutSlot, "on"), 0.0f);
            setParam (proc, paramId (highCutSlot, "on"), 0.0f);
            proc.setRangeMode (0, true);
            expect (proc.isRangeMode (0));

            for (int b = 0; b < 3; ++b)
                setParam (proc, paramId (b, "gain"), 4.0f);

            for (float f : { 40.0f, 1000.0f, 3000.0f, 12000.0f })
                expectWithinAbsoluteError (measureGainDb (proc, f), 4.0f, 0.05f, juce::String (f) + " Hz");

            setParam (proc, paramId (0, "gain"), -6.0f);
            setParam (proc, paramId (1, "gain"), 3.0f);
            setParam (proc, paramId (2, "gain"), 0.0f);

            expectWithinAbsoluteError (measureGainDb (proc, 100.0f),   -6.0f, 0.3f);
            expectWithinAbsoluteError (measureGainDb (proc, 2800.0f),   3.0f, 0.4f);
            expectWithinAbsoluteError (measureGainDb (proc, 16000.0f),  0.0f, 0.3f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f),  -1.5f, 0.5f);   // Grenze: halber Weg

            // Bereich ausschalten = 0 dB in diesem Bereich
            setParam (proc, paramId (0, "on"), 0.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 100.0f), 0.0f, 0.3f);
            setParam (proc, paramId (0, "on"), 1.0f);

            // Smooth: Uebergang breiter -> eine Oktave unter der Grenze deutlich naeher an der Mitte
            const float steep = measureGainDb (proc, 500.0f);
            setParam (proc, paramId (1, "smooth"), 1.0f);
            const float soft = measureGainDb (proc, 500.0f);
            std::cout << "  Range 500 Hz: normal " << steep << " dB, Smooth " << soft << " dB" << std::endl;
            expectLessThan (steep, -5.7f);
            expectGreaterThan (soft, steep + 1.5f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), -1.5f, 0.5f);   // Mitte bleibt

            // Grenze verschieben: Bereich 2 beginnt jetzt bei 4 kHz
            setParam (proc, paramId (1, "smooth"), 0.0f);
            setParam (proc, paramId (1, "freq"), 4000.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 2000.0f), -6.0f, 0.5f);

            // Zurueck in den Node-Modus: wieder Peak/Shelves
            proc.setRangeMode (0, false);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 1.0f);   // Peak bei 4 kHz mit +3, Shelves
        }

        beginTest ("Range-Modus: Low Cut / High Cut beim Umschalten standardmaessig aus");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);
            setParam (proc, paramId (highCutSlot, "on"), 1.0f);
            proc.setRangeMode (0, true);
            expect (! proc.getBandSettings (0, lowCutSlot).on);
            expect (! proc.getBandSettings (0, highCutSlot).on);

            // Im Range-Modus wieder eingeschaltet: Cut wirkt, Umschalten zurueck aendert nichts
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);
            setParam (proc, paramId (lowCutSlot, "freq"), 1000.0f);
            expectLessThan (measureGainDb (proc, 50.0f), -30.0f);
            proc.setRangeMode (0, false);
            expect (proc.getBandSettings (0, lowCutSlot).on);
        }

        beginTest ("Range-Modus: Dynamik und Spectral pro Bereich");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            setParam (proc, paramId (lowCutSlot, "on"), 0.0f);
            setParam (proc, paramId (highCutSlot, "on"), 0.0f);
            proc.setRangeMode (0, true);
            setParam (proc, paramId (1, "thresh"), -40.0f);
            setParam (proc, paramId (1, "range"), -12.0f);

            const float loud  = measureGainDb (proc, 2800.0f, 0.5f);     // -6 dBFS im Bereich 1-8 kHz
            const float quiet = measureGainDb (proc, 2800.0f, 0.001f);
            const float other = measureGainDb (proc, 200.0f, 0.5f);      // anderer Bereich: keine Regelung
            expectLessThan (loud, -8.0f);
            expectWithinAbsoluteError (quiet, 0.0f, 0.3f);
            expectWithinAbsoluteError (other, 0.0f, 0.3f);

            // Spectral: Latenz, und nur der laute Ton im Bereich wird geregelt
            setParam (proc, paramId (1, "spectral"), 1.0f);
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            expectEquals (proc.getLatencySamples(), 2048);
            expect (proc.isSpectralProcessingActive());
        }

        beginTest ("Range-Modus: Bereiche teilen/entfernen und Oberflaeche");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.addStage();
            proc.setRangeMode (1, true);
            expect (! proc.isRangeMode (0));
            setParam (proc, paramId (1, 1, "gain"), 5.0f);

            // Neuer Bereich bei 2 kHz uebernimmt den Gain (+5) -> Klang gleich
            const float before = measureGainDb (proc, 3000.0f);
            const int band = proc.addBand (1, 2000.0f, proc.getBandSettings (1, 1).gain);
            expectGreaterOrEqual (band, 0);
            expectWithinAbsoluteError (measureGainDb (proc, 3000.0f), before, 0.05f);

            proc.removeBand (1, 0);   // unterster Bereich weg: der naechste reicht jetzt bis ganz unten
            std::array<BandSettings, numSlots> settings;
            proc.getStageSettings (1, settings);
            expectWithinAbsoluteError (settings[1].rangeLo, 0.0f, 0.001f);

            proc.editorStage.store (1);
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
            juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
            {
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);
            }
            proc.editorBeingDeleted (editor.get());
        }

        beginTest ("EQs in Reihe: Oberflaeche mit Reitern und Vergleich");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            proc.addStage();
            proc.addStage();
            proc.editorStage.store (2);

            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
            juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
            {
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);
            }

            // EQ entfernen, waehrend er angezeigt wird: Zeichnen darf nicht abstuerzen
            proc.removeStage (2);
            {
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);
            }

            proc.editorBeingDeleted (editor.get());
        }

        beginTest ("Oberflaeche laesst sich oeffnen und schliessen");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);

            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
            expect (editor != nullptr);

            if (editor != nullptr)
            {
                expectGreaterThan (editor->getWidth(), 0);
                expectGreaterThan (editor->getHeight(), 0);

                // Einmal in ein Bild zeichnen: findet Abstuerze in paint()
                juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);

                proc.editorBeingDeleted (editor.get());
            }
        }

        beginTest ("Fenstergroesse: skalierbar, begrenzt und im Projekt gespeichert");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);

            {
                std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
                expect (editor->isResizable());
                expectEquals (editor->getWidth(), 1120);   // Grundgroesse beim ersten Oeffnen
                expectEquals (editor->getHeight(), EditorContent::baseHeight);

                // Vergroessern wie mit dem Eckgriff: Seitenverhaeltnis bleibt erhalten
                editor->setBoundsConstrained ({ 0, 0, 1680, 1000 });
                expectEquals (editor->getWidth(), 1680);
                expectEquals (editor->getHeight(), juce::roundToInt (1680.0 * EditorContent::baseHeight / 1120.0));

                // Die Oberflaeche fuellt das ganze Fenster aus
                auto* content = editor->getChildComponent (0);
                expect (content != nullptr && content->getBoundsInParent() == editor->getLocalBounds());

                // Grenzen: nicht kleiner als 60 %, nicht groesser als 200 %
                editor->setBoundsConstrained ({ 0, 0, 100, 80 });
                expectEquals (editor->getWidth(), 672);
                editor->setBoundsConstrained ({ 0, 0, 5000, 4000 });
                expectEquals (editor->getWidth(), 2240);

                editor->setBoundsConstrained ({ 0, 0, 1400, 1100 });
                expectEquals (editor->getWidth(), 1400);
                proc.editorBeingDeleted (editor.get());
            }

            // Groesse wandert mit dem Projekt ...
            juce::MemoryBlock state;
            proc.getStateInformation (state);

            auto restoredOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)

            auto& restored = *restoredOwner;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.editorWidth.load(), 1400);

            // ... und das Fenster oeffnet wieder in dieser Groesse
            std::unique_ptr<juce::AudioProcessorEditor> editor (restored.createEditorIfNeeded());
            expectEquals (editor->getWidth(), 1400);
            expectEquals (editor->getHeight(), juce::roundToInt (1400.0 * EditorContent::baseHeight / 1120.0));

            juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
            juce::Graphics g (img);
            editor->paintEntireComponent (g, false);
            restored.editorBeingDeleted (editor.get());
        }

        beginTest ("Instanzen-Menue: Liste, Namen, Reihenfolge, Ausblenden");
        {
            auto& registry = InstanceRegistry::get();
            const auto before = registry.getInstances().size();

            auto a = std::make_unique<EQAudioProcessor>();
            auto b = std::make_unique<EQAudioProcessor>();
            auto c = std::make_unique<EQAudioProcessor>();
            expectEquals ((int) registry.getInstances().size(), (int) before + 3);

            // Name: eigener Name > Spurname > "EQT <Nummer>"
            expect (registry.getDisplayName (*a).startsWith ("EQT "));
            juce::AudioProcessor::TrackProperties track;
            track.name = "Vocals";
            b->updateTrackProperties (track);
            expectEquals (registry.getDisplayName (*b), juce::String ("Vocals"));
            registry.setCustomName (*c, "Bass");
            expectEquals (registry.getDisplayName (*c), juce::String ("Bass"));
            registry.setCustomName (*a, "Drums");

            auto order = [&]
            {
                juce::StringArray names;
                for (auto* p : registry.getInstances())
                    if (p == a.get() || p == b.get() || p == c.get())
                        names.add (registry.getDisplayName (*p));
                return names.joinIntoString (",");
            };

            expectEquals (order(), juce::String ("Drums,Vocals,Bass"));
            registry.sortByName();
            expectEquals (order(), juce::String ("Bass,Drums,Vocals"));
            registry.move (*b, -1);
            expectEquals (order(), juce::String ("Bass,Vocals,Drums"));

            registry.setHidden (*a, true);
            expect (registry.isHidden (*a));

            // Name, Position und Ausblenden wandern mit dem Projekt, Parameter bleiben unberuehrt
            juce::MemoryBlock state;
            a->getStateInformation (state);
            a.reset();
            expectEquals ((int) registry.getInstances().size(), (int) before + 2);

            auto restored = std::make_unique<EQAudioProcessor>();
            restored->setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (registry.getDisplayName (*restored), juce::String ("Drums"));
            expect (registry.isHidden (*restored));
            expect (! restored->apvts.state.hasProperty ("instanceName"));
        }

        beginTest ("Sidechain zwischen Instanzen: Bass-Band reagiert auf Kick-Band");
        {
            auto& registry = InstanceRegistry::get();
            auto kick = std::make_unique<EQAudioProcessor>();
            auto bass = std::make_unique<EQAudioProcessor>();
            constexpr double sr = 48000.0;
            constexpr int bs = 512;

            // Kick: Band 4 = Peak 60 Hz (ohne eigene Dynamik), Bass: Band 4 = Peak 1 kHz
            for (auto* p : { kick.get(), bass.get() })
            {
                setParam (*p, paramId (3, "used"), 1.0f);
                setParam (*p, paramId (3, "on"), 1.0f);
                setParam (*p, paramId (3, "type"), (float) typePeak);
                setParam (*p, paramId (3, "q"), 1.0f);
                p->setRateAndBufferSizeDetails (sr, bs);
                p->prepareToPlay (sr, bs);
            }

            setParam (*kick, paramId (3, "freq"), 60.0f);
            setParam (*bass, paramId (3, "freq"), 1000.0f);

            bass->connectSidechain (0, 3, { registry.getUid (*kick), 0, 3 });
            expect (bass->isSidechainResolved (0, 3));
            expectWithinAbsoluteError (bass->getBandSettings (0, 3).range, -6.0f, 0.01f);   // Startwerte
            expectWithinAbsoluteError (bass->getBandSettings (0, 3).thresh, -30.0f, 0.01f);
            expect (bass->getBandSettings (0, 3).externalKey);

            // Kick laut (60 Hz, -6 dBFS) oder still; Bass immer leise (1 kHz, -40 dBFS, unter dem
            // Threshold). Liefert die Pegelaenderung des Basses am Ende (dB).
            auto run = [&] (bool kickPlays, bool bassFirst)
            {
                juce::AudioBuffer<float> kb (2, bs), bb (2, bs);
                juce::MidiBuffer midi;
                double phaseK = 0.0, phaseB = 0.0, sumIn = 0.0, sumOut = 0.0;
                const int numBlocks = (int) (sr / bs);   // 1 Sekunde

                for (int blk = 0; blk < numBlocks; ++blk)
                {
                    for (int i = 0; i < bs; ++i)
                    {
                        const float k = kickPlays ? 0.5f * (float) std::sin (phaseK) : 0.0f;
                        const float b = 0.01f * (float) std::sin (phaseB);
                        phaseK += juce::MathConstants<double>::twoPi * 60.0 / sr;
                        phaseB += juce::MathConstants<double>::twoPi * 1000.0 / sr;

                        for (int ch = 0; ch < 2; ++ch)
                        {
                            kb.setSample (ch, i, k);
                            bb.setSample (ch, i, b);
                        }

                        if (blk >= numBlocks - 20)
                            sumIn += (double) b * b;
                    }

                    if (bassFirst)
                    {
                        bass->processBlock (bb, midi);
                        kick->processBlock (kb, midi);
                    }
                    else
                    {
                        kick->processBlock (kb, midi);
                        bass->processBlock (bb, midi);
                    }

                    if (blk >= numBlocks - 20)
                        for (int i = 0; i < bs; ++i)
                            sumOut += (double) bb.getSample (0, i) * bb.getSample (0, i);
                }

                return (float) (10.0 * std::log10 (sumOut / sumIn));
            };

            // Kick ca. -9 dBFS im Band, 21 dB ueber -30 -> 10,5 dB, begrenzt auf Range -6 dB
            expectWithinAbsoluteError (run (true, false), -6.0f, 0.5f);
            expectWithinAbsoluteError (run (false, false), 0.0f, 0.3f);    // Kick still -> Bass frei
            expectWithinAbsoluteError (run (true, true), -6.0f, 0.5f);     // andere Reihenfolge (1 Block spaeter)
            expectLessThan (bass->getDetectedLevelDb (0, 3), -3.0f);       // Anzeige zeigt den Kick-Pegel
            expectGreaterThan (bass->getDetectedLevelDb (0, 3), -15.0f);

            // Speichern/Laden: Verbindung bleibt, auch wenn die Quelle neu geladen wird
            juce::MemoryBlock kickState, bassState;
            kick->getStateInformation (kickState);
            bass->getStateInformation (bassState);
            bass.reset();
            kick.reset();

            bass = std::make_unique<EQAudioProcessor>();
            bass->setStateInformation (bassState.getData(), (int) bassState.getSize());
            expect (bass->getSidechainLink (0, 3).has_value());
            expect (! bass->isSidechainResolved (0, 3));   // Kick noch nicht geladen

            kick = std::make_unique<EQAudioProcessor>();
            kick->setStateInformation (kickState.getData(), (int) kickState.getSize());
            expect (bass->isSidechainResolved (0, 3));
            for (auto* p : { kick.get(), bass.get() })
            {
                p->setRateAndBufferSizeDetails (sr, bs);
                p->prepareToPlay (sr, bs);
            }
            expectWithinAbsoluteError (run (true, false), -6.0f, 0.5f);

            // Kopie der Kick-Spur bekommt eine eigene Kennung
            auto kickCopy = std::make_unique<EQAudioProcessor>();
            kickCopy->setStateInformation (kickState.getData(), (int) kickState.getSize());
            expect (registry.getUid (*kickCopy) != registry.getUid (*kick));

            // Quelle geloescht -> keine Wirkung mehr, kein Absturz
            kick.reset();
            expect (! bass->isSidechainResolved (0, 3));
            {
                juce::AudioBuffer<float> bb (2, bs);
                juce::MidiBuffer midi;
                bb.clear();
                bass->processBlock (bb, midi);
            }

            // Band entfernen trennt die Verbindung
            bass->removeBand (0, 3);
            expect (! bass->getSidechainLink (0, 3).has_value());
        }

        beginTest ("Sidechain: EQs verschieben/entfernen nimmt die Verbindung mit");
        {
            auto src = std::make_unique<EQAudioProcessor>();
            auto dst = std::make_unique<EQAudioProcessor>();
            const auto uid = InstanceRegistry::get().getUid (*src);

            dst->addStage();
            dst->setSidechainLink (0, 1, EQAudioProcessor::SidechainLink { uid, 0, 1 });
            expect (dst->moveStage (0, +1) == 1);
            expect (! dst->getSidechainLink (0, 1).has_value());
            expect (dst->getSidechainLink (1, 1).has_value());
            dst->removeStage (0);
            expect (dst->getSidechainLink (0, 1).has_value());
            dst->removeStage (0);   // letzter EQ bleibt
            expect (dst->getSidechainLink (0, 1).has_value());
        }

        beginTest ("Vergleich: Baender ziehen, Regler, Sidechain per Rechtsklick-Ziehen, Frequenz der Quelle");
        {
            auto kick = std::make_unique<EQAudioProcessor>();
            auto bass = std::make_unique<EQAudioProcessor>();

            for (auto* p : { kick.get(), bass.get() })
            {
                p->setRateAndBufferSizeDetails (48000.0, 512);
                p->prepareToPlay (48000.0, 512);
            }

            const int kickBand = kick->addBand (0, 60.0f);
            const int bassBand = bass->addBand (0, 120.0f);
            expect (kickBand >= 0 && bassBand >= 0);

            InstanceOverview overview (*kick);
            overview.setBounds (0, 0, 1200, 700);
            overview.setVisible (true);

            auto getRows = [&]
            {
                std::vector<juce::Component*> rows;
                findComponents (overview, [] (juce::Component& c) { return c.getComponentID() == "overviewRow"; }, rows);
                std::sort (rows.begin(), rows.end(), [] (auto* a, auto* b) { return a->getY() < b->getY(); });
                return rows;
            };

            // Punkt eines Bands mit 0 dB in einer Zeile (gleiche Rechnung wie in der Uebersicht)
            auto pointAt = [] (juce::Component& row, float freq)
            {
                const auto area = row.getLocalBounds().withTrimmedLeft (InstanceOverview::listWidth).withTrimmedRight (10).reduced (0, 6).toFloat();
                return juce::Point<float> (area.getX() + InstanceOverview::freqToX (freq, area.getWidth()), area.getCentreY());
            };

            auto rows = getRows();
            expectEquals ((int) rows.size(), 2);

            if (rows.size() == 2)
            {
                // Zeile der Bass-Instanz suchen (Reihenfolge der Registry)
                auto rowOf = [&] (EQAudioProcessor& p) -> juce::Component*
                {
                    const auto all = InstanceRegistry::get().getInstances();
                    const auto it = std::find (all.begin(), all.end(), &p);
                    auto r = getRows();
                    return r[(size_t) std::distance (all.begin(), it)];
                };

                // 1) Bass-Band per Drag and Drop von 120 Hz auf 240 Hz ziehen
                auto* bassRow = rowOf (*bass);
                const auto start = pointAt (*bassRow, 120.0f);
                const auto end   = pointAt (*bassRow, 240.0f);
                sendMouse (*bassRow, MouseStep::down, start, start);
                sendMouse (*bassRow, MouseStep::drag, end, start);
                sendMouse (*bassRow, MouseStep::up, end, start);
                expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).freq, 240.0f, 8.0f);
                expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).gain, 0.0f, 0.5f);

                // Band ist ausgewaehlt: unten erscheint das Feld mit allen Reglern des Bands
                // (Freq, Gain, Q, Order, Thresh, Range, Attack, Release), verbunden mit der Instanz
                std::vector<juce::Component*> editors;
                findComponents (overview, [] (juce::Component& c) { return c.getComponentID() == "overviewEditor" && c.isVisible(); }, editors);
                expectEquals ((int) editors.size(), 1);

                std::vector<juce::Component*> knobs;
                if (editors.size() == 1)
                    findComponents (*editors[0], [] (juce::Component& c) { return dynamic_cast<juce::Slider*> (&c) != nullptr && c.isVisible(); }, knobs);
                expectEquals ((int) knobs.size(), 8);

                if (knobs.size() == 8)
                {
                    std::sort (knobs.begin(), knobs.end(), [] (auto* a, auto* b) { return a->getX() < b->getX(); });
                    dynamic_cast<juce::Slider*> (knobs[0])->setValue (500.0, juce::sendNotificationSync);
                    expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).freq, 500.0f, 1.0f);
                    dynamic_cast<juce::Slider*> (knobs[1])->setValue (4.0, juce::sendNotificationSync);
                    expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).gain, 4.0f, 0.05f);
                    dynamic_cast<juce::Slider*> (knobs[2])->setValue (3.0, juce::sendNotificationSync);
                    expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).q, 3.0f, 0.02f);
                    dynamic_cast<juce::Slider*> (knobs[1])->setValue (0.0, juce::sendNotificationSync);
                }

                // 2) Rechtsklick auf das Kick-Band und auf das Bass-Band ziehen = Sidechain (Kick -> Bass)
                auto* kickRow = rowOf (*kick);
                bassRow = rowOf (*bass);
                const auto from = pointAt (*kickRow, 60.0f);
                const auto to = pointAt (*bassRow, 500.0f) + (bassRow->getPosition() - kickRow->getPosition()).toFloat();
                sendMouse (*kickRow, MouseStep::down, from, from, true);
                sendMouse (*kickRow, MouseStep::drag, to, from, true);

                {
                    juce::Image img (juce::Image::ARGB, overview.getWidth(), overview.getHeight(), true);
                    juce::Graphics g (img);
                    overview.paintEntireComponent (g, false);   // Linie waehrend des Ziehens
                }

                sendMouse (*kickRow, MouseStep::up, to, from, true);

                const auto link = bass->getSidechainLink (0, bassBand);
                expect (link.has_value());
                if (link.has_value())
                {
                    expect (link->sourceUid == InstanceRegistry::get().getUid (*kick));
                    expectEquals (link->sourceBand, kickBand);
                }

                // 3) Knopf "Frequenz der Quelle" uebernimmt 60 Hz vom Kick-Band
                bassRow = rowOf (*bass);
                std::vector<juce::Component*> buttons;
                findComponents (overview, [] (juce::Component& c)
                {
                    auto* b = dynamic_cast<juce::TextButton*> (&c);
                    return b != nullptr && b->isVisible() && b->getButtonText().contains ("Quelle");
                }, buttons);
                expectEquals ((int) buttons.size(), 1);

                if (buttons.size() == 1)
                {
                    dynamic_cast<juce::TextButton*> (buttons[0])->onClick();
                    expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).freq, 60.0f, 0.5f);
                }

                // 4) Range-Modus: Bereich des Bass-Bands (Griff in der Mitte) nur im Gain ziehen
                bass->setRangeMode (0, true);
                bassRow = rowOf (*bass);
                const float before = bass->getBandSettings (0, bassBand).freq;
                std::vector<float> freqs;
                for (int b = 0; b < maxBands; ++b)
                    if (bass->isBandUsed (0, b))
                        freqs.push_back (bass->getBandSettings (0, b).freq);
                std::sort (freqs.begin(), freqs.end());
                const auto pos = (size_t) std::distance (freqs.begin(), std::find (freqs.begin(), freqs.end(), before));
                const float lo = pos == 0 ? 20.0f : before;
                const float hi = pos + 1 < freqs.size() ? freqs[pos + 1] : 20000.0f;
                const auto area = bassRow->getLocalBounds().withTrimmedLeft (InstanceOverview::listWidth).withTrimmedRight (10).reduced (0, 6).toFloat();
                const auto grab = juce::Point<float> (0.5f * (pointAt (*bassRow, lo).x + pointAt (*bassRow, hi).x), area.getCentreY());
                const auto moved = grab.translated (15.0f, -area.getHeight() * 0.25f);   // +12 dB, seitlich ohne Wirkung
                sendMouse (*bassRow, MouseStep::down, grab, grab);
                sendMouse (*bassRow, MouseStep::drag, moved, grab);
                sendMouse (*bassRow, MouseStep::up, moved, grab);
                expectWithinAbsoluteError (bass->getBandSettings (0, bassBand).freq, before, 0.01f);
                expect (bass->getBandSettings (0, bassBand).gain > 8.0f);
                {
                    juce::Image img (juce::Image::ARGB, overview.getWidth(), overview.getHeight(), true);
                    juce::Graphics g (img);
                    overview.paintEntireComponent (g, false);
                }
            }

            // Instanz verschwindet, waehrend der Vergleich offen ist
            bass.reset();
            juce::Image img (juce::Image::ARGB, overview.getWidth(), overview.getHeight(), true);
            juce::Graphics g (img);
            overview.paintEntireComponent (g, false);
            expectEquals ((int) getRows().size(), 1);
        }

        beginTest ("Instanzen-Menue: anderes Plugin im Fenster bearbeiten, Vergleich, Loeschen");
        {
            auto ownOwner = std::make_unique<EQAudioProcessor>();   // auf dem Heap (Stack unter Windows nur 1 MB)
            auto& own = *ownOwner;
            auto other = std::make_unique<EQAudioProcessor>();

            for (auto* p : { &own, other.get() })
            {
                p->setRateAndBufferSizeDetails (48000.0, 512);
                p->prepareToPlay (48000.0, 512);
            }

            std::unique_ptr<juce::AudioProcessorEditor> editor (own.createEditorIfNeeded());
            InstanceBar* bar = nullptr;
            for (auto* child : editor->getChildren())
                if (auto* b = dynamic_cast<InstanceBar*> (child))
                    bar = b;

            expect (bar != nullptr);
            if (bar == nullptr)
                return;

            // Andere Instanz anzeigen und ueber deren Oberflaeche einen Parameter aendern
            bar->onInstanceChosen (*other);
            auto* gainSlider = [&]() -> juce::Slider*
            {
                std::function<juce::Slider* (juce::Component&)> findGain = [&] (juce::Component& c) -> juce::Slider*
                {
                    for (auto* child : c.getChildren())
                    {
                        if (auto* s = dynamic_cast<juce::Slider*> (child); s != nullptr && s->isVisible()
                                && s->getName() == "gain")
                            return s;
                        if (auto* found = findGain (*child))
                            return found;
                    }
                    return nullptr;
                };
                return findGain (*editor);
            }();

            expect (gainSlider != nullptr);
            if (gainSlider != nullptr)
            {
                gainSlider->setValue (5.0, juce::sendNotificationSync);   // Gain von Band 1 der anderen Instanz
                expectWithinAbsoluteError (other->getBandSettings (0, 0).gain, 5.0f, 0.01f);
                expectWithinAbsoluteError (own.getBandSettings (0, 0).gain, 0.0f, 0.01f);
            }

            // Vergleichsansicht mit Audio zeichnen
            bar->onOverviewToggled (true);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            for (int i = 0; i < 512; ++i)
                buffer.setSample (0, i, 0.3f * std::sin ((float) i * 0.1f));
            other->processBlock (buffer, midi);

            juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
            {
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);
            }

            // Angezeigte Instanz wird aus dem Projekt geloescht -> Fenster zeigt wieder die eigene
            bar->onOverviewToggled (false);
            bar->onInstanceChosen (*other);
            other.reset();
            {
                juce::Graphics g (img);
                editor->paintEntireComponent (g, false);
            }

            own.editorBeingDeleted (editor.get());
        }

        beginTest ("LFO-Fenster: Reiterwechsel laesst Geschwindigkeit, Form und Phase der LFOs unveraendert");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();
            auto& proc = *procOwner;
            setParam (proc, lfoParamId (0, "rate"), 5.0f);
            setParam (proc, lfoParamId (0, "shape"), (float) lfoTriangle);
            setParam (proc, lfoParamId (0, "phase"), 90.0f);
            setParam (proc, lfoParamId (1, "rate"), 0.5f);
            setParam (proc, lfoParamId (1, "div"), 3.0f);

            auto rateOf = [&proc] (int l) { return proc.apvts.getRawParameterValue (lfoParamId (l, "rate"))->load(); };

            {
                LfoPanel panel (proc);
                panel.setSize (180, 320);

                for (int l : { 0, 1, 2, 0, 3, 1, 0 })
                    panel.showLfo (l);
            }

            expectWithinAbsoluteError (rateOf (0), 5.0f, 0.01f);
            expectWithinAbsoluteError (rateOf (1), 0.5f, 0.01f);
            expectEquals (juce::roundToInt (proc.apvts.getRawParameterValue (lfoParamId (0, "shape"))->load()), (int) lfoTriangle);
            expectWithinAbsoluteError (proc.apvts.getRawParameterValue (lfoParamId (0, "phase"))->load(), 90.0f, 0.5f);
            expectWithinAbsoluteError (proc.apvts.getRawParameterValue (lfoParamId (1, "div"))->load(), 3.0f, 0.01f);
            expect (std::abs (rateOf (2) - rateOf (3)) < 0.01f);   // unberuehrte LFOs behalten ihren Standardwert
        }

        beginTest ("Sidechain + Spectral: nur die Frequenzen, die in der Quelle laut sind, werden abgesenkt");
        {
            auto& registry = InstanceRegistry::get();
            auto kick = std::make_unique<EQAudioProcessor>();
            auto bass = std::make_unique<EQAudioProcessor>();
            constexpr double sr = 48000.0;
            constexpr int bs = 512;

            // Beide: Band 4 = Peak 100 Hz, Q 0.5 (breit, 50..200 Hz). Kick spielt 60 Hz laut,
            // der Bass spielt 60 Hz und 150 Hz leise (unter dem Threshold).
            for (auto* p : { kick.get(), bass.get() })
            {
                setParam (*p, paramId (3, "used"), 1.0f);
                setParam (*p, paramId (3, "on"), 1.0f);
                setParam (*p, paramId (3, "type"), (float) typePeak);
                setParam (*p, paramId (3, "freq"), 100.0f);
                setParam (*p, paramId (3, "q"), 0.5f);
                setParam (*p, paramId (lowCutSlot, "on"), 0.0f);
                p->setRateAndBufferSizeDetails (sr, bs);
            }

            bass->connectSidechain (0, 3, { registry.getUid (*kick), 0, 3 });
            setParam (*bass, paramId (3, "range"), -12.0f);
            setParam (*bass, paramId (3, "spectral"), 1.0f);
            expect (bass->getBandSettings (0, 3).externalKey);
            expect (bass->getBandSettings (0, 3).spectral);

            for (auto* p : { kick.get(), bass.get() })
                p->prepareToPlay (sr, bs);

            expectEquals (bass->getLatencySamples(), 2048);

            auto run = [&] (bool kickPlays, bool bassFirst)
            {
                const int numBlocks = (int) (2.0 * sr / bs);
                std::vector<float> bassIn, bassOut;
                juce::AudioBuffer<float> kb (2, bs), bb (2, bs);
                juce::MidiBuffer midi;
                double t = 0.0;

                for (int blk = 0; blk < numBlocks; ++blk)
                {
                    for (int i = 0; i < bs; ++i, t += 1.0 / sr)
                    {
                        const float k = kickPlays ? 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 60.0 * t) : 0.0f;
                        const float b = 0.01f * (float) (std::sin (juce::MathConstants<double>::twoPi * 60.0 * t)
                                                       + std::sin (juce::MathConstants<double>::twoPi * 150.0 * t));
                        bassIn.push_back (b);

                        for (int ch = 0; ch < 2; ++ch)
                        {
                            kb.setSample (ch, i, k);
                            bb.setSample (ch, i, b);
                        }
                    }

                    if (! bassFirst) kick->processBlock (kb, midi);
                    bass->processBlock (bb, midi);
                    if (bassFirst)   kick->processBlock (kb, midi);

                    for (int i = 0; i < bs; ++i)
                        bassOut.push_back (bb.getSample (0, i));
                }

                // eingeschwungener Teil, Ausgang um die Latenz verschoben
                const size_t from = (size_t) sr, len = 32768;
                std::vector<float> delayed (bassOut.begin() + 2048, bassOut.end());
                return std::pair { toneLevelDb (delayed, from, len, 60.0, sr) - toneLevelDb (bassIn, from, len, 60.0, sr),
                                   toneLevelDb (delayed, from, len, 150.0, sr) - toneLevelDb (bassIn, from, len, 150.0, sr) };
            };

            const auto [on60, on150] = run (true, false);
            const auto [off60, off150] = run (false, false);
            const auto [first60, first150] = run (true, true);
            std::cout << "  Kick an: 60 Hz " << on60 << " dB, 150 Hz " << on150 << " dB; Kick aus: "
                      << off60 << " / " << off150 << " dB" << std::endl;

            expectLessThan (on60, -8.0);                          // wo der Kick laut ist: runter
            expectWithinAbsoluteError (on150, 0.0, 1.0);          // daneben im selben Band: frei
            expectWithinAbsoluteError (off60, 0.0, 0.5);          // Kick still: alles frei
            expectWithinAbsoluteError (off150, 0.0, 0.5);
            expectLessThan (first60, -8.0);                        // andere Reihenfolge der Spuren
            expectLessThan (bass->getDetectedLevelDb (0, 3), -3.0f); // Anzeige: Pegel des Kicks
            expectGreaterThan (bass->getDetectedLevelDb (0, 3), -20.0f);

            // Quelle entfernt -> Stille als Key, nichts wird mehr abgesenkt
            kick.reset();
            expect (! bass->isSidechainResolved (0, 3));
        }

        beginTest ("Tiefe Frequenzen: gemessene Filterwirkung = Kurve im Analyzer");
        {
            // Misst mit Sinustoenen, was die Filter bei tiefen Frequenzen wirklich tun, und
            // vergleicht mit der Kurve, die der Analyzer zeichnet (computeBandStages).
            struct Case { const char* name; int slot; int type; float freq; float gain; float q; int slope; };
            const Case cases[] {
                { "Low Cut 80 Hz 12 dB/Okt",   lowCutSlot, typeLowCut,    80.0f,   0.0f, 0.71f, 1 },
                { "Low Cut 80 Hz 48 dB/Okt",   lowCutSlot, typeLowCut,    80.0f,   0.0f, 0.71f, 5 },
                { "Low Cut 30 Hz 96 dB/Okt",   lowCutSlot, typeLowCut,    30.0f,   0.0f, 0.71f, 7 },
                { "Low Shelf 100 Hz -12 dB",   3,          typeLowShelf, 100.0f, -12.0f, 0.71f, 1 },
                { "Low Shelf 60 Hz -18 dB 4.", 3,          typeLowShelf,  60.0f, -18.0f, 0.71f, 3 },
                { "Peak 50 Hz -12 dB Q 4",     3,          typePeak,      50.0f, -12.0f, 4.0f,  1 },
                { "Peak 30 Hz +9 dB Q 2",      3,          typePeak,      30.0f,   9.0f, 2.0f,  1 },
            };

            float worst = 0.0f, worstRate = 0.0f;
            std::map<juce::String, float> at48k;   // Messung bei 48 kHz, andere Raten sollen gleich klingen

            for (double sr : { 48000.0, 44100.0, 96000.0, 192000.0 })
            {
                for (const auto& c : cases)
                {
                    auto procOwner = std::make_unique<EQAudioProcessor>();
                    auto& proc = *procOwner;
                    setParam (proc, paramId (lowCutSlot, "on"), 0.0f);
                    setParam (proc, paramId (highCutSlot, "on"), 0.0f);

                    if (c.slot != lowCutSlot)
                    {
                        setParam (proc, paramId (c.slot, "used"), 1.0f);
                        setParam (proc, paramId (c.slot, "on"), 1.0f);
                        setParam (proc, paramId (c.slot, "type"), (float) c.type);
                        setParam (proc, paramId (c.slot, "gain"), c.gain);
                    }
                    else
                    {
                        setParam (proc, paramId (c.slot, "on"), 1.0f);
                    }

                    setParam (proc, paramId (c.slot, "freq"), c.freq);
                    setParam (proc, paramId (c.slot, "q"), c.q);
                    setParam (proc, paramId (c.slot, "slope"), (float) c.slope);

                    BandStages stages;
                    computeBandStages (proc.getBandSettings (0, c.slot), sr, stages);

                    juce::String line = juce::String ("  ") + c.name + " @ " + juce::String (sr / 1000.0, 1) + " kHz:";

                    for (float ratio : { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f })
                    {
                        const float f = c.freq * ratio;

                        if (f < 10.0f)
                            continue;

                        const float measured = measureGainDb (proc, f, 0.25f, sr, 512);
                        const float curve = (float) juce::Decibels::gainToDecibels (stages.getMagnitudeForFrequency (f, sr), -200.0);
                        line << " " << juce::String (f, 0) << " Hz " << juce::String (measured, 1) << "/" << juce::String (curve, 1);

                        // Bis -60 dB muss die Messung zur Kurve passen (darunter stoert die Messung selbst)
                        if (curve > -60.0f)
                            worst = juce::jmax (worst, std::abs (measured - curve));
                        else
                            expectLessThan (measured, -90.0f);   // mit float-Zustand bei 192 kHz nur ca. -52 dB

                        const auto key = juce::String (c.name) + juce::String (ratio);

                        if (juce::exactlyEqual (sr, 48000.0))
                            at48k[key] = measured;
                        else if (measured > -60.0f)
                            worstRate = juce::jmax (worstRate, std::abs (measured - at48k[key]));
                    }

                    std::cout << line << std::endl;
                }
            }

            std::cout << "  groesste Abweichung Messung/Kurve: " << worst << " dB, zwischen Sampleraten: " << worstRate << " dB" << std::endl;
            expectLessThan (worst, 0.2f);
            expectLessThan (worstRate, 0.3f);
        }

        beginTest ("Spectral-Modus im Bass: lauter Ton wird (fast) um die volle Range geregelt");
        {
            // Vorher regelte Spectral einen Ton nur teilweise (40 Hz: ca. -6 dB, 1 kHz: ca. -9 dB
            // statt -12 dB), weil sich ein Ton im Spektrum auf mehrere Bins verteilt.
            for (float f : { 40.0f, 60.0f, 1000.0f })
            {
                auto procOwner = std::make_unique<EQAudioProcessor>();
                auto& proc = *procOwner;
                setParam (proc, paramId (lowCutSlot, "on"), 0.0f);
                setupDynamicBand (proc, true);
                setParam (proc, paramId (3, "freq"), f);

                const double sr = 48000.0;
                std::vector<float> in ((size_t) (sr * 3));

                for (size_t i = 0; i < in.size(); ++i)
                    in[i] = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * f * (double) i / sr);

                const auto out = runSignal (proc, in, sr, 512);
                const std::vector<float> delayed (out.begin() + proc.getLatencySamples(), out.end());
                const double change = toneLevelDb (delayed, (size_t) sr * 2, 32768, f, sr)
                                    - toneLevelDb (in, (size_t) sr * 2, 32768, f, sr);

                std::cout << "  Spectral " << f << " Hz: " << change << " dB (Range -12 dB)" << std::endl;
                expectLessThan (change, f < 100.0f ? -9.0 : -11.0);
            }
        }
    }
};

static ParaEQTests paraEQTests;

//==============================================================================
// Klang-Qualitaet (v0.15): Filterentwurf gegen das analoge Vorbild, Stabilitaet, Glaettung und
// Ueberblenden. Die Grenzwerte beruhen auf Messungen (mit etwas Reserve).
namespace
{
    // Logarithmisches Raster von fMin bis fMax
    std::vector<double> logGrid (double fMin, double fMax, int points)
    {
        std::vector<double> f;

        for (int i = 0; i < points; ++i)
            f.push_back (fMin * std::pow (fMax / fMin, (double) i / (double) (points - 1)));

        return f;
    }

    double toDb (double magnitude) { return 20.0 * std::log10 (juce::jmax (1.0e-12, magnitude)); }

    // Analoges Vorbild eines Bands in dB (dasselbe, was ein analoges Geraet bzw. ein EQ mit
    // Oversampling an dieser Stelle zeigt)
    double analogDb (const BandSettings& s, double f)
    {
        const int order = slopeOrders[(size_t) s.slopeIndex];

        switch (s.type)
        {
            case typePeak:      return toDb (FilterDesign::analogPeakMagnitude (f, s.freq, s.q, s.gain));
            case typeLowShelf:  return toDb (FilterDesign::analogShelfMagnitude (f, s.freq, s.gain, order, s.q, false));
            case typeHighShelf: return toDb (FilterDesign::analogShelfMagnitude (f, s.freq, s.gain, order, s.q, true));
            default:            return toDb (FilterDesign::analogCutMagnitude (f, s.freq, order, s.q / flatCutQ, s.type == typeLowCut));
        }
    }

    BandSettings makeBand (int type, double freq, double gain, double q, int slope = 1)
    {
        BandSettings s;
        s.type = type;
        s.freq = (float) freq;
        s.gain = (float) gain;
        s.q = (float) q;
        s.slopeIndex = slope;
        return s;
    }

    // Alle Pole innerhalb des Einheitskreises (Stabilitaetsdreieck eines Biquads) und endliche Werte
    bool isStable (const BandStages& st)
    {
        for (int i = 0; i < st.numStages; ++i)
        {
            const auto& c = st.stages[(size_t) i];

            if (! std::isfinite (c.b0) || ! std::isfinite (c.b1) || ! std::isfinite (c.b2)
                || ! std::isfinite (c.a1) || ! std::isfinite (c.a2))
                return false;

            if (! (std::abs (c.a2) < 1.0 && std::abs (c.a1) < 1.0 + c.a2))
                return false;
        }

        return true;
    }

    // Sinus durch den Prozessor; vor bestimmten Bloecken wird events[block] ausgefuehrt
    // (Parameter aendern wie in der DAW waehrend des Abspielens). Liefert Kanal 0.
    std::vector<float> runSineWithEvents (EQAudioProcessor& proc, double freqHz, double seconds, float amplitude,
                                          const std::map<int, std::function<void()>>& events,
                                          double sampleRate = 48000.0, int blockSize = 256,
                                          TestPlayHead* playHead = nullptr)
    {
        const int numChannels = proc.getTotalNumOutputChannels();
        proc.setPlayHead (playHead);
        proc.setRateAndBufferSizeDetails (sampleRate, blockSize);
        proc.prepareToPlay (sampleRate, blockSize);

        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        juce::MidiBuffer midi;
        const int total = (int) (sampleRate * seconds);
        std::vector<float> out;
        out.reserve ((size_t) total);
        int block = 0;

        for (int start = 0; start < total; start += blockSize, ++block)
        {
            if (auto it = events.find (block); it != events.end())
                it->second();

            const int n = juce::jmin (blockSize, total - start);
            buffer.setSize (numChannels, n, false, false, true);

            for (int i = 0; i < n; ++i)
            {
                const float x = amplitude * (float) std::sin (juce::MathConstants<double>::twoPi * freqHz * (double) (start + i) / sampleRate);

                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.setSample (ch, i, x);
            }

            proc.processBlock (buffer, midi);

            if (playHead != nullptr && playHead->playing)
                playHead->ppq += (double) n / sampleRate * playHead->bpm / 60.0;

            for (int i = 0; i < n; ++i)
                out.push_back (buffer.getSample (0, i));
        }

        proc.setPlayHead (nullptr);
        return out;
    }

    // "Knacken": Anteil oberhalb von 2,5 kHz (Hochpass 16. Ordnung), wenn ein tiefer Sinus durch den
    // EQ laeuft. Ein EQ, der sich nicht veraendert, erzeugt dort nichts, alles ist Stoerung durch
    // Spruenge. Liefert den groessten Wert im Bereich [from, to) in dB relativ zu reference.
    double clickLevelDb (const std::vector<float>& y, size_t from, size_t to, double reference, double sampleRate = 48000.0)
    {
        BandStages hp;
        FilterDesign::addCut (hp, sampleRate, 2500.0, 16, 1.0, true);
        std::array<Biquad, maxStages> filters {};
        double peak = 0.0;

        for (size_t n = 0; n < juce::jmin (to, y.size()); ++n)
        {
            float v = y[n];

            for (int s = 0; s < hp.numStages; ++s)
                v = filters[(size_t) s].process (v, hp.stages[(size_t) s]);

            if (n >= from)
                peak = juce::jmax (peak, (double) std::abs (v));
        }

        return toDb (peak / reference);
    }

    // Groesster Unterschied zweier Signale im Bereich [from, to)
    double maxDifference (const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to)
    {
        double d = 0.0;

        for (size_t n = from; n < juce::jmin (to, juce::jmin (a.size(), b.size())); ++n)
            d = juce::jmax (d, (double) std::abs (a[n] - b[n]));

        return d;
    }

    // Band als Peak/Shelf/Cut einrichten
    void setupBand (EQAudioProcessor& proc, int band, int type, float freq, float gain, float q, int slope = 1)
    {
        setParam (proc, paramId (band, "used"), 1.0f);
        setParam (proc, paramId (band, "on"), 1.0f);
        setParam (proc, paramId (band, "type"), (float) type);
        setParam (proc, paramId (band, "freq"), freq);
        setParam (proc, paramId (band, "gain"), gain);
        setParam (proc, paramId (band, "q"), q);
        setParam (proc, paramId (band, "slope"), (float) slope);
    }

    // Prozessor ohne Low/High Cut (die anderen Standard-Baender stehen auf 0 dB)
    std::unique_ptr<EQAudioProcessor> makeNeutralProcessor()
    {
        auto proc = std::make_unique<EQAudioProcessor>();
        setParam (*proc, paramId (lowCutSlot, "on"), 0.0f);
        setParam (*proc, paramId (highCutSlot, "on"), 0.0f);
        return proc;
    }

    struct ChangeClick { double smooth = 0.0, jump = 0.0, before = 0.0; };

    // Aenderung waehrend des Abspielens (100-Hz-Sinus, -6 dBFS): einmal normal (gleitet bzw. wird
    // uebergeblendet) und einmal zusammen mit dem Start der Wiedergabe, wo das Plugin absichtlich
    // sofort umschaltet (= harter Sprung als Vergleich). Liefert das Knacken der ersten 100 ms nach
    // der Aenderung und davor (Grundrauschen der Messung).
    ChangeClick measureChangeClick (const std::function<void (EQAudioProcessor&)>& setup,
                                    const std::function<void (EQAudioProcessor&)>& change, int blockSize = 256)
    {
        constexpr double sr = 48000.0;
        const int eventBlock = 17408 / blockSize;   // 100-Hz-Sinus fast im Scheitel
        const size_t eventSample = (size_t) eventBlock * (size_t) blockSize;
        constexpr float amplitude = 0.5f;
        const size_t window = (size_t) (0.1 * sr);
        ChangeClick result;

        for (int variant = 0; variant < 2; ++variant)
        {
            auto procOwner = makeNeutralProcessor();
            auto& proc = *procOwner;
            setup (proc);

            TestPlayHead host;
            host.playing = false;
            std::map<int, std::function<void()>> events;
            events[eventBlock] = [&]
            {
                change (proc);

                if (variant == 1)
                    host.playing = true;
            };

            const auto y = runSineWithEvents (proc, 100.0, 0.6, amplitude, events, sr, blockSize, &host);
            const double level = clickLevelDb (y, eventSample, eventSample + window, amplitude, sr);

            if (variant == 0)
            {
                result.smooth = level;
                result.before = clickLevelDb (y, eventSample - window, eventSample, amplitude, sr);
            }
            else
            {
                result.jump = level;
            }
        }

        return result;
    }
}

class ParaEQSoundTests : public juce::UnitTest
{
public:
    ParaEQSoundTests() : juce::UnitTest ("ParaEQ Klang", "ParaEQ") {}

    void runTest() override
    {
        beginTest ("Filterentwurf: Peak folgt dem analogen Vorbild bis in die Hoehen (kein Cramping)");
        {
            for (double sr : { 44100.0, 48000.0, 96000.0 })
            {
                double worstCenter = 0.0, worstMid = 0.0, worstAll = 0.0, worstTop = 0.0;
                juce::String worstCase;

                for (double f0 : { 20.0, 30.0, 100.0, 1000.0, 3000.0, 6000.0, 10000.0, 14000.0, 18000.0, 20000.0 })
                    for (double gain : { -18.0, -6.0, 3.0, 12.0, 18.0, 36.0 })   // 36 dB: Gain + Dynamik
                        for (double q : { 0.1, 0.3, 0.71, 1.0, 2.0, 5.0, 10.0 })
                        {
                            const auto s = makeBand (typePeak, f0, gain, q);
                            BandStages st;
                            computeBandStages (s, sr, st);

                            if (f0 <= 0.25 * sr)
                                worstCenter = juce::jmax (worstCenter, std::abs (toDb (st.getMagnitudeForFrequency (f0, sr)) - gain));

                            for (double f : logGrid (20.0, juce::jmin (20000.0, 0.45 * sr), 300))
                            {
                                const double d = std::abs (toDb (st.getMagnitudeForFrequency (f, sr)) - analogDb (s, f));

                                if (f0 > 0.42 * sr)
                                {
                                    worstTop = juce::jmax (worstTop, d);
                                    continue;
                                }

                                if (f <= 0.25 * sr && f0 <= 0.25 * sr)
                                    worstMid = juce::jmax (worstMid, d);

                                if (d > worstAll)
                                {
                                    worstAll = d;
                                    worstCase = juce::String (f0) + " Hz " + juce::String (gain) + " dB Q " + juce::String (q)
                                              + " bei " + juce::String (f, 0) + " Hz";
                                }
                            }
                        }

                std::cout << "  Peak @ " << sr << ": Gain bei f0 " << worstCenter << " dB, bis fs/4 " << worstMid
                          << " dB, bis 0.42 fs " << worstAll << " dB (" << worstCase << "), ganz oben " << worstTop << " dB" << std::endl;
                expectLessThan (worstCenter, 0.001);   // Gain bei der Mittenfrequenz exakt
                expectLessThan (worstMid, 0.6);        // gemessen 0.43 dB (48 kHz)
                expectLessThan (worstAll, 3.5);        // gemessen 2.97 dB (14 kHz Q 1 bei 19.8 kHz, 44.1 kHz)
                expectLessThan (worstTop, 4.0);        // Mitte ueber 0.42 fs (20 kHz bei 44.1 kHz): 3.15 dB
            }
        }

        beginTest ("Filterentwurf: Shelves jeder Steilheit folgen dem analogen Vorbild, halber Gain bei der Eckfrequenz");
        {
            for (double sr : { 44100.0, 48000.0, 96000.0 })
            {
                // typisch: Gain bis +-18 dB, Q bis 2. Extrem: mit Dynamik bis +-36 dB, Q bis 10
                double worstHalf = 0.0, worstMid = 0.0, worstAll = 0.0, worstTop = 0.0;
                double worstHalfX = 0.0, worstMidX = 0.0, worstAllX = 0.0;
                juce::String worstCase, worstCaseX;

                for (int type : { (int) typeLowShelf, (int) typeHighShelf })
                    for (int slope = 0; slope < numSlopes; ++slope)
                        for (double f0 : { 20.0, 30.0, 200.0, 1000.0, 5000.0, 10000.0, 15000.0, 20000.0 })
                            for (double gain : { -36.0, -24.0, -12.0, 6.0, 18.0, 36.0 })
                                for (double q : { 0.1, 0.5, 0.71, 1.5, 4.0, 10.0 })
                                {
                                    const auto s = makeBand (type, f0, gain, q, slope);
                                    BandStages st;
                                    computeBandStages (s, sr, st);
                                    const int order = slopeOrders[(size_t) slope];
                                    const bool typical = std::abs (gain) <= 18.0 && q <= 2.0;
                                    auto& half = typical ? worstHalf : worstHalfX;
                                    auto& midDev = typical ? worstMid : worstMidX;
                                    auto& allDev = typical ? worstAll : worstAllX;
                                    auto& where = typical ? worstCase : worstCaseX;

                                    if (f0 <= 0.25 * sr)
                                        half = juce::jmax (half, std::abs (toDb (st.getMagnitudeForFrequency (f0, sr)) - 0.5 * gain));

                                    for (double f : logGrid (20.0, juce::jmin (20000.0, 0.45 * sr), 300))
                                    {
                                        const double d = std::abs (toDb (st.getMagnitudeForFrequency (f, sr)) - analogDb (s, f));

                                        if (f0 > 0.36 * sr)
                                        {
                                            worstTop = juce::jmax (worstTop, d);
                                            continue;
                                        }

                                        if (f <= 0.25 * sr && f0 <= 0.25 * sr)
                                            midDev = juce::jmax (midDev, d);

                                        if (d > allDev)
                                        {
                                            allDev = d;
                                            where = juce::String (type == typeHighShelf ? "HS " : "LS ") + juce::String (order) + ". Ord. "
                                                  + juce::String (f0) + " Hz " + juce::String (gain) + " dB Q " + juce::String (q)
                                                  + " bei " + juce::String (f, 0) + " Hz";
                                        }
                                    }
                                }

                std::cout << "  Shelves @ " << sr << " typisch: halber Gain bei f0 " << worstHalf << " dB, bis fs/4 " << worstMid
                          << " dB, bis 0.36 fs " << worstAll << " dB (" << worstCase << ")" << std::endl
                          << "  Shelves @ " << sr << " extrem: halber Gain bei f0 " << worstHalfX << " dB, bis fs/4 " << worstMidX
                          << " dB, bis 0.36 fs " << worstAllX << " dB (" << worstCaseX << "), ganz oben (alle) " << worstTop << " dB" << std::endl;
                // gemessen (44.1 kHz): typisch 0.33 / 0.35 / 0.80 dB, extrem 0.77 / 1.07 (48 kHz) / 9.7 dB
                // (extrem nahe Nyquist: z. B. -36 dB Q 4 bei 15 kHz, dort bei 19.8 kHz -27 statt -36 dB)
                expectLessThan (worstHalf, 0.5);
                expectLessThan (worstMid, 0.5);
                expectLessThan (worstAll, 1.0);
                expectLessThan (worstHalfX, 1.0);
                expectLessThan (worstMidX, 1.5);
                expectLessThan (worstAllX, 12.0);
            }

            // Steilheit: Je hoeher die Ordnung, desto schmaler der Uebergang (10 % .. 90 % des Gains)
            for (int type : { (int) typeLowShelf, (int) typeHighShelf })
                for (double gain : { -12.0, 12.0 })
                {
                    double previous = 100.0;
                    juce::String line = juce::String ("  Uebergang ") + (type == typeHighShelf ? "HS" : "LS") + " " + juce::String (gain) + " dB (Oktaven):";

                    for (int slope = 0; slope < numSlopes; ++slope)
                    {
                        const auto s = makeBand (type, 1000.0, gain, flatCutQ, slope);
                        BandStages st;
                        computeBandStages (s, 48000.0, st);

                        double lo = 0.0, hi = 0.0;
                        bool haveLo = false, haveHi = false;

                        for (double oct = -6.0; oct <= 6.0; oct += 0.001)
                        {
                            const double share = toDb (st.getMagnitudeForFrequency (1000.0 * std::pow (2.0, oct), 48000.0)) / gain;
                            const double rising = type == typeHighShelf ? share : 1.0 - share;   // 0 -> 1 von links nach rechts

                            if (! haveLo && rising >= 0.1) { lo = oct; haveLo = true; }
                            if (! haveHi && rising >= 0.9) { hi = oct; haveHi = true; }
                        }

                        const double width = hi - lo;
                        line << " " << juce::String (width, 2);
                        expect (haveLo && haveHi && width < previous, "Uebergang wird nicht schmaler bei Ordnung " + juce::String (slopeOrders[(size_t) slope]));
                        previous = width;
                    }

                    std::cout << line << std::endl;
                }
        }

        beginTest ("Filterentwurf: Low/High Cut = Butterworth (-3 dB bei der Grenzfrequenz, 6 dB/Okt pro Ordnung), Resonanz wie angezeigt");
        {
            for (double sr : { 44100.0, 48000.0, 96000.0 })
            {
                double worstCorner = 0.0, worstCornerTop = 0.0, worstOvershoot = -100.0, worstOvershootTop = -100.0;
                double worstSlope = 0.0, worstPass = 0.0, worstPassMid = 0.0, worstDeep = 0.0, worstReso = 0.0;
                juce::String overshootCase;

                for (int type : { (int) typeLowCut, (int) typeHighCut })
                    for (int slope = 0; slope < numSlopes; ++slope)
                        for (double f0 : { 20.0, 30.0, 100.0, 1000.0, 5000.0, 10000.0, 15000.0, 20000.0 })
                        {
                            const auto s = makeBand (type, f0, 0.0, flatCutQ, slope);
                            BandStages st;
                            computeBandStages (s, sr, st);
                            const int order = slopeOrders[(size_t) slope];
                            const bool mid = f0 <= 0.25 * sr;
                            const double corner = std::abs (toDb (st.getMagnitudeForFrequency (f0, sr)) + 3.0103);

                            if (f0 <= 0.45 * sr)
                                (mid ? worstCorner : worstCornerTop) = juce::jmax (mid ? worstCorner : worstCornerTop, corner);

                            for (double f : logGrid (20.0, juce::jmin (20000.0, 0.45 * sr), 300))
                            {
                                const double db = toDb (st.getMagnitudeForFrequency (f, sr));
                                const double analog = analogDb (s, f);

                                if (mid && db > worstOvershoot)
                                {
                                    worstOvershoot = db;
                                    overshootCase = juce::String (type == typeLowCut ? "LC " : "HC ") + juce::String (order) + ". Ord. "
                                                  + juce::String (f0) + " Hz bei " + juce::String (f, 0) + " Hz";
                                }

                                if (! mid)
                                    worstOvershootTop = juce::jmax (worstOvershootTop, db);

                                // Durchlass und Uebergang (bis -20 dB) bis 0.42 fs bzw. fs/4, bis -60 dB fuer f0 bis fs/4
                                if (analog > -20.0 && f0 <= 0.42 * sr)
                                    worstPass = juce::jmax (worstPass, std::abs (db - analog));

                                if (analog > -20.0 && mid)
                                    worstPassMid = juce::jmax (worstPassMid, std::abs (db - analog));

                                if (analog > -60.0 && mid)
                                    worstDeep = juce::jmax (worstDeep, std::abs (db - analog));
                            }

                            // Steilheit weit im Sperrbereich (eine Oktave zwischen 4 und 5 Oktaven Abstand)
                            const double a = type == typeLowCut ? f0 / 16.0 : f0 * 16.0;
                            const double b = type == typeLowCut ? f0 / 32.0 : f0 * 32.0;

                            if (b >= 10.0 && b <= 0.25 * sr && a <= 0.25 * sr)
                            {
                                const double da = toDb (st.getMagnitudeForFrequency (a, sr));
                                const double dbb = toDb (st.getMagnitudeForFrequency (b, sr));

                                if (dbb > -200.0)
                                    worstSlope = juce::jmax (worstSlope, std::abs ((da - dbb) - 6.0206 * order));
                            }

                            // Resonanz (Q ueber 0.71): Spitze wie in der Oberflaeche angezeigt (resonancePeakDb)
                            // (6 dB/Okt = 1. Ordnung kann physikalisch keine Resonanz haben)
                            if (f0 >= 100.0 && f0 <= 5000.0 && order >= 2)
                                for (double q : { 1.0, 2.0, 5.0, 10.0 })
                                {
                                    const auto r = makeBand (type, f0, 0.0, q, slope);
                                    BandStages rs;
                                    computeBandStages (r, sr, rs);
                                    double peak = -100.0;

                                    for (double f : logGrid (f0 / 4.0, f0 * 4.0, 2000))
                                        peak = juce::jmax (peak, toDb (rs.getMagnitudeForFrequency (f, sr)));

                                    worstReso = juce::jmax (worstReso, std::abs (peak - resonancePeakDb ((float) q)));
                                }
                        }

                std::cout << "  Cuts @ " << sr << ": -3 dB bei f0 " << worstCorner << " dB (ganz oben " << worstCornerTop
                          << "), Ueberhoehung " << worstOvershoot << " dB (" << overshootCase << ", ganz oben " << worstOvershootTop << "), Steilheit "
                          << worstSlope << " dB, Abweichung analog bis -20 dB " << worstPassMid << " dB (bis 0.42 fs " << worstPass
                          << "), bis -60 dB " << worstDeep << " dB, Resonanz vs. resonancePeakDb " << worstReso << " dB" << std::endl;
                // gemessen (44.1 kHz): 0.069 (0.39) / 0.33 dB (LC 10 kHz bei 19.8 kHz) / 0.044 / 1.44 (3.9) / 5.8 / 0.12 dB
                expectLessThan (worstCorner, 0.1);
                expectLessThan (worstCornerTop, 0.5);
                expectLessThan (worstOvershoot, 0.5);
                expectLessThan (worstOvershootTop, 0.1);
                expectLessThan (worstSlope, 0.1);
                expectLessThan (worstPassMid, 2.0);
                expectLessThan (worstPass, 4.5);
                expectLessThan (worstDeep, 7.0);
                expectLessThan (worstReso, 0.2);
            }
        }

        beginTest ("Filterentwurf: stabil bei allen Einstellungen (alle Typen, Steilheiten, extreme Werte, 22 bis 192 kHz)");
        {
            int cases = 0, unstable = 0;
            juce::String firstUnstable;

            for (double sr : { 22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
                for (int type = 0; type < numTypes; ++type)
                    for (int slope = 0; slope < numSlopes; ++slope)
                    {
                        if (type == typePeak && slope > 0)
                            continue;   // Peak hat keine Steilheit

                        for (double f0 : logGrid (20.0, 20000.0, 41))
                            for (double gain : { -54.0, -36.0, -18.0, -3.0, -0.1, 0.0, 0.1, 3.0, 18.0, 36.0, 54.0 })
                                for (double q : { 0.1, 0.2, 0.5, 0.71, 1.0, 2.0, 5.0, 10.0 })
                                {
                                    if (isCutType (type) && ! juce::exactlyEqual (gain, 0.0))
                                        continue;

                                    BandStages st;
                                    computeBandStages (makeBand (type, f0, gain, q, slope), sr, st);
                                    ++cases;

                                    if (! isStable (st))
                                    {
                                        if (unstable++ == 0)
                                            firstUnstable = juce::String (type) + "/" + juce::String (slope) + " " + juce::String (f0) + " Hz "
                                                          + juce::String (gain) + " dB Q " + juce::String (q) + " @ " + juce::String (sr);
                                    }
                                }
                    }

            std::cout << "  " << cases << " Einstellungen, instabil: " << unstable << " " << firstUnstable << std::endl;
            expectEquals (unstable, 0);
        }

        beginTest ("Null-Test: Grundeinstellung gibt das Signal bitgenau wieder");
        {
            auto procOwner = std::make_unique<EQAudioProcessor>();
            juce::Random rng (42);
            std::vector<float> in (48000);

            for (auto& v : in)
                v = 0.5f * (2.0f * rng.nextFloat() - 1.0f);

            const auto out = runSignal (*procOwner, in, 48000.0, 480);
            int different = 0;

            for (size_t i = 0; i < in.size(); ++i)
                different += juce::exactlyEqual (in[i], out[i]) ? 0 : 1;

            std::cout << "  abweichende Samples: " << different << ", groesste Abweichung " << maxDifference (in, out, 0, in.size()) << std::endl;
            expectEquals (different, 0);
        }

        beginTest ("Stereo: beide Kanaele gleich bearbeitet, kein Uebersprechen");
        {
            auto procOwner = makeNeutralProcessor();
            auto& proc = *procOwner;
            setupBand (proc, 3, typePeak, 1000.0f, 9.0f, 2.0f);
            setupBand (proc, 4, typeHighShelf, 6000.0f, -6.0f, 0.71f, 3);
            setParam (proc, paramId (lowCutSlot, "on"), 1.0f);

            constexpr int blockSize = 480;
            proc.setRateAndBufferSizeDetails (48000.0, blockSize);
            proc.prepareToPlay (48000.0, blockSize);
            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            juce::Random rng (7);
            double worstLR = 0.0, worstCross = 0.0;

            for (int block = 0; block < 100; ++block)
            {
                // erste Haelfte: links = rechts, zweite Haelfte: rechts still
                for (int i = 0; i < blockSize; ++i)
                {
                    const float x = 0.5f * (2.0f * rng.nextFloat() - 1.0f);
                    buffer.setSample (0, i, x);
                    buffer.setSample (1, i, block < 50 ? x : 0.0f);
                }

                proc.processBlock (buffer, midi);

                for (int i = 0; i < blockSize; ++i)
                {
                    if (block < 50)
                        worstLR = juce::jmax (worstLR, (double) std::abs (buffer.getSample (0, i) - buffer.getSample (1, i)));
                    else if (block >= 60)   // Nachklang des rechten Kanals abwarten
                        worstCross = juce::jmax (worstCross, (double) std::abs (buffer.getSample (1, i)));
                }
            }

            std::cout << "  Unterschied links/rechts: " << worstLR << ", Uebersprechen: " << worstCross << std::endl;
            expectEquals (worstLR, 0.0);
            expectLessThan (worstCross, 1.0e-6);
        }

        beginTest ("Aenderungen waehrend des Abspielens knacken nicht (Werte gleiten, Aufbau wird uebergeblendet)");
        {
            struct Case
            {
                const char* name;
                std::function<void (EQAudioProcessor&)> setup, change;
                double limit = -70.0;   // hoechstens so laut (dB relativ zur Sinus-Amplitude)
            };

            const auto peak100 = [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 1.0f); };
            const auto spectral100 = [] (EQAudioProcessor& p)
            {
                setupBand (p, 3, typePeak, 100.0f, 12.0f, 1.0f);
                setParam (p, paramId (3, "range"), -6.0f);
                setParam (p, paramId (3, "thresh"), -20.0f);
                setParam (p, paramId (3, "spectral"), 1.0f);
            };

            const Case cases[] {
                { "Gain 0 -> +12 dB",            [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 0.0f, 1.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "gain"), 12.0f); } },
                { "Freq 100 -> 400 Hz (Q 4)",    [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 4.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "freq"), 400.0f); } },
                { "Q 0.5 -> 8",                  [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 0.5f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "q"), 8.0f); } },
                { "Band aus",                    peak100,
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "on"), 0.0f); } },
                { "Band an",                     [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 1.0f); setParam (p, paramId (3, "on"), 0.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "on"), 1.0f); } },
                { "Band entfernen",              peak100,
                                                 [] (EQAudioProcessor& p) { p.removeBand (0, 3); } },
                { "Typ Peak -> Low Shelf",       [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 200.0f, 12.0f, 1.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "type"), (float) typeLowShelf); } },
                { "Low Cut 12 -> 48 dB/Okt",     [] (EQAudioProcessor& p) { setParam (p, paramId (lowCutSlot, "on"), 1.0f);
                                                                            setParam (p, paramId (lowCutSlot, "freq"), 90.0f);
                                                                            setParam (p, paramId (lowCutSlot, "slope"), 1.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (lowCutSlot, "slope"), 5.0f); } },
                { "Low Cut an",                  [] (EQAudioProcessor& p) { setParam (p, paramId (lowCutSlot, "freq"), 150.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (lowCutSlot, "on"), 1.0f); } },
                { "Spectral an",                 [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 1.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "spectral"), 1.0f); } },
                { "Spectral aus",                spectral100,
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "spectral"), 0.0f); } },
                { "EQ mit Spectral aus",         spectral100,
                                                 [] (EQAudioProcessor& p) { setParam (p, stageOnId (0), 0.0f); } },
                { "EQ mit Spectral an",          [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 12.0f, 1.0f);
                                                                            setParam (p, paramId (3, "spectral"), 1.0f);
                                                                            setParam (p, stageOnId (0), 0.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, stageOnId (0), 1.0f); } },
                { "ganzer EQ aus (Bypass)",      peak100,
                                                 [] (EQAudioProcessor& p) { setParam (p, stageOnId (0), 0.0f); } },
                { "Node -> Range",               peak100,
                                                 [] (EQAudioProcessor& p) { p.setRangeMode (0, true); } },
                { "LFO auf Gain zuweisen",       [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 0.0f, 1.0f);
                                                                            setParam (p, lfoParamId (0, "rate"), 1.0f); },
                                                 [] (EQAudioProcessor& p) { p.assignLfo (0, 3, modGain, 0); } },
                { "anderen LFO waehlen",         [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 0.0f, 1.0f);
                                                                            setParam (p, lfoParamId (0, "rate"), 1.0f);
                                                                            setParam (p, lfoParamId (1, "rate"), 1.0f);
                                                                            setParam (p, lfoParamId (1, "phase"), 180.0f);
                                                                            p.assignLfo (0, 3, modGain, 0); },
                                                 [] (EQAudioProcessor& p) { p.assignLfo (0, 3, modGain, 1); },
                                                 -65.0 },   // Gain springt sonst um bis zu 36 dB (vorher -41 dB)
                { "Dynamik: Range 0 -> -12 dB",  [] (EQAudioProcessor& p) { setupBand (p, 3, typePeak, 100.0f, 0.0f, 1.0f);
                                                                            setParam (p, paramId (3, "thresh"), -40.0f); },
                                                 [] (EQAudioProcessor& p) { setParam (p, paramId (3, "range"), -12.0f); } },
                { "Output Gain 0 -> -12 dB",     [] (EQAudioProcessor&) {},
                                                 [] (EQAudioProcessor& p) { setParam (p, ParamIDs::outGain, -12.0f); } },
            };

            // Gemessen wird bei verschiedenen Puffergroessen des Hosts. Vorher (bis v0.14) sprangen alle
            // Aenderungen hart (wie "harter Sprung"), bei Werten zusaetzlich alle 16 Samples (Zippern).
            double worstSmooth = -200.0, loudestJump = -200.0;

            for (int blockSize : { 256, 32, 7, 1024 })
            {
                for (const auto& c : cases)
                {
                    const auto r = measureChangeClick (c.setup, c.change, blockSize);

                    if (blockSize == 256)
                        std::cout << "  " << c.name << ": Knacken " << r.smooth << " dB (harter Sprung " << r.jump << " dB, vorher " << r.before << " dB)" << std::endl;

                    expectLessThan (r.before, -90.0);
                    expect (r.smooth < c.limit, juce::String (c.name) + " (Puffer " + juce::String (blockSize) + "): " + juce::String (r.smooth) + " dB");
                    worstSmooth = juce::jmax (worstSmooth, r.smooth);
                    loudestJump = juce::jmax (loudestJump, r.jump);
                }
            }

            // Die Messung erkennt Knacken (harter Sprung ist deutlich hoerbar), gegleitet bleibt es weit darunter
            std::cout << "  lautestes Knacken (alle Puffergroessen): " << worstSmooth << " dB, lautester harter Sprung " << loudestJump << " dB" << std::endl;
            expectGreaterThan (loudestJump, -10.0);
        }

        beginTest ("LFO-Modulation zippert nicht (Koeffizienten gleiten pro Sample)");
        {
            struct Case { const char* name; int target; float rate, depth, gain, q; };
            const Case cases[] {
                { "Freq 5 Hz, Tiefe 10 %",  modFreq, 5.0f, 10.0f, 12.0f, 4.0f },
                { "Freq 20 Hz, Tiefe 10 %", modFreq, 20.0f, 10.0f, 12.0f, 4.0f },
                { "Freq 5 Hz, Tiefe 50 %",  modFreq, 5.0f, 50.0f, 12.0f, 4.0f },
                { "Gain 5 Hz, Tiefe 50 %",  modGain, 5.0f, 50.0f, 0.0f, 1.0f },
                { "Gain 20 Hz, Tiefe 50 %", modGain, 20.0f, 50.0f, 0.0f, 1.0f },
                { "Q 10 Hz, Tiefe 50 %",    modQ, 10.0f, 50.0f, 12.0f, 2.0f },
            };

            for (const auto& c : cases)
            {
                auto procOwner = makeNeutralProcessor();
                auto& proc = *procOwner;
                setupBand (proc, 3, typePeak, 150.0f, c.gain, c.q);
                setParam (proc, lfoParamId (0, "rate"), c.rate);
                proc.assignLfo (0, 3, c.target, 0);
                setParam (proc, modDepthId (0, 3, c.target), c.depth);

                // Vorher (Koeffizienten sprangen alle 16 Samples): -77 / -66 / -35 / -66 / -55 / -45 dB.
                // Auch bei kleinen, ungeraden Bloecken (FL Studio schickt wechselnde Blockgroessen).
                for (int blockSize : { 256, 7 })
                {
                    const auto y = runSineWithEvents (proc, 100.0, 0.6, 0.5f, {}, 48000.0, blockSize);
                    const double zipper = clickLevelDb (y, 4800, y.size(), 0.5);
                    std::cout << "  " << c.name << " (Puffer " << blockSize << "): " << zipper << " dB" << std::endl;
                    expectLessThan (zipper, -75.0);
                }
            }
        }

        beginTest ("Puffergroesse des Hosts aendert den Klang nicht (auch wechselnde, sehr kleine Bloecke)");
        {
            // Rauschen, einmal in 512er-Bloecken, einmal in zufaellig wechselnden Bloecken (1 .. 700)
            juce::Random rng (3);
            std::vector<float> in (48000);

            for (auto& v : in)
                v = 0.25f * (2.0f * rng.nextFloat() - 1.0f);

            auto runBlocks = [&in] (EQAudioProcessor& proc, bool variable)
            {
                proc.setRateAndBufferSizeDetails (48000.0, 700);
                proc.prepareToPlay (48000.0, 700);
                juce::AudioBuffer<float> buffer (2, 700);
                juce::MidiBuffer midi;
                juce::Random sizes (11);
                std::vector<float> out;

                for (size_t start = 0; start < in.size();)
                {
                    const int n = (int) juce::jmin ((size_t) (variable ? 1 + sizes.nextInt (700) : 512), in.size() - start);
                    buffer.setSize (2, n, false, false, true);

                    for (int ch = 0; ch < 2; ++ch)
                        buffer.copyFrom (ch, 0, in.data() + start, n);

                    proc.processBlock (buffer, midi);
                    out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + n);
                    start += (size_t) n;
                }

                return out;
            };

            // Neue Koeffizienten gibt es nur an einem durchlaufenden Raster von 16 Samples, dadurch
            // ist das Ergebnis unabhaengig davon, wie der Host die Bloecke teilt
            struct Case { const char* name; std::function<void (EQAudioProcessor&)> setup; double limit; };
            const Case cases[] {
                { "feste Einstellungen", [] (EQAudioProcessor& p)
                    {
                        setupBand (p, 3, typePeak, 1000.0f, 6.0f, 2.0f);
                        setupBand (p, 4, typeHighShelf, 8000.0f, -4.0f, 0.71f, 3);
                        setParam (p, paramId (lowCutSlot, "on"), 1.0f);
                    }, 0.0 },
                { "Dynamik", [] (EQAudioProcessor& p)
                    {
                        setupBand (p, 3, typePeak, 1000.0f, 0.0f, 1.0f);
                        setParam (p, paramId (3, "thresh"), -40.0f);
                        setParam (p, paramId (3, "range"), -9.0f);
                    }, 1.0e-6 },
                { "LFO auf Freq", [] (EQAudioProcessor& p)
                    {
                        setupBand (p, 3, typePeak, 1000.0f, 9.0f, 3.0f);
                        setParam (p, lfoParamId (0, "rate"), 4.0f);
                        p.assignLfo (0, 3, modFreq, 0);
                    }, 1.0e-6 },   // nur Rundung der LFO-Phase (vorher 0.01 = -28 dB)
            };

            for (const auto& c : cases)
            {
                auto fixedOwner = makeNeutralProcessor();
                auto variableOwner = makeNeutralProcessor();
                c.setup (*fixedOwner);
                c.setup (*variableOwner);
                const auto a = runBlocks (*fixedOwner, false);
                const auto b = runBlocks (*variableOwner, true);
                const double diff = maxDifference (a, b, 0, a.size());
                std::cout << "  " << c.name << ": groesster Unterschied " << diff << std::endl;
                expect (diff <= c.limit, juce::String (c.name) + ": " + juce::String (diff));
            }
        }

        beginTest ("Nach dem Gleiten exakt auf dem eingestellten Wert, beim Start der Wiedergabe sofort");
        {
            constexpr int eventBlock = 60, blockSize = 256;
            const size_t eventSample = (size_t) eventBlock * blockSize;
            auto setup = [] (EQAudioProcessor& p, float gain) { setupBand (p, 3, typePeak, 1000.0f, gain, 1.0f); };

            auto refOwner = makeNeutralProcessor();
            setup (*refOwner, 12.0f);
            const auto reference = runSineWithEvents (*refOwner, 1000.0, 0.6, 0.25f, {}, 48000.0, blockSize);

            std::vector<float> smooth, snapped;

            for (int variant = 0; variant < 2; ++variant)
            {
                auto procOwner = makeNeutralProcessor();
                auto& proc = *procOwner;
                setup (proc, 0.0f);
                TestPlayHead host;
                host.playing = false;
                std::map<int, std::function<void()>> events;
                events[eventBlock] = [&] { setParam (proc, paramId (3, "gain"), 12.0f); host.playing = variant == 1; };
                (variant == 0 ? smooth : snapped) = runSineWithEvents (proc, 1000.0, 0.6, 0.25f, events, 48000.0, blockSize, &host);
            }

            const double gliding = maxDifference (smooth, reference, eventSample, eventSample + 96);
            const double settled = maxDifference (smooth, reference, eventSample + 12000, smooth.size());
            const double snapAfter = maxDifference (snapped, reference, eventSample + 960, eventSample + 4800);
            std::cout << "  waehrend des Gleitens " << gliding << ", danach " << settled << ", nach Start der Wiedergabe " << snapAfter << std::endl;
            expectGreaterThan (gliding, 0.05);
            expectLessThan (settled, 1.0e-5);
            expectLessThan (snapAfter, 1.0e-5);
        }

        beginTest ("Nachklang (Tail) wird gemeldet: 1 s, mit Spectral zusaetzlich die Latenz");
        {
            auto procOwner = makeNeutralProcessor();
            auto& proc = *procOwner;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            expectWithinAbsoluteError (proc.getTailLengthSeconds(), 1.0, 1.0e-9);

            setupDynamicBand (proc, true);
            runSine (proc, 1000.0f, 0.05);
            const double expected = 1.0 + (double) proc.getLatencySamples() / 48000.0;
            std::cout << "  ohne Spectral 1 s, mit Spectral " << proc.getTailLengthSeconds() << " s (Latenz " << proc.getLatencySamples() << ")" << std::endl;
            expectGreaterThan (proc.getLatencySamples(), 0);
            expectWithinAbsoluteError (proc.getTailLengthSeconds(), expected, 1.0e-9);
        }

        beginTest ("Hohe Frequenzen: gemessene Filterwirkung = Kurve im Analyzer (44,1 kHz)");
        {
            struct Case { const char* name; int slot; int type; float freq; float gain; float q; int slope; };
            const Case cases[] {
                { "Peak 12 kHz +6 dB Q 2",       3,           typePeak,      12000.0f,   6.0f, 2.0f,  1 },
                { "Peak 16 kHz -9 dB Q 1",       3,           typePeak,      16000.0f,  -9.0f, 1.0f,  1 },
                { "High Shelf 8 kHz -12 dB 4.",  3,           typeHighShelf,  8000.0f, -12.0f, 0.71f, 3 },
                { "High Shelf 14 kHz +6 dB 2.",  3,           typeHighShelf, 14000.0f,   6.0f, 0.71f, 1 },
                { "High Cut 15 kHz 48 dB/Okt",   highCutSlot, typeHighCut,   15000.0f,   0.0f, 0.71f, 5 },
            };

            double worst = 0.0;

            for (const auto& c : cases)
            {
                auto procOwner = makeNeutralProcessor();
                auto& proc = *procOwner;

                if (c.slot == highCutSlot)
                {
                    setParam (proc, paramId (c.slot, "on"), 1.0f);
                    setParam (proc, paramId (c.slot, "freq"), c.freq);
                    setParam (proc, paramId (c.slot, "slope"), (float) c.slope);
                }
                else
                {
                    setupBand (proc, c.slot, c.type, c.freq, c.gain, c.q, c.slope);
                }

                BandStages stages;
                computeBandStages (proc.getBandSettings (0, c.slot), 44100.0, stages);
                juce::String line = juce::String ("  ") + c.name + ":";

                for (float f : { 0.5f * c.freq, 0.7071f * c.freq, c.freq, juce::jmin (1.4142f * c.freq, 19000.0f), 20000.0f })
                {
                    const float measured = measureGainDb (proc, f, 0.25f, 44100.0, 512);
                    const float curve = (float) toDb (stages.getMagnitudeForFrequency (f, 44100.0));
                    line << " " << juce::String (f, 0) << " Hz " << juce::String (measured, 2) << "/" << juce::String (curve, 2);

                    if (curve > -60.0f)
                        worst = juce::jmax (worst, (double) std::abs (measured - curve));
                }

                std::cout << line << std::endl;
            }

            std::cout << "  groesste Abweichung Messung/Kurve: " << worst << " dB" << std::endl;
            expectLessThan (worst, 0.1);
        }
    }
};

static ParaEQSoundTests paraEQSoundTests;

//==============================================================================
int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;   // JUCE starten (fuer Oberflaeche und Timer)

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);

    // Ohne Parameter laufen alle Tests. Mit Parameter nur die Gruppen, deren Name ihn enthaelt
    // (z. B. "ParaEQTests Klang"), zum schnellen Pruefen beim Entwickeln.
    if (argc > 1)
    {
        juce::Array<juce::UnitTest*> selected;

        for (auto* test : juce::UnitTest::getTestsInCategory ("ParaEQ"))
            if (test->getName().containsIgnoreCase (argv[1]))
                selected.add (test);

        runner.runTests (selected);
    }
    else
    {
        runner.runTestsInCategory ("ParaEQ");
    }

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "\nAlle Tests bestanden.\n"
                                : "\n" + std::to_string (failures) + " Test-Pruefung(en) fehlgeschlagen.\n");
    return failures == 0 ? 0 : 1;
}
