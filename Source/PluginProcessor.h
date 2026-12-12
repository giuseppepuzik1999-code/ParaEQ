#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "SpectrumTap.h"
#include "SidechainBus.h"
#include "FilterDesign.h"
#include <algorithm>
#include <complex>
#include <array>
#include <optional>
#include <vector>

// Frei hinzufuegbare Baender (Peak/Shelf). Fuer die Host-Automation gibt es immer alle
// maxBands Parametersaetze, ob ein Band benutzt wird, steuert der Parameter b<n>_used.
constexpr int maxBands = 16;
constexpr int defaultNumBands = 3;     // so viele Baender sind beim Einfuegen des Plugins da

// Low Cut und High Cut sind feste, eigene Filter. Intern werden sie wie zwei zusaetzliche
// Baender ("Slots") hinter den normalen Baendern behandelt.
constexpr int lowCutSlot  = maxBands;
constexpr int highCutSlot = maxBands + 1;
constexpr int numSlots    = maxBands + 2;

inline bool isCutSlot (int slot) { return slot == lowCutSlot || slot == highCutSlot; }

// Mehrere EQs in Reihe ("EQ 1" -> "EQ 2" -> ...) innerhalb einer Plugin-Instanz.
// Jeder EQ hat einen kompletten eigenen Parametersatz (Baender + Low/High Cut). Fuer die
// Host-Automation gibt es immer alle maxEqStages Saetze, wie viele davon benutzt werden,
// steuert der Parameter eq_count. Die EQs sind immer lueckenlos 0 .. eq_count-1.
constexpr int maxEqStages = 4;

using SidechainBus = SidechainBusT<maxEqStages, maxBands>;

// Kurzname fuer Anzeige: "1" ... "16", "LC", "HC"
inline juce::String slotLabel (int slot)
{
    if (slot == lowCutSlot)  return "LC";
    if (slot == highCutSlot) return "HC";
    return juce::String (slot + 1);
}

namespace ParamIDs
{
    inline constexpr const char* outGain   = "out_gain";
    inline constexpr const char* rtaPre    = "rta_pre";      // Pre-EQ-Kurve im RTA sichtbar
    inline constexpr const char* rtaPost   = "rta_post";     // Post-EQ-Kurve im RTA sichtbar
    inline constexpr const char* viewLinear = "view_linear"; // Frequenzachse linear statt logarithmisch
    inline constexpr const char* eqCount   = "eq_count";     // Anzahl der EQs in Reihe (1..maxEqStages)
}

// Parameter-IDs der Baender: b1_used, b1_on, b1_type, b1_slope, b1_freq, b1_gain, b1_q,
// b1_thresh, b1_range, b1_attack, b1_release, b1_spectral, b2_used, ...
// Low Cut / High Cut: lc_on, lc_freq, lc_slope, lc_q bzw. hc_on, ...
// EQ 1 behaelt diese IDs (alte Projekte laden unveraendert), EQ 2..4 haben davor "e2_" usw.,
// also z. B. e2_b1_gain oder e3_lc_freq.
inline juce::String stagePrefix (int stage)
{
    return stage <= 0 ? juce::String() : "e" + juce::String (stage + 1) + "_";
}

inline juce::String paramPrefix (int stage, int slot)
{
    if (slot == lowCutSlot)  return stagePrefix (stage) + "lc_";
    if (slot == highCutSlot) return stagePrefix (stage) + "hc_";
    return stagePrefix (stage) + "b" + juce::String (slot + 1) + "_";
}

inline juce::String paramId (int stage, int slot, const juce::String& suffix)
{
    return paramPrefix (stage, slot) + suffix;
}

// Kurzform fuer EQ 1
inline juce::String paramPrefix (int slot)                            { return paramPrefix (0, slot); }
inline juce::String paramId (int slot, const juce::String& suffix)    { return paramId (0, slot, suffix); }

// EQ an/aus (Bypass eines ganzen EQs): eq1_on, eq2_on, ...
inline juce::String stageOnId (int stage)
{
    return "eq" + juce::String (stage + 1) + "_on";
}

// Modus eines EQs: eq1_mode, eq2_mode, ... (0 = Node, 1 = Range)
inline juce::String stageModeId (int stage)
{
    return "eq" + juce::String (stage + 1) + "_mode";
}

enum StageMode { modeNode = 0, modeRange = 1 };

inline juce::String stageName (int stage)
{
    return "EQ " + juce::String (stage + 1);
}

//==============================================================================
// Filtertypen und Flankensteilheit
enum BandType
{
    typePeak = 0,
    typeLowShelf,
    typeHighShelf,
    typeLowCut,     // = Hochpass
    typeHighCut,    // = Tiefpass
    numTypes
};

inline bool isCutType (int type)
{
    return type == typeLowCut || type == typeHighCut;
}

// Bei Cut-Filtern wirkt der Q-Regler als Resonanz: 0.71 = Butterworth, also ohne Ueberhoehung.
constexpr float flatCutQ = 0.71f;

// Ueberhoehung (in dB) eines Filters 2. Ordnung mit der Guete q, fuer die Anzeige der Resonanz.
// Die Butterworth-Kaskade in computeBandStages verhaelt sich bei allen Flankensteilheiten
// nahezu gleich, deshalb passt der Wert fuer jede Ordnung.
inline float resonancePeakDb (float q)
{
    const float q2 = q * q;

    if (q2 <= 0.5f)
        return 0.0f;

    return juce::Decibels::gainToDecibels (q2 / std::sqrt (q2 - 0.25f));
}

inline juce::StringArray bandTypeNames()
{
    return { "Peak", "Low Shelf", "High Shelf", "Low Cut (HP)", "High Cut (LP)" };
}

// Filterordnung -> 6 dB/Oktave pro Ordnung
constexpr int numSlopes = 8;   // maxStages (8 Biquads = 16. Ordnung) steht in FilterDesign.h
constexpr std::array<int, numSlopes> slopeOrders { 1, 2, 3, 4, 6, 8, 12, 16 };

inline juce::StringArray slopeNames()
{
    juce::StringArray names;
    for (int order : slopeOrders)
        names.add (juce::String (6 * order) + " dB/oct");
    return names;
}

//==============================================================================
// Dynamischer EQ: feste Zeitkonstanten und Kennlinie (bewusst ohne Lookahead -> keine Latenz)
namespace Dynamics
{
    // Attack/Release der Pegelerkennung sind pro Band einstellbar (Standardwerte)
    constexpr float defaultAttackMs  = 2.0f;    // schneller Anstieg
    constexpr float defaultReleaseMs = 80.0f;   // langsames Abklingen, damit tiefe Frequenzen nicht "flattern"
    constexpr float minAttackMs  = 0.1f,  maxAttackMs  = 100.0f;
    constexpr float minReleaseMs = 5.0f,  maxReleaseMs = 2000.0f;
    constexpr float dbPerDb    = 0.5f;     // pro dB ueber dem Threshold aendert sich der Gain um 0.5 dB (wie 2:1)
    constexpr int   blockSize  = 16;       // Gain-Update alle 16 Samples (0.33 ms bei 48 kHz)

