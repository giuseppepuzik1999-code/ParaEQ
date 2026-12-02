// Automatische Tests fuer ParaEQ (laufen in der CI-Pipeline bei jeder Aenderung).
// Sie benutzen den echten Plugin-Code, schicken Testsignale durch processBlock und
// pruefen, ob das Ergebnis stimmt. Start: ctest --test-dir build -C Release --output-on-failure

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "InstanceRegistry.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <iostream>

namespace
{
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
            EQAudioProcessor proc;
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("Peak-Band +6 dB bei 1 kHz hebt genau dort um 6 dB an");
        {
            EQAudioProcessor proc;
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
            EQAudioProcessor proc;
            setParam (proc, paramId (0, "on"), 1.0f);
            setParam (proc, paramId (0, "type"), (float) typeLowCut);
            setParam (proc, paramId (0, "freq"), 1000.0f);

            expectLessThan (measureGainDb (proc, 50.0f), -20.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 10000.0f), 0.0f, 0.5f);
        }

        beginTest ("Output Gain -6 dB");
        {
            EQAudioProcessor proc;
            setParam (proc, ParamIDs::outGain, -6.0f);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), -6.0f, 0.2f);
        }

        beginTest ("Dynamik: lautes Signal ueber dem Threshold wird abgesenkt");
        {
            EQAudioProcessor proc;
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

        beginTest ("Zufaellige Einstellungen mit Automation: keine NaN/Inf, Filter bleiben stabil");
        {
            juce::Random rng;

            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
            {
                for (int blockSize : { 1, 64, 441, 2048 })
                {
                    EQAudioProcessor proc;
                    rng.setSeed (1234);   // fester Startwert: immer gleiche "Zufalls"-Werte

                    for (auto* p : proc.getParameters())
                        p->setValueNotifyingHost (rng.nextFloat());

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
                                if (rng.nextInt (4) == 0)
                                    p->setValueNotifyingHost (rng.nextFloat());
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
            EQAudioProcessor proc;
            for (int b = 0; b < numBands; ++b)
                setParam (proc, paramId (b, "on"), 1.0f);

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
            EQAudioProcessor proc;
            juce::AudioProcessor::BusesLayout mono;
            mono.inputBuses.add (juce::AudioChannelSet::mono());
            mono.outputBuses.add (juce::AudioChannelSet::mono());

            expect (proc.setBusesLayout (mono));
            expectEquals (proc.getTotalNumOutputChannels(), 1);
            expectWithinAbsoluteError (measureGainDb (proc, 1000.0f), 0.0f, 0.2f);
        }

        beginTest ("Speichern und Laden (Projekt in der DAW) stellt alle Parameter wieder her");
        {
            EQAudioProcessor original;
            juce::Random rng (99);

            // Wert einmal "einrasten" lassen (Schalter kennen nur 0 und 1)
            for (auto* p : original.getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
                    rp->setValueNotifyingHost (rp->convertTo0to1 (rp->convertFrom0to1 (rng.nextFloat())));

            juce::MemoryBlock state;
            original.getStateInformation (state);

            EQAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());

            auto& a = original.getParameters();
            auto& b = restored.getParameters();
            expectEquals (a.size(), b.size());

            for (int i = 0; i < juce::jmin (a.size(), b.size()); ++i)
                expectWithinAbsoluteError (b[i]->getValue(), a[i]->getValue(), 1.0e-4f,
                                           "Parameter " + b[i]->getName (64));
        }

        beginTest ("Oberflaeche laesst sich oeffnen und schliessen");
        {
            EQAudioProcessor proc;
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
            EQAudioProcessor proc;
            proc.setRateAndBufferSizeDetails (48000.0, 512);
            proc.prepareToPlay (48000.0, 512);

            {
                std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditorIfNeeded());
                expect (editor->isResizable());
                expectEquals (editor->getWidth(), 1120);   // Grundgroesse beim ersten Oeffnen
                expectEquals (editor->getHeight(), 880);

                // Vergroessern wie mit dem Eckgriff: Seitenverhaeltnis bleibt erhalten
                editor->setBoundsConstrained ({ 0, 0, 1680, 1000 });
                expectEquals (editor->getWidth(), 1680);
                expectEquals (editor->getHeight(), 1320);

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

            EQAudioProcessor restored;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (restored.editorWidth.load(), 1400);

            // ... und das Fenster oeffnet wieder in dieser Groesse
            std::unique_ptr<juce::AudioProcessorEditor> editor (restored.createEditorIfNeeded());
            expectEquals (editor->getWidth(), 1400);
            expectEquals (editor->getHeight(), 1100);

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

            // Name: eigener Name > Spurname > "ParaEQ <Nummer>"
            expect (registry.getDisplayName (*a).startsWith ("ParaEQ "));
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

        beginTest ("Instanzen-Menue: anderes Plugin im Fenster bearbeiten, Vergleich, Loeschen");
        {
            EQAudioProcessor own;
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
                                && s->getSliderStyle() == juce::Slider::LinearVertical)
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
                expectWithinAbsoluteError (other->getBandSettings (0).gain, 5.0f, 0.01f);
                expectWithinAbsoluteError (own.getBandSettings (0).gain, 0.0f, 0.01f);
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
    }
};

static ParaEQTests paraEQTests;

//==============================================================================
int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;   // JUCE starten (fuer Oberflaeche und Timer)

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTestsInCategory ("ParaEQ");

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "\nAlle Tests bestanden.\n"
                                : "\n" + std::to_string (failures) + " Test-Pruefung(en) fehlgeschlagen.\n");
    return failures == 0 ? 0 : 1;
}