    // Threshold reicht bis -80 dBFS, damit die grosse Range bei 2:1 auch erreichbar ist
    // (volle 36 dB brauchen 72 dB ueber dem Threshold)
    constexpr float minThreshDb = -80.0f;
    constexpr float maxThreshDb = 0.0f;
    constexpr float maxRangeDb  = 36.0f;   // Range: -36 dB (absenken) ... +36 dB (anheben)
    constexpr float rangeSkew   = 0.6f;    // feinere Aufloesung um 0 dB am Regler
}

//==============================================================================
// Glaettung gegen Knacken und "Zipper"-Geraeusche: Aendert sich ein Wert (Drehen am Regler,
// Automation, Preset), gleitet das Filter dorthin, statt zu springen. Was sich nicht gleitend
// aendern laesst (Band an/aus, Typ, Flankensteilheit, Spectral, Node/Range, ganzer EQ an/aus),
// wird kurz uebergeblendet: die alten Filter laufen weiter, bis die neuen ganz da sind.
namespace Smoothing
{
    constexpr double valueMs = 10.0;   // Zeitkonstante fuer Freq, Gain, Q, Threshold, Range und LFO-Tiefen
    constexpr double fadeMs  = 10.0;   // Dauer des Ueberblendens
}

//==============================================================================
// LFOs: periodische Modulation von Band-Parametern (Freq, Gain, Q, Threshold, Range).
// Es gibt numLfos LFOs pro Plugin-Instanz (fuer alle EQs gemeinsam). Jedes Band waehlt einen
// davon und stellt pro Ziel eine Tiefe ein. Die Modulation wird nur beim Rechnen addiert,
// die eingestellten Parameterwerte (und die Automation) bleiben unveraendert.
constexpr int numLfos = 4;

namespace LfoLimits
{
    constexpr float minRateHz = 0.02f, maxRateHz = 30.0f;
    constexpr float smoothingMs = 1.0f;   // gegen Knacken bei Spruengen (Rechteck, Sample & Hold)
}

enum LfoShape
{
    lfoSine = 0,
    lfoTriangle,
    lfoSawUp,
    lfoSawDown,
    lfoSquare,
    lfoSampleHold,
    lfoRandom,      // weicher Zufall (zwischen Zufallswerten interpoliert)
    numLfoShapes
};

inline juce::StringArray lfoShapeNames()
{
    return { "Sinus", "Dreieck", juce::String::fromUTF8 ("S\xc3\xa4ge auf"), juce::String::fromUTF8 ("S\xc3\xa4ge ab"),
             "Rechteck", "Sample & Hold", "Zufall weich" };
}

// Notenwerte fuer Tempo-Sync. amount = Viertelnoten bzw. Takte (bars = true).
// "." = punktiert, "T" = Triole
struct LfoDivision
{
    const char* name;
    double amount;
    bool bars;
};

constexpr int numLfoDivisions = 18;
constexpr int defaultLfoDivision = 9;   // 1/4

constexpr std::array<LfoDivision, numLfoDivisions> lfoDivisions { {
    { "8 Takte", 8.0, true }, { "4 Takte", 4.0, true }, { "2 Takte", 2.0, true }, { "1 Takt", 1.0, true },
    { "1/2.", 3.0, false }, { "1/2", 2.0, false }, { "1/2 T", 4.0 / 3.0, false },
    { "1/4.", 1.5, false }, { "1/4 T", 2.0 / 3.0, false }, { "1/4", 1.0, false },
    { "1/8.", 0.75, false }, { "1/8", 0.5, false }, { "1/8 T", 1.0 / 3.0, false },
    { "1/16.", 0.375, false }, { "1/16", 0.25, false }, { "1/16 T", 1.0 / 6.0, false },
    { "1/32", 0.125, false }, { "1/64", 0.0625, false } } };

inline juce::StringArray lfoDivisionNames()
{
    juce::StringArray names;
    for (const auto& d : lfoDivisions)
        names.add (d.name);
    return names;
}

// Parameter eines LFOs: lfo1_shape, lfo1_rate, lfo1_sync, lfo1_div, lfo1_phase, lfo2_...
inline juce::String lfoParamId (int lfo, const juce::String& suffix)
{
    return "lfo" + juce::String (lfo + 1) + "_" + suffix;
}

inline juce::String lfoName (int lfo)
{
    return "LFO " + juce::String (lfo + 1);
}

inline juce::Colour lfoColour (int lfo)
{
    static const juce::Colour colours[] { juce::Colour (0xff4fd8ff), juce::Colour (0xffff6fd8),
                                          juce::Colour (0xffb8ff5a), juce::Colour (0xffffb347) };
    return colours[juce::jlimit (0, numLfos - 1, lfo)];
}

//==============================================================================
// Makros: vier Drehregler (0..100 %) pro Instanz, die wie die LFOs per Drag & Drop auf Regler
// gelegt werden. Ein Makro verschiebt den Regler um Tiefe * Makrowert (Makro auf 0 = Grundwert,
// auf 100 % = Grundwert + Tiefe). Die Tiefe pro Regler stellt man im Rechtsklick-Menue ein.
// Intern sind LFOs und Makros "Modulationsquellen": 0..numLfos-1 = LFO, danach die Makros.
constexpr int numMacros = 4;
constexpr int numModSources = numLfos + numMacros;

inline bool isMacroSource (int source)    { return source >= numLfos && source < numModSources; }
inline int macroSource (int macro)        { return numLfos + macro; }

// Parameter eines Makros: macro1, macro2, ...
inline juce::String macroParamId (int macro)
{
    return "macro" + juce::String (macro + 1);
}

// Eigener Name eines Makros (vom Benutzer, leer = "Makro N"), gespeichert als Eigenschaft im Zustand
// Amount eines Makros (seit v0.17): macro1_amount, ... (-100..+100 %, Standard 100 %)
inline juce::String macroAmountParamId (int macro)
{
    return macroParamId (macro) + "_amount";
}

inline juce::Identifier macroNameProperty (int macro)
{
    return juce::Identifier ("macroName" + juce::String (macro + 1));
}

inline juce::String defaultMacroName (int macro)
{
    return "Makro " + juce::String (macro + 1);
}

inline juce::Colour macroColour (int macro)
{
    static const juce::Colour colours[] { juce::Colour (0xffffe14d), juce::Colour (0xff9d8cff),
                                          juce::Colour (0xff4dffc3), juce::Colour (0xffff7a6b) };
    return colours[juce::jlimit (0, numMacros - 1, macro)];
}

// Farbe und Kurzname einer Modulationsquelle (LFO oder Makro)
inline juce::Colour modSourceColour (int source)
{
    return isMacroSource (source) ? macroColour (source - numLfos) : lfoColour (source);
}

inline juce::String modSourceShortName (int source)
{
    return isMacroSource (source) ? "M" + juce::String (source - numLfos + 1) : juce::String (source + 1);
}

// Modulationsziele eines LFOs selbst (seit v0.17): Rate (im Sync-Modus der Notenwert), Amount und
// Phase lassen sich wie die Band-Regler per Drag & Drop von einem anderen LFO oder einem Makro
// bewegen. Ein LFO kann sich nicht selbst modulieren.
// Parameter-IDs: lfo1_mod_rate (Tiefe -100..+100 % des Reglerwegs), lfo1_mod_rate_src (Aus, LFO 1..4,
// Makro 1..4), ebenso _amount und _phase.
enum LfoModTarget
{
    lfoModRate = 0,
    lfoModAmount,
    lfoModPhase,
    numLfoModTargets
};

inline const char* lfoModTargetSuffix (int target)
{
    static const char* suffixes[] { "rate", "amount", "phase" };
    return suffixes[juce::jlimit (0, numLfoModTargets - 1, target)];
}

inline juce::String lfoModTargetName (int target)
{
    static const char* names[] { "Rate", "Amount", "Phase" };
    return names[juce::jlimit (0, numLfoModTargets - 1, target)];
}

inline juce::String lfoModDepthId (int lfo, int target)   { return lfoParamId (lfo, juce::String ("mod_") + lfoModTargetSuffix (target)); }
inline juce::String lfoModSourceId (int lfo, int target)  { return lfoModDepthId (lfo, target) + "_src"; }

// Bereich des Rate-Reglers (Hz, Mitte 1 Hz). Die Modulation arbeitet auf dem Reglerweg (0..1).
const juce::NormalisableRange<float>& lfoRateRange();

// Modulation eines LFO-Reglers: Quelle (-1 = keine) und Tiefe (-1..+1 = +-100 % Reglerweg)
struct LfoTargetMod
{
    int source = -1;
    float depth = 0.0f;

    bool modulates() const { return source >= 0 && std::abs (depth) > 0.0005f; }
};

// Wirksamer Reglerweg (0..1) eines LFO-Ziels: base = Grundwert auf dem Reglerweg, value = Wert der
// Quelle (LFO bzw. Makro jeweils mal Amount, -1..+1). Phase laeuft im Kreis, die anderen werden begrenzt.
inline float applyLfoTargetMod (int target, float base, const LfoTargetMod& m, float value)
{
    if (! m.modulates())
        return base;

    const float v = base + m.depth * value;

    if (target == lfoModPhase)
        return v - std::floor (v);

    return juce::jlimit (0.0f, 1.0f, v);
}

// Wert einer Wellenform (-1 .. +1). cycles = Position in Perioden (ganzzahliger Teil = Nummer
// der Periode, wichtig fuer die Zufallsformen), seed unterscheidet die LFOs.
float lfoShapeValue (int shape, double cycles, int seed);

// Modulationsziele eines Bands (Low/High Cut: nur Freq und Q bzw. Reso)
enum ModTarget
{
    modFreq = 0,
    modGain,
    modQ,
    modThresh,
    modRange,
    numModTargets
};

inline const char* modTargetSuffix (int target)
{
    static const char* suffixes[] { "freq", "gain", "q", "thresh", "range" };
    return suffixes[juce::jlimit (0, numModTargets - 1, target)];
}

inline bool slotHasModTarget (int slot, int target)
{
    return target == modFreq || target == modQ || slot < maxBands;
}

// Parameter-IDs der Modulation eines Bands:
//   b1_lfo_freq, b1_lfo_gain, ...           Tiefe in Prozent des Reglerwegs (-100 .. +100)
//   b1_lfo_freq_src, b1_lfo_gain_src, ...   LFO pro Regler (Aus, LFO 1..4), seit v0.13 per Drag & Drop
//   b1_lfo                                  alte Quelle fuer das ganze Band (bis v0.12). Gilt noch fuer
//                                           Regler ohne eigene Quelle, damit alte Projekte gleich klingen.
inline juce::String modSourceId (int stage, int slot)                    { return paramId (stage, slot, "lfo"); }
inline juce::String modDepthId (int stage, int slot, int target)         { return paramId (stage, slot, juce::String ("lfo_") + modTargetSuffix (target)); }
inline juce::String modTargetSourceId (int stage, int slot, int target)  { return modDepthId (stage, slot, target) + "_src"; }

// Wertebereich der Ziel-Parameter (gleich fuer alle Baender und EQs). Die Modulation
// arbeitet auf dem Reglerweg (0..1), dadurch wirkt sie z. B. bei Freq in Oktaven.
const juce::NormalisableRange<float>& modTargetRange (int target);

// Modulation eines Bands: Quelle pro Ziel (-1 = keine, 0..numLfos-1 = LFO, danach Makros, siehe
// isMacroSource) und Tiefe pro Ziel (-1 .. +1 = +-100 % Reglerweg). Das Feld heisst aus
// historischen Gruenden "lfo".
struct BandMod
{
    std::array<int, numModTargets> lfo { -1, -1, -1, -1, -1 };
    std::array<float, numModTargets> depth {};

    // Ziel hat einen LFO zugewiesen (auch mit Tiefe 0, dann zeigt der Regler den Tiefen-Knopf)
    bool isAssigned (int target) const  { return lfo[(size_t) target] >= 0; }

    bool modulates (int target) const   { return isAssigned (target) && std::abs (depth[(size_t) target]) > 0.0005f; }

    bool isActive() const
    {
        for (int t = 0; t < numModTargets; ++t)
            if (modulates (t))
                return true;

        return false;
    }

    // Benutzt dieses Band den LFO (mit Tiefe != 0)?
    bool uses (int l) const
    {
        for (int t = 0; t < numModTargets; ++t)
            if (lfo[(size_t) t] == l && modulates (t))
                return true;

        return false;
    }

    // Erster wirksamer LFO (fuer Farben), -1 = keiner
    int firstLfo() const
    {
        for (int t = 0; t < numModTargets; ++t)
            if (modulates (t))
                return lfo[(size_t) t];

        return -1;
    }
};

struct BandSettings
{
    bool on = true;
    int type = typePeak;
    int slopeIndex = 1;      // 12 dB/oct
    float freq = 1000.0f;
    float gain = 0.0f;
    float q = 0.71f;
    float thresh = 0.0f;     // dBFS, Pegel im Frequenzbereich des Bands
    float range = 0.0f;      // dB, 0 = statisches Band ohne Dynamik
    float attack = Dynamics::defaultAttackMs;    // ms
    float release = Dynamics::defaultReleaseMs;  // ms
    bool spectral = false;   // Spectral-Modus: Dynamik pro Frequenz statt fuer das ganze Band

    // Range-Modus (ganzer EQ): das Band ist ein Frequenzbereich von rangeLo bis rangeHi
    // (0 = keine Grenze, also bis ganz unten bzw. oben). freq ist die untere Grenze.
    // smooth = weicher Uebergang zu den Nachbarbereichen; smoothLo/smoothHi gelten pro Grenze
    // (weich, wenn einer der beiden angrenzenden Bereiche "Smooth" hat).
    bool rangeMode = false;
    float rangeLo = 0.0f, rangeHi = 0.0f;
    bool smooth = false, smoothLo = false, smoothHi = false;

    // Sidechain: das Band reagiert auf den Pegel eines anderen Bands (auch aus einer anderen
    // Instanz) statt auf den eigenen. Im Spectral-Modus pro Frequenz (Spektrum des Quell-Bands).
    bool externalKey = false;

    bool operator== (const BandSettings& o) const
    {
        return on == o.on && type == o.type && slopeIndex == o.slopeIndex
            && juce::exactlyEqual (freq, o.freq) && juce::exactlyEqual (gain, o.gain)
            && juce::exactlyEqual (q, o.q) && juce::exactlyEqual (thresh, o.thresh)
            && juce::exactlyEqual (range, o.range) && juce::exactlyEqual (attack, o.attack)
            && juce::exactlyEqual (release, o.release) && spectral == o.spectral
            && rangeMode == o.rangeMode && juce::exactlyEqual (rangeLo, o.rangeLo)
            && juce::exactlyEqual (rangeHi, o.rangeHi) && smooth == o.smooth
            && smoothLo == o.smoothLo && smoothHi == o.smoothHi && externalKey == o.externalKey;
    }
};

// Cut-Filter haben keinen Gain, deshalb gibt es dort auch keine Dynamik.
inline bool hasDynamics (const BandSettings& s)
{
    return s.on && ! isCutType (s.type) && std::abs (s.range) >= 0.05f;
}

// Band laeuft im Spectral-Modus (dann geht das Signal durch die FFT -> Latenz).
// Bewusst unabhaengig von Range, damit sich die Latenz beim Drehen an Range nicht aendert.
inline bool isSpectralBand (const BandSettings& s)
{
    return s.on && ! isCutType (s.type) && s.spectral;
}

// Gain-Aenderung (dB) der Dynamik fuer einen erkannten Pegel (dBFS)
inline float dynamicGainForLevel (const BandSettings& s, float levelDb)
{
    const float over = levelDb - s.thresh;

    if (over <= 0.0f)
        return 0.0f;

    const float amount = juce::jmin (std::abs (s.range), over * Dynamics::dbPerDb);
    return s.range < 0.0f ? -amount : amount;
}

//==============================================================================
// Filterstufen (StageCoeffs, BandStages) und ihr Entwurf: siehe FilterDesign.h

// Berechnet die Filterstufen eines Bands. Kommt ohne Speicherallokation aus und kann deshalb
// im Audio-Thread laufend (fuer die Dynamik) neu aufgerufen werden.
// gainOffsetDb ist die momentane Gain-Aenderung der Dynamik.
// Wird vom Audio-Prozessor und von der Filterkurven-Anzeige gemeinsam benutzt.
void computeBandStages (const BandSettings& settings, double sampleRate, BandStages& result,
                        float gainOffsetDb = 0.0f);

// Sidechain-Filter fuer die Pegelerkennung: Peak = Bandpass mit Freq und Q des Bands,
// Low Shelf = Tiefpass, High Shelf = Hochpass an der Eckfrequenz.
// Range-Modus: Hochpass an der unteren und Tiefpass an der oberen Grenze (zwei Stufen).
void makeSidechainCoeffs (const BandSettings& settings, double sampleRate, StageCoeffs& first, StageCoeffs& second);

//==============================================================================
// Range-Modus: Die Bereiche teilen das Spektrum lueckenlos auf, jeder hat seinen eigenen Gain.
// Umgesetzt als Kette von Low-Shelf-Filtern an den Grenzen (Gain = Unterschied der beiden
// Nachbarbereiche) plus einem breitbandigen Gain (= Gain des obersten Bereichs). Dadurch gibt
// es keine Phasenprobleme wie bei Frequenzweichen und gleicher Gain ergibt exakt 0 dB.
// Normaler Uebergang: steiles Shelf 4. Ordnung, "Smooth": Shelf 1. Ordnung (sehr weich).
constexpr int rangeShelfOrder  = 4;
constexpr int smoothShelfOrder = 1;

// Filter aller Baender eines EQs. dynDb = momentane Gain-Aenderung der Dynamik pro Band.
// Node-Modus: jedes Band fuer sich (wie computeBandStages). Range-Modus: siehe oben.
void computeStageFilters (const std::array<BandSettings, numSlots>& settings,
                          const std::array<float, numSlots>& dynDb, double sampleRate,
                          std::array<BandStages, numSlots>& result);

// Form eines Bereichs (gainDb innerhalb, 0 dB ausserhalb), fuer Spectral-Gewichte und Anzeige
void computeRangeShapeStages (const BandSettings& settings, double sampleRate, BandStages& result, float gainDb);

// Reihenfolge der benutzten Bereiche von tief nach hoch (Slots), liefert die Anzahl
int sortRanges (const std::array<BandSettings, numSlots>& settings, std::array<int, maxBands>& order);

// Range-Modus: Grenzen (rangeLo/rangeHi, smoothLo/smoothHi) aus den Frequenzen der Bereiche ableiten
void assignRangeBounds (std::array<BandSettings, numSlots>& settings);

// Modulation anwenden: lfoValues = momentane Werte der LFOs (-1..+1). Aendert nur Baender
// mit aktiver Modulation; im Range-Modus werden danach die Grenzen neu bestimmt.
void applyModulation (std::array<BandSettings, numSlots>& settings, const std::array<BandMod, numSlots>& mods,
                      const std::array<float, numModSources>& sourceValues);

// Biquad in Transposed Direct Form II.
// Der Zustand wird in double gerechnet: Bei tiefen Frequenzen liegen die Pole sehr nah an 1,
// dann verstaerkt die Rueckkopplung die Rundungsfehler von float stark. Mit float-Zustand
// sperrte z. B. ein Low Cut 30 Hz / 96 dB/Okt bei 15 Hz nur ca. 78 dB (48 kHz) bzw. 52 dB
// (192 kHz) statt der angezeigten 96 dB.
struct Biquad
{
    double z1 = 0.0, z2 = 0.0;

    void reset() noexcept { z1 = z2 = 0.0; }

    inline float process (float input, const StageCoeffs& c) noexcept
    {
        const double x = input;
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return (float) y;
    }
};

//==============================================================================
// Einfacher lock-freier FIFO: Audio-Thread schreibt, GUI-Thread liest.
class SampleFifo
{
public:
    static constexpr int capacity = 1 << 15;

    void push (const float* data, int numSamples)
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (numSamples, s1, n1, s2, n2);

        if (n1 > 0) std::copy (data, data + n1, buffer.begin() + s1);
        if (n2 > 0) std::copy (data + n1, data + n1 + n2, buffer.begin() + s2);

        fifo.finishedWrite (n1 + n2);
    }

    int pull (float* dest, int maxNum)
    {
        int s1, n1, s2, n2;
        fifo.prepareToRead (maxNum, s1, n1, s2, n2);

        if (n1 > 0) std::copy (buffer.begin() + s1, buffer.begin() + s1 + n1, dest);
        if (n2 > 0) std::copy (buffer.begin() + s2, buffer.begin() + s2 + n2, dest + n1);

        fifo.finishedRead (n1 + n2);
        return n1 + n2;
    }

private:
    juce::AbstractFifo fifo { capacity };
    std::array<float, (size_t) capacity> buffer {};
};

class SpectralDynamics;

//==============================================================================
class EQAudioProcessor : public juce::AudioProcessor
{
public:
    EQAudioProcessor();
    ~EQAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "EQT"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // Nachklingen: Filter mit hoher Guete bei tiefen Frequenzen klingen bis zu etwa einer
    // Sekunde nach (dazu kommt die Latenz des Spectral-Modus)
    double getTailLengthSeconds() const override { return tailSeconds.load (std::memory_order_relaxed); }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Spurname/-farbe aus der DAW, fuer das Instanzen-Menue (InstanceRegistry)
    void updateTrackProperties (const TrackProperties&) override;

    //--------------------------------------------------------------------------
    // EQs in Reihe. Alle Funktionen mit "stage" bekommen den EQ (0 = EQ 1).

    // Anzahl benutzter EQs (1..maxEqStages)
    int getNumStages() const;

    // EQ eingeschaltet (nicht gebypasst)?
    bool isStageOn (int stage) const;

    // EQ hinter dem letzten anhaengen (alle Werte auf Standard, klingt neutral).
    // Liefert den neuen EQ oder -1, wenn schon maxEqStages benutzt werden. Nur Message-Thread.
    int addStage();

    // EQ kopieren: die Kopie wird direkt dahinter eingefuegt. Liefert die Kopie oder -1.
    int duplicateStage (int stage);

    // EQ entfernen (die folgenden ruecken nach). Der letzte verbleibende EQ bleibt immer.
    void removeStage (int stage);

    // EQ in der Reihenfolge nach vorne (-1) oder hinten (+1) schieben. Liefert die neue Position.
    int moveStage (int stage, int direction);

    void setStageOn (int stage, bool on);

    // Node-Modus (Punkte) oder Range-Modus (verschiebbare Frequenzbereiche) pro EQ
    bool isRangeMode (int stage) const;
    void setRangeMode (int stage, bool range);

    // Einstellungen aller Baender eines EQs so, wie sie gerechnet werden (im Range-Modus mit
    // Bereichsgrenzen; "on" = Bereich vorhanden, ausgeschaltete Bereiche haben 0 dB)
    void getStageSettings (int stage, std::array<BandSettings, numSlots>& result) const;

    // Aktuelle Einstellungen eines Bands (thread-sicher, wird auch von der GUI benutzt).
    // "on" ist nur true, wenn das Band benutzt wird und eingeschaltet ist.
    BandSettings getBandSettings (int stage, int band) const;

    // Ist das Band vorhanden (hinzugefuegt)? Low Cut / High Cut sind immer vorhanden.
    bool isBandUsed (int stage, int slot) const;
    int getNumUsedBands (int stage) const;

    // Band hinzufuegen (setzt alle Werte des freien Bands zurueck) bzw. entfernen.
    // Nur vom Message-Thread aufrufen. addBand liefert das neue Band oder -1, wenn alle belegt sind.
    int addBand (int stage, float freq, float gainDb = 0.0f, int type = typePeak);
    void removeBand (int stage, int slot);

    // Filtertyp eines Bands aendern (Peak, Shelf, Low Cut = Hochpass, High Cut = Tiefpass).
    // Beim Wechsel zwischen "Cut" und "kein Cut" wird Q passend zurueckgesetzt, weil Q bei
    // Cut-Filtern als Resonanz wirkt (sonst wuerde z. B. ein schmaler Peak zu einer starken
    // Resonanzspitze). Nur vom Message-Thread aufrufen.
    void setBandType (int stage, int band, int type);

    // Zoom der Frequenzachse im Analyzer (nur Anzeige, wird mit dem Projekt gespeichert)
    std::atomic<bool>  zoomOn { false };
    std::atomic<float> zoomMinFreq { 20.0f }, zoomMaxFreq { 20000.0f };

    // Darstellung des RTA (nur Anzeige, wird mit dem Projekt gespeichert).
    // Die Bedeutung der Zahlen steht in AnalyzerComponent (RtaStyle, Listen der Optionen).
    std::atomic<int>  rtaStyle { 0 };       // Standard, Linie, Flaeche, Farbverlauf, Terz-Balken, LED, Spektrogramm
    std::atomic<int>  rtaSpeed { 1 };       // Schnell, Mittel, Langsam
    std::atomic<int>  rtaTilt { 0 };        // 0 / 3 / 4.5 / 6 dB pro Oktave (um 1 kHz)
    std::atomic<int>  rtaSmoothing { 0 };   // Aus, 1/12, 1/6, 1/3 Oktave
    std::atomic<int>  rtaRange { 1 };       // 60 / 90 / 120 dB
    std::atomic<bool> rtaPeakHold { false };

    // Welcher EQ im Plugin-Fenster angezeigt wird. Der Analyzer zeigt das Spektrum vor (Pre)
    // und nach (Post) genau diesem EQ. Wird mit dem Projekt gespeichert.
    std::atomic<int> editorStage { 0 };

    // Momentane Gain-Aenderung der Dynamik pro Band (dB), fuer die Anzeige
    float getDynamicGainDb (int stage, int band) const;

    // Momentan erkannter Pegel pro Band (dBFS), fuer die Anzeige
    float getDetectedLevelDb (int stage, int band) const;

    // Spectral-Modus: momentane Gain-Aenderung aller Spectral-Baender eines EQs bei einer
    // Frequenz (dB), fuer die Kurve im Analyzer
    float getSpectralGainDb (int stage, double frequency) const;

    // Ist gerade mindestens ein Band (in irgendeinem EQ) im Spectral-Modus?
    bool isSpectralProcessingActive() const;

    //--------------------------------------------------------------------------
    // LFO-Modulation

    // Modulation eines Bands, wie sie gerechnet wird (LFO -1, wenn das Band aus ist)
    BandMod getBandMod (int stage, int slot) const;

    // Momentaner Wert (-1..+1, so wie er gerade wirkt) und Phase (0..1) eines LFOs, fuer die Anzeige
    float getLfoValue (int lfo) const;
    float getLfoPhase (int lfo) const;

    // Position des LFOs in Perioden seit Start (fuer die Anzeige der Zufallsformen)
    double getLfoCycles (int lfo) const;

    // Wird der LFO von irgendeinem Band (in irgendeinem EQ) benutzt?
    bool isLfoUsed (int lfo) const;

    // Momentaner Wert einer Modulationsquelle: LFO -1..+1, Makro 0..1 (geglaettet, so wie er wirkt)
    float getModSourceValue (int source) const;

    // Ausgang einer Quelle, so wie er auf die Ziele wirkt: LFO = Wert * momentaner Amount (inkl.
    // Modulation des Amounts), Makro = Wert 0..1 * Makro-Amount
    float getModSourceOutput (int source) const;

    // Momentaner Amount eines LFOs (-1..+1, inkl. Modulation)
    float getLfoAmountNow (int lfo) const;
    // Momentaner (geglaetteter) Amount eines Makros (-1..+1)
    float getMacroAmountNow (int macro) const;
    // Amount einer beliebigen Quelle (LFO oder Makro)
    float getModSourceAmountNow (int source) const;

    // Momentane Phasenverschiebung eines LFOs in Perioden (0..1, inkl. Modulation), fuer die Anzeige
    float getLfoOffsetNow (int lfo) const;

    // Modulation eines Bands ohne den Amount der LFOs (Tiefe pro Regler wie eingestellt).
    // Der Amount steckt dann in getModSourceOutput (er kann selbst moduliert sein).
    BandMod getBandModRaw (int stage, int slot) const;

    //--------------------------------------------------------------------------
    // Modulation der LFO-Regler (Rate/Notenwert, Amount, Phase) durch andere LFOs oder Makros
    LfoTargetMod getLfoTargetMod (int lfo, int target) const;
    void assignLfoTargetMod (int lfo, int target, int source);   // source == lfo wird ignoriert
    void removeLfoTargetMod (int lfo, int target);
    void setLfoTargetModDepth (int lfo, int target, float percent);
    float getLfoTargetModDepth (int lfo, int target) const;       // Prozent

    // Kann die Quelle dieses LFO-Ziel modulieren? (nicht der LFO selbst)
    static bool canModulateLfo (int source, int lfo) { return juce::isPositiveAndBelow (source, numModSources) && source != lfo; }

    // Wird die Quelle (LFO oder Makro) von irgendeinem Regler benutzt?
    bool isModSourceUsed (int source) const;

    // Makros: Name (leer gesetzt = Standardname "Makro N"), nur Message-Thread
    juce::String getMacroName (int macro) const;
    void setMacroName (int macro, const juce::String& name);

    // Tiefe der Modulation eines Reglers in Prozent des Reglerwegs (-100..+100), z. B. fuer Makros
    float getModDepth (int stage, int slot, int target) const;
    void setModDepth (int stage, int slot, int target, float percent);

    // Drag & Drop (Message-Thread): LFO auf einen Regler legen bzw. die Zuweisung wieder entfernen.
    // Die Staerke stellt der Amount des LFOs ein (lfoN_amount), die Tiefe pro Regler ist seit v0.14
    // nicht mehr sichtbar: neue Zuweisungen bekommen assignedDepth (Amount 100 % = +-50 % Reglerweg),
    // alte Projekte behalten ihre Tiefen (Amount steht dort auf 100 % = Klang unveraendert).
    // assignLfo nimmt jede Modulationsquelle (auch Makros: source = macroSource (m)); bleibt die
    // Quelle gleich, bleibt auch die eingestellte Tiefe erhalten.
    static constexpr float assignedDepth = 50.0f;
    void assignLfo (int stage, int slot, int target, int source);
    void removeLfo (int stage, int slot, int target);

    // Wie getStageSettings, aber mit der momentanen Modulation (fuer Kurve und Punkte im Analyzer).
    // Liefert true, wenn mindestens ein Band moduliert wird.
    bool getModulatedStageSettings (int stage, std::array<BandSettings, numSlots>& result) const;

    // Im Fenster ausgewaehlter LFO-Reiter (nur Anzeige)
    std::atomic<int> editorLfo { 0 };

    //--------------------------------------------------------------------------
    // Sidechain zwischen Baendern: Ziel-Band (stage, band) dieser Instanz reagiert auf den
    // Pegel des Quell-Bands einer Instanz (sourceUid = InstanceRegistry::getUid, auch die eigene).
    // Gespeichert wird die Verbindung beim Ziel. Nur normale Baender (keine Low/High Cuts).
    struct SidechainLink
    {
        juce::String sourceUid;
        int sourceStage = 0, sourceBand = 0;
    };

    std::optional<SidechainLink> getSidechainLink (int stage, int band) const;

    // Verbindung setzen/trennen (std::nullopt). Nur Message-Thread.
    void setSidechainLink (int stage, int band, std::optional<SidechainLink>);

    // Verbinden und, falls das Band noch keine Dynamik hat, sinnvolle Startwerte setzen
    // (Range -6 dB, Threshold -30 dBFS), damit man sofort etwas hoert.
    void connectSidechain (int stage, int band, const SidechainLink&);

    // Ist die Quelle gerade erreichbar (Instanz gefunden)?
    bool isSidechainResolved (int stage, int band) const;

    // Quellen neu suchen (vom InstanceRegistry aufgerufen, wenn Instanzen dazukommen/wegfallen)
    void resolveSidechains();

    SidechainBus& getSidechainBus() { return *sidechainBus; }

    SampleFifo& getPreFifo()  { return preFifo; }
    SampleFifo& getPostFifo() { return postFifo; }

    // Spektrum fuer die Vergleichsansicht im Instanzen-Menue (mehrere Leser moeglich):
    // getCompareTap = Ausgang des Plugins, getStageTap = direkt nach einem EQ
    SpectrumTap& getCompareTap() { return compareTap; }
    SpectrumTap& getStageTap (int stage) { return stageTaps[(size_t) juce::jlimit (0, maxEqStages - 1, stage)]; }

    juce::AudioProcessorValueTreeState apvts;

    // Breite des Plugin-Fensters in Pixeln (0 = Grundgroesse). Wird mit dem Projekt
    // gespeichert, damit das Fenster beim naechsten Oeffnen wieder gleich gross ist.
    std::atomic<int> editorWidth { 0 };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static void addModParameters (juce::AudioProcessorValueTreeState::ParameterLayout&, int stage, int slot, const juce::String& name);
    void pushToAnalyzer (const juce::AudioBuffer<float>& buffer, SampleFifo& fifo);

    struct BandParams
    {
        std::atomic<float>* used  = nullptr;   // nur normale Baender
        std::atomic<float>* on    = nullptr;
        std::atomic<float>* type  = nullptr;
        std::atomic<float>* slope = nullptr;
        std::atomic<float>* freq  = nullptr;
        std::atomic<float>* gain  = nullptr;
        std::atomic<float>* q     = nullptr;
        std::atomic<float>* thresh = nullptr;
        std::atomic<float>* range  = nullptr;
        std::atomic<float>* attack  = nullptr;
        std::atomic<float>* release = nullptr;
        std::atomic<float>* spectral = nullptr;
        std::atomic<float>* smooth = nullptr;

        // LFO-Modulation: Quelle (0 = aus, 1.. = LFO) und Tiefe pro Ziel (nullptr = gibt es nicht)
        std::atomic<float>* lfo = nullptr;
        std::array<std::atomic<float>*, numModTargets> depth {}, source {};
    };

    struct LfoParams
    {
        std::atomic<float>* shape = nullptr;
        std::atomic<float>* rate  = nullptr;
        std::atomic<float>* sync  = nullptr;
        std::atomic<float>* div   = nullptr;
        std::atomic<float>* phase = nullptr;
        std::atomic<float>* amount = nullptr;
        std::array<std::atomic<float>*, numLfoModTargets> modDepth {}, modSource {};
    };

    // Sidechain im Spectral-Modus: Quell-Signal wird in Abschnitten dieser Laenge uebergeben
    static constexpr int extAudioChunk = 1024;

    // Alles, was ein einzelner EQ zum Rechnen braucht
    struct Stage
    {
        std::array<BandParams, numSlots> params;
        std::atomic<float>* onParam = nullptr;
        std::atomic<float>* modeParam = nullptr;

        // alle Parameter dieses EQs in fester Reihenfolge (zum Kopieren/Verschieben von EQs)
        std::vector<juce::RangedAudioParameter*> allParams;

        std::array<BandSettings, numSlots> lastState;
        std::array<BandStages, numSlots> bandStages {};

        // Koeffizienten vor dem letzten Neuberechnen: die Filter gleiten davon in Dynamics::blockSize
        // Samples linear zu bandStages, statt zu springen (gegen Zippern, siehe runStagesRamped).
        // rampLeft = Samples, die das Gleiten noch dauert (0 = fertig).
        std::array<BandStages, numSlots> rampFrom {};
        std::array<int, numSlots> rampLeft {};

        // [Kanal][Band][Stufe], maximal Stereo
        std::array<std::array<std::array<Biquad, maxStages>, numSlots>, 2> filters {};

        // Dynamik: Sidechain-Filter [Band][Kanal], Huellkurve und aktuell angewendete Gain-Aenderung
        std::array<StageCoeffs, numSlots> sidechainCoeffs {}, sidechainCoeffs2 {};
        std::array<std::array<Biquad, 2>, numSlots> sidechainFilters {}, sidechainFilters2 {};
        bool rangeMode = false;
        std::array<float, numSlots> envelope {};
        std::array<float, numSlots> appliedDynDb {};
        std::array<float, numSlots> attackCoeff {}, releaseCoeff {};

        std::array<std::atomic<float>, numSlots> dynGainDisplay {};
        std::array<std::atomic<float>, numSlots> levelDisplay {};

        // Spectral-Modus (gemeinsame FFT fuer alle Spectral-Baender dieses EQs)
        std::unique_ptr<SpectralDynamics> spectral;
        std::atomic<bool> spectralActive { false };

        bool running = false;   // EQ wurde im letzten Block bearbeitet (benutzt und an)

        int index = 0;          // Position (0 = EQ 1)

        // Sidechain als Ziel: verbunden (auch wenn die Quelle fehlt) und gefundene Quelle
        std::array<std::atomic<bool>, maxBands> extLinked {};
        std::array<std::atomic<SidechainKey*>, maxBands> extKey {};
        std::array<juce::uint32, maxBands> extLastSeen {};
        std::array<int, maxBands> extStaleSamples {};
        std::array<std::array<float, (size_t) SidechainKey::ringSize>, maxBands> extPeaks {};

        // Sidechain im Spectral-Modus (Ziel): Signal der Quelle fuer den aktuellen Abschnitt
        std::array<std::array<float, (size_t) extAudioChunk>, maxBands> extAudio {};
        std::array<bool, maxBands> extAudioValid {};
        std::array<juce::uint32, maxBands> extAudioEnd {}, extAudioLastSeen {}, extAudioStale {};

        // Sidechain als Quelle: dieses Band wird gerade von einem Ziel gelesen
        // (publishAudio: auch das Signal selbst, fuer Spectral-Ziele)
        std::array<bool, maxBands> publishKey {}, publishAudio {};

        // LFO-Modulation: eingestellte Zuordnung pro Band (pro Block gelesen) und die geglaettete,
        // mit der gerechnet wird (Tiefen gleiten, z. B. beim Drehen am Amount oder Entfernen),
        // modulierte Einstellungen (pro Abschnitt neu) und die Einstellungen, mit denen die
        // Filter zuletzt gerechnet wurden
        std::array<BandMod, numSlots> targetMods {}, mods {};
        std::array<BandSettings, numSlots> modState, coeffState;
        bool anyMod = false, wasModulated = false;

        // Glaettung: Einstellungen, mit denen gerade gerechnet wird. Sie gleiten zu lastState
        // (den eingestellten Werten); Typ, Steilheit, an/aus usw. springen (siehe Ueberblenden).
        std::array<BandSettings, numSlots> smoothState;
        bool smoothing = false;      // smoothState oder LFO-Tiefen sind noch nicht am Ziel
        bool snapMods = true;        // LFO-Tiefen sofort uebernehmen (nach prepareToPlay usw.)
        bool recomputeAll = false;   // Range-Modus: Struktur geaendert, alle Filter neu

        // Ueberblenden pro Band, wenn sich die Struktur aendert: die alten Filter (Zustand und
        // Koeffizienten) laufen weiter, bis die neuen ganz uebernommen haben
        std::array<std::array<std::array<Biquad, maxStages>, numSlots>, 2> oldFilters {};
        std::array<BandStages, numSlots> oldStages {};
        std::array<float, numSlots> xfade {};          // 0..1 = Anteil der neuen Filter
        std::array<bool, numSlots> xfadeActive {};

        // Ganzer EQ an/aus (Bypass, hinzugefuegt/entfernt): Anteil des bearbeiteten Signals (0..1)
        float stageGain = 0.0f;

        // EQ mit Spectral aus/entfernt: laeuft weiter, bis der Ausgang fuer den Latenzwechsel
        // ausgeblendet ist (siehe updateLatency), und haelt erst dann an
        bool stopAfterDip = false;
    };

    std::array<std::unique_ptr<Stage>, maxEqStages> stages;

    // Eingestellte Werte eines EQs uebernehmen. snap = sofort (ohne Gleiten/Ueberblenden), z. B.
    // im ersten Block, beim Start der Wiedergabe oder wenn der EQ dazukommt.
    void updateFilters (int stage, bool snap = false);
    void snapStage (Stage&);
    void advanceSmoothing (Stage&);
    void startCrossfade (Stage&, int band, bool wasOn);
    void resetBandState (int stage, int band);
    void processStage (Stage&, float* const* channelData, int numChannels, int numSamples);
    void updateLatency (bool canDip = false);
    void applyLatencyDip (juce::AudioBuffer<float>& buffer);
    void setParameterFromUi (const juce::String& id, float value);
    void copyStageParams (int from, int to);
    void resetStageParams (int stage);
    static void migrateStateV1 (juce::XmlElement& xml);
    void addMissingParameters (juce::XmlElement& xml) const;
    void readSidechainKeys (Stage&, int numSamples);
    bool usesSpectralKey (const Stage&, int band) const;
    void readSpectralKeys (Stage&, int numSamples);
    void fillSpectralKeys (Stage&, int numSamples, int offset, int num, std::array<const float*, numSlots>& keys);
    void moveSidechainLink (int fromStage, int toStage);   // to = Kopie von from (from bleibt)
    BandMod readBandMod (const Stage&, int slot, bool withAmount = true) const;
    LfoTargetMod readLfoTargetMod (int lfo, int target) const;
    void updateLfos (int numSamples, bool snap);
    void updateModulation (Stage&, int chunk, std::array<bool, numSlots>& changed);
    int numGridChunks (int numSamples) const;
    bool modulatesDynamics (const Stage&, int slot) const;

    // LFOs (Audio-Thread): Phase in Perioden, geglaetteter Wert, Werte pro 16-Sample-Abschnitt.
    // lfoSmoothed, lfoSub und lfoValueDisplay gibt es pro Modulationsquelle (LFOs, dann Makros).
    std::array<LfoParams, numLfos> lfoParams;
    std::array<std::atomic<float>*, numMacros> macroParams {};
    std::array<std::atomic<float>*, numMacros> macroAmountParams {};
    std::array<float, numMacros> macroAmountSmoothed {};               // geglaetteter Makro-Amount (-1..+1)
    std::array<std::atomic<float>, numMacros> macroAmountDisplay {};
    std::array<double, numLfos> lfoPhase {};
    std::array<float, numModSources> lfoSmoothed {};
    std::array<std::vector<float>, numModSources> lfoSub;
    std::array<std::atomic<float>, numModSources> lfoValueDisplay {};
    std::array<std::atomic<float>, numLfos> lfoPhaseDisplay {};
    std::array<std::atomic<double>, numLfos> lfoCycleDisplay {};
    std::array<std::atomic<float>, numLfos> lfoAmountDisplay {};   // momentaner Amount (-1..+1)
    std::array<std::atomic<float>, numLfos> lfoOffsetDisplay {};   // momentane Phase (Perioden)
    std::array<float, numLfos> lfoAmountSmoothed {};               // geglaetteter Amount-Regler (-1..+1)

    // Sidechain-Verbindungen dieser Instanz als Ziel (nur Message-Thread, geschuetzt durch linkLock)
    mutable juce::CriticalSection linkLock;
    std::array<std::array<std::optional<SidechainLink>, maxBands>, maxEqStages> sidechainLinks;
    SidechainBus* sidechainBus = nullptr;   // gehoert dem InstanceRegistry, wird nie geloescht
    juce::uint32 blockNowMs = 0;            // Zeit des aktuellen Blocks (nur Audio-Thread)

    std::atomic<float>* outGainParam   = nullptr;
    std::atomic<float>* rtaPreParam    = nullptr;
    std::atomic<float>* rtaPostParam   = nullptr;
    std::atomic<float>* eqCountParam   = nullptr;
    // Output Gain: zwei Tiefpaesse 1. Ordnung hintereinander (kritisch gedaempft). Anders als eine
    // lineare Rampe ohne Knick am Anfang und Ende, und auch bei laufender Automation stetig.
    struct GainSmoother
    {
        double coeff = 1.0, y1 = 1.0, y2 = 1.0;

        void reset (double sampleRate, double timeMs, float value)
        {
            coeff = 1.0 - std::exp (-1.0 / (timeMs * 0.001 * sampleRate));
            y1 = y2 = value;
        }

        bool isSettledAt (float target) const { return juce::exactlyEqual (y1, (double) target) && juce::exactlyEqual (y2, (double) target); }

        float next (float target)
        {
            y1 += coeff * ((double) target - y1);
            y2 += coeff * (y1 - y2);

            if (std::abs (y1 - target) < 1.0e-7 && std::abs (y2 - target) < 1.0e-7)
                y1 = y2 = target;   // am Ziel: exakt (danach ohne Rechenaufwand)

            return (float) y2;
        }
    };

    GainSmoother outGain;
    int reportedLatency = 0;
    std::atomic<double> tailSeconds { 1.0 };

    // Glaettung: Anteil pro Abschnitt (Dynamics::blockSize Samples), um den die Werte zum Ziel
    // gleiten, und Fortschritt des Ueberblendens pro Sample
    double smoothCoeff = 0.0;
    float fadeStep = 1.0f;
    bool snapNextBlock = true;   // erster Block nach prepareToPlay: alles sofort auf die eingestellten Werte

    // Raster fuer neue Koeffizienten (alle Dynamics::blockSize Samples, ueber die Bloecke
    // hinweg): Samples seit dem letzten Rasterpunkt am Anfang des aktuellen Blocks
    int gridPhase = 0;
    bool wasPlaying = false;     // Start der Wiedergabe erkennen (dann ebenfalls sofort)

    // Latenzwechsel waehrend des Abspielens (Spectral an/aus, EQ mit Spectral an/aus): Ausgang kurz
    // ausblenden, dann umschalten, warten bis die FFT gefuellt ist und wieder einblenden. Sonst
    // springt das Signal zeitlich um die FFT-Groesse, das knackt.
    enum class LatencyDip { none, fadeOut, wait, fadeIn };
    LatencyDip dipPhase = LatencyDip::none;
    float dipGain = 1.0f;
    int dipWaitSamples = 0;

    // Trockenes Signal zum Ueberblenden ganzer EQs (Groesse = Blockgroesse aus prepareToPlay)
    std::array<std::vector<float>, 2> dryScratch;

    std::vector<float> monoScratch;
    SampleFifo preFifo, postFifo;
    SpectrumTap compareTap;
    std::array<SpectrumTap, maxEqStages> stageTaps;

    double currentSampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EQAudioProcessor)
};
