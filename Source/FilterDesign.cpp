#include "FilterDesign.h"

namespace
{
    constexpr double pi       = juce::MathConstants<double>::pi;
    constexpr double sqrtHalf = 0.70710678118654752440;   // Butterworth-Guete 2. Ordnung

    double square (double x) { return x * x; }

    // Hilfsgroessen von Vicanek: phi1 = sin^2(w/2), phi0 = 1 - phi1, phi2 = 4 phi0 phi1.
    // Damit ist |A(e^jw)|^2 = A0 phi0 + A1 phi1 + A2 phi2 fuer A(z) = 1 + a1 z^-1 + a2 z^-2.
    struct Phi { double p0, p1, p2; };

    Phi phiAt (double w)
    {
        const double p1 = square (std::sin (0.5 * w));
        return { 1.0 - p1, p1, 4.0 * (1.0 - p1) * p1 };
    }

    struct PowerTerms { double t0, t1, t2; };   // A0, A1, A2 bzw. B0, B1, B2

    PowerTerms denominatorTerms (double a1, double a2)
    {
        return { square (1.0 + a1 + a2), square (1.0 - a1 + a2), -4.0 * a2 };
    }

    double powerAt (const PowerTerms& t, const Phi& p)
    {
        return t.t0 * p.p0 + t.t1 * p.p1 + t.t2 * p.p2;
    }

    // Weiche Obergrenze fuer die dritte Anpassungsfrequenz: nahe der halben Abtastrate ist die
    // Anpassung schlecht konditioniert, deshalb wird sie stetig (ohne Knick) davon ferngehalten.
    double softLimit (double w, double limit)
    {
        const double r = w / limit;
        return w / std::sqrt (std::sqrt (1.0 + r * r * r * r));
    }

    // Pole von d2 s^2 + d1 s + d0 (s normiert auf die Bezugsfrequenz w0, in rad/Sample) per
    // Impulsinvarianz: z = e^(s w0). Die Pole liegen hier immer unterhalb der halben Abtastrate.
    void mapPoles (double d2, double d1, double d0, double w0, double& a1, double& a2)
    {
        const double wn   = std::sqrt (d0 / d2);
        const double zeta = d1 / (2.0 * std::sqrt (d0 * d2));
        const double x    = wn * w0;

        if (zeta < 1.0)
        {
            a1 = -2.0 * std::exp (-zeta * x) * std::cos (std::sqrt (1.0 - zeta * zeta) * x);
        }
        else
        {
            // zwei reelle Pole (so geschrieben, dass bei starker Daempfung nichts ueberlaeuft)
            const double r = std::sqrt (zeta * zeta - 1.0);
            a1 = -(std::exp ((r - zeta) * x) + std::exp (-(r + zeta) * x));
        }

        a2 = std::exp (-2.0 * zeta * x);
    }

    // Zaehler b0 + b1 z^-1 + b2 z^-2 aus B0 = (b0+b1+b2)^2, B1 = (b0-b1+b2)^2, B2 = -4 b0 b2
    // (Vicanek Gl. 29). Gewaehlt wird die minimalphasige Loesung (Nullstellen im Einheitskreis).
    StageCoeffs withNumerator (double B0, double B1, double B2, double a1, double a2)
    {
        const double sB0 = std::sqrt (std::max (0.0, B0));
        const double sB1 = std::sqrt (std::max (0.0, B1));
        const double w = 0.5 * (sB0 + sB1);
        const double disc = w * w + B2;

        StageCoeffs c;
        c.b1 = 0.5 * (sB0 - sB1);
        c.a1 = a1;
        c.a2 = a2;

        if (disc > 0.0)
        {
            c.b0 = 0.5 * (w + std::sqrt (disc));
            c.b2 = -B2 / (4.0 * c.b0);
        }
        else
        {
            // Der dritte Anpassungspunkt ist mit diesen Polen nicht ganz erreichbar: naechstgelegene
            // Loesung (stetig, Betrag bei 0 Hz und bei der halben Abtastrate stimmt weiterhin)
            c.b0 = c.b2 = 0.5 * w;
        }

        return c;
    }

    // |(n2 s^2 + n1 s + n0) / (d2 s^2 + d1 s + d0)|^2 bei s = j x (auch fuer 1. Ordnung mit n2 = d2 = 0)
    struct Section { double n2, n1, n0, d2, d1, d0; };

    double magnitudeSquared (const Section& s, double x)
    {
        const double nr = s.n0 - s.n2 * x * x, ni = s.n1 * x;
        const double dr = s.d0 - s.d2 * x * x, di = s.d1 * x;
        return (nr * nr + ni * ni) / (dr * dr + di * di);
    }

    // Stufe 1. Ordnung (n1 s + n0) / (d1 s + d0): Betrag stimmt bei 0 Hz, bei der halben
    // Abtastrate und bei freq (Eckfrequenz bzw. halber Shelf-Gain). Geschlossene Loesung fuer
    // Pol und Nullstelle (stabil fuer jeden monotonen Verlauf).
    StageCoeffs firstOrderSection (double sampleRate, double freq, const Section& s)
    {
        const double w0 = 2.0 * pi * freq / sampleRate;
        const double wm = softLimit (w0, 0.5 * pi);

        const double h0 = std::sqrt (magnitudeSquared (s, 0.0));
        const double hm = std::sqrt (magnitudeSquared (s, wm / w0));
        const double hn = std::sqrt (magnitudeSquared (s, pi / w0));

        const auto p = phiAt (wm);
        const double ratio = p.p1 * (hm * hm - hn * hn) / (p.p0 * (h0 * h0 - hm * hm));

        if (! (ratio > 0.0) || ! std::isfinite (ratio))
            return {};   // flacher Verlauf (0 dB): Stufe ohne Wirkung

        const double r = std::sqrt (ratio);       // = (1 + a1) / (1 - a1)
        const double a1 = (r - 1.0) / (r + 1.0);
        const double u = h0 * (1.0 + a1);         // = b0 + b1 (Betrag bei 0 Hz)
        const double v = hn * (1.0 - a1);         // = b0 - b1 (Betrag bei der halben Abtastrate)

        StageCoeffs c;
        c.b0 = 0.5 * (u + v);
        c.b1 = 0.5 * (u - v);
        c.a1 = a1;
        return c;
    }

    // Zaehler ueber die Nullstellen selbst (z = e^(sT), wie die Pole), auf den Betrag bei 0 Hz
    // skaliert. Immer gueltig (Nullstellen im Einheitskreis) und bei resonanten Nullstellen
    // unterhalb der halben Abtastrate genau so gedaempft wie im Vorbild, dafuer in den Hoehen
    // ungenauer. Liefert die Groessen B0, B1, B2 (siehe withNumerator).
    PowerTerms matchedZeroTerms (const Section& s, double w0, double B0)
    {
        double c1 = 0.0, c2 = 0.0;
        mapPoles (s.n2, s.n1, s.n0, w0, c1, c2);
        const double k = std::sqrt (B0) / (1.0 + c1 + c2);   // Betrag bei 0 Hz wie B0
        const double b0 = k, b1 = k * c1, b2 = k * c2;
        return { B0, square (b0 - b1 + b2), -4.0 * b0 * b2 };
    }

    // Abstand eines Zaehlers zur Grenze der gueltigen Zaehler (dort liegen Nullstellen auf dem
    // Einheitskreis): kleinerer Wert von B1/B0 (Nullstelle bei der halben Abtastrate) und der
    // relativen Diskriminante (komplexes Nullstellenpaar). <= 0 = ungueltig.
    double numeratorMargin (double B0, double B1, double B2)
    {
        if (! (B0 > 0.0) || ! (B1 > 0.0) || ! std::isfinite (B1) || ! std::isfinite (B2))
            return 0.0;

        const double w = 0.5 * (std::sqrt (B0) + std::sqrt (B1));
        return std::min (B1 / B0, (w * w + B2) / (w * w));
    }

    // Shelf-Stufe 2. Ordnung (ein Pol- und ein Nullstellenpaar). Per Impulsinvarianz abgebildet
    // wird immer das tiefere der beiden Paare (das hoehere kann ueber der halben Abtastrate
    // liegen); liegen die Pole hoeher, wird der Kehrwert entworfen und am Ende umgedreht.
    // Der Zaehler stimmt bei 0 Hz exakt. Darueber:
    //   - liegen die Nullstellen tief (unter ca. 0,15 * Abtastrate/2), stimmen Betrag und Steigung
    //     bei der Frequenz der Nullstellen (sehr genau, auch bei hohem Q),
    //   - liegen sie hoeher, wird der Betrag ueber den ganzen Bereich bis zur halben Abtastrate
    //     angepasst (kleinste Fehlerquadrate, relativ), dazwischen wird weich gemischt.
    StageCoeffs shelfSection (double sampleRate, double freq, Section s)
    {
        const double w0 = 2.0 * pi * freq / sampleRate;
        double zeroRadius = std::sqrt (s.n0 / s.n2);
        double poleRadius = std::sqrt (s.d0 / s.d2);
        const bool inverted = poleRadius > zeroRadius;

        if (inverted)
        {
            s = { s.d2, s.d1, s.d0, s.n2, s.n1, s.n0 };
            std::swap (zeroRadius, poleRadius);
        }

        double a1 = 0.0, a2 = 0.0;
        mapPoles (s.d2, s.d1, s.d0, w0, a1, a2);
        const auto A = denominatorTerms (a1, a2);

        // Zielwert fuer B0 phi0 + B1 phi1 + B2 phi2 = |H_analog|^2 * |A_digital|^2
        auto target = [&] (double w, const Phi& p) { return magnitudeSquared (s, w / w0) * powerAt (A, p); };

        const double B0 = target (0.0, phiAt (0.0));
        const double x = zeroRadius * w0;
        const double mix = x <= 0.15 * pi ? 0.0 : (x >= 0.35 * pi ? 1.0 : 0.5 - 0.5 * std::cos (pi * (x - 0.15 * pi) / (0.2 * pi)));
        double B1 = 0.0, B2 = 0.0;

        if (mix < 1.0)
        {
            // Betrag und Steigung bei wm (Ableitung nach w numerisch, relativer Schritt)
            const double wm = softLimit (x, 0.8 * pi);
            const double h = 1.0e-4 * wm;
            const auto pm = phiAt (wm), pa = phiAt (wm - h), pb = phiAt (wm + h);
            const double v  = target (wm, pm) - B0 * pm.p0;
            const double dv = (target (wm + h, pb) - target (wm - h, pa) - B0 * (pb.p0 - pa.p0)) / (2.0 * h);
            const double dp1 = (pb.p1 - pa.p1) / (2.0 * h), dp2 = (pb.p2 - pa.p2) / (2.0 * h);
            const double det = pm.p1 * dp2 - pm.p2 * dp1;
            B1 = (1.0 - mix) * (v * dp2 - pm.p2 * dv) / det;
            B2 = (1.0 - mix) * (pm.p1 * dv - v * dp1) / det;
        }

        if (mix > 0.0)
        {
            // Kleinste Fehlerquadrate (relativer Fehler) auf zwei logarithmischen Rastern: eins bis
            // zur halben Abtastrate, eins dichter um den Uebergang
            double m11 = 0.0, m12 = 0.0, m22 = 0.0, r1 = 0.0, r2 = 0.0;

            auto addPoints = [&] (double from, double to, int n)
            {
                from = std::min (from, to);
                const double step = std::pow (to / from, 1.0 / (double) (n - 1));
                double w = from;

                for (int i = 0; i < n; ++i, w *= step)
                {
                    const double wi = std::min (w, pi);
                    const auto p = phiAt (wi);
                    const double t = target (wi, p);
                    const double weight = 1.0 / (t * t);
                    const double y = t - B0 * p.p0;
                    m11 += weight * p.p1 * p.p1;
                    m12 += weight * p.p1 * p.p2;
                    m22 += weight * p.p2 * p.p2;
                    r1  += weight * p.p1 * y;
                    r2  += weight * p.p2 * y;
                }
            };

            addPoints (0.01 * poleRadius * w0, pi, 24);
            addPoints (0.5 * poleRadius * w0, std::min (pi, 2.0 * x), 24);

            const double det = m11 * m22 - m12 * m12;
            B1 += mix * (r1 * m22 - m12 * r2) / det;
            B2 += mix * (m11 * r2 - m12 * r1) / det;
        }

        // Nahe an der Grenze (Nullstellen fast auf dem Einheitskreis, sehr hohes Q nahe der halben
        // Abtastrate) oder darueber: stetig zum immer gueltigen Zaehler aus den Nullstellen selbst
        // uebergehen. Beide sind gueltig, die Mischung deshalb auch (die gueltigen Zaehler bilden
        // eine konvexe Menge), und es gibt keinen Sprung, wenn sich Freq oder Gain aendern.
        const auto mz = matchedZeroTerms (s, w0, B0);
        const double ratio = numeratorMargin (B0, B1, B2) / numeratorMargin (mz.t0, mz.t1, mz.t2);
        const double t = juce::jlimit (0.0, 1.0, ratio / 0.25);
        const double fit = t * t * (3.0 - 2.0 * t);

        const auto c = fit > 0.0 ? withNumerator (B0, fit * B1 + (1.0 - fit) * mz.t1, fit * B2 + (1.0 - fit) * mz.t2, a1, a2)
                                 : withNumerator (B0, mz.t1, mz.t2, a1, a2);

        if (! inverted)
            return c;

        // Kehrwert: Zaehler und Nenner tauschen, wieder auf a0 = 1 normieren
        const double n = 1.0 / c.b0;
        return { n, c.a1 * n, c.a2 * n, c.b1 * n, c.b2 * n };
    }

    // Butterworth-Guete der Stufe k (0 = resonanteste) einer Kaskade der Ordnung order
    double butterworthQ (int k, int order)
    {
        return 1.0 / (2.0 * std::sin ((2.0 * k + 1.0) * pi / (2.0 * order)));
    }

    // Daempfung d des Paars m (1 = resonantestes) eines Holters/Zoelzer-Shelfs; q wirkt auf Paar 1
    double shelfDamping (int m, int order, double q)
    {
        double d = 2.0 * std::sin ((2.0 * m - 1.0) * pi / (2.0 * order));

        if (m == 1)
            d *= sqrtHalf / q;   // Ordnung 2: d = 1/q, also genau der RBJ-Shelf mit diesem Q

        return d;
    }
}

//==============================================================================
StageCoeffs FilterDesign::peak (double sampleRate, double freq, double q, double gainDb)
{
    if (juce::exactlyEqual (gainDb, 0.0))
        return {};

    // Analoges Vorbild: (s^2 + s A/Q + 1) / (s^2 + s/(A Q) + 1), A = sqrt(G)
    const double w0 = 2.0 * pi * freq / sampleRate;
    const double g  = std::pow (10.0, gainDb / 20.0);
    const double ag = std::sqrt (g);

    double a1 = 0.0, a2 = 0.0;
    mapPoles (1.0, 1.0 / (ag * q), 1.0, w0, a1, a2);
    const auto A = denominatorTerms (a1, a2);
    const auto p = phiAt (w0);

    // Vicanek Abschnitt 4.4: Betrag 1 bei 0 Hz, genau G bei freq und dort ein Maximum/Minimum
    const double g2 = g * g;
    const double B0 = A.t0;
    const double R1 = powerAt (A, p) * g2;
    const double R2 = (-A.t0 + A.t1 + 4.0 * (p.p0 - p.p1) * A.t2) * g2;
    const double B2 = (R1 - R2 * p.p1 - B0) / (4.0 * p.p1 * p.p1);
    const double B1 = R2 + B0 + 4.0 * (p.p1 - p.p0) * B2;

    return withNumerator (B0, B1, B2, a1, a2);
}

StageCoeffs FilterDesign::lowPass (double sampleRate, double freq, double q)
{
    // Vicanek Abschnitt 4.1: Betrag 1 bei 0 Hz und genau q bei freq
    const double w0 = 2.0 * pi * freq / sampleRate;

    double a1 = 0.0, a2 = 0.0;
    mapPoles (1.0, 1.0 / q, 1.0, w0, a1, a2);
    const auto A = denominatorTerms (a1, a2);
    const auto p = phiAt (w0);

    const double B1 = std::max (0.0, (powerAt (A, p) * q * q - A.t0 * p.p0) / p.p1);
    const double r0 = 1.0 + a1 + a2;

    StageCoeffs c;
    c.b0 = 0.5 * (r0 + std::sqrt (B1));
    c.b1 = r0 - c.b0;
    c.b2 = 0.0;
    c.a1 = a1;
    c.a2 = a2;
    return c;
}

StageCoeffs FilterDesign::highPass (double sampleRate, double freq, double q)
{
    // Vicanek Abschnitt 4.2: doppelte Nullstelle bei 0 Hz, Betrag genau q bei freq
    const double w0 = 2.0 * pi * freq / sampleRate;

    double a1 = 0.0, a2 = 0.0;
    mapPoles (1.0, 1.0 / q, 1.0, w0, a1, a2);
    const auto A = denominatorTerms (a1, a2);
    const auto p = phiAt (w0);

    const double b0 = q * std::sqrt (std::max (0.0, powerAt (A, p))) / (4.0 * p.p1);
    return { b0, -2.0 * b0, b0, a1, a2 };
}

StageCoeffs FilterDesign::firstOrderLowPass (double sampleRate, double freq)
{
    return firstOrderSection (sampleRate, freq, { 0.0, 0.0, 1.0, 0.0, 1.0, 1.0 });   // 1 / (s + 1)
}

StageCoeffs FilterDesign::firstOrderHighPass (double sampleRate, double freq)
{
    return firstOrderSection (sampleRate, freq, { 0.0, 1.0, 0.0, 0.0, 1.0, 1.0 });   // s / (s + 1)
}

void FilterDesign::addShelf (BandStages& result, double sampleRate, double freq, double gainDb,
                             int order, double q, bool highShelf)
{
    order = juce::jlimit (1, 2 * maxStages, order);
    const bool flat = juce::exactlyEqual (gainDb, 0.0);

    // Pol-/Nullstellenradien (normiert auf freq): der Gain verteilt sich symmetrisch darum
    const double g  = std::pow (10.0, gainDb / 20.0);
    const double rz = std::pow (g, 1.0 / (2.0 * order));
    const double rp = 1.0 / rz;

    // Low Shelf: (s + rz)/(s + rp) und (s^2 + d rz s + rz^2)/(s^2 + d rp s + rp^2).
    // High Shelf: gespiegelt um freq (s -> 1/s).
    if (order % 2 == 1)
        result.add (flat ? StageCoeffs()
                         : firstOrderSection (sampleRate, freq, highShelf ? Section { 0.0, rz, 1.0, 0.0, rp, 1.0 }
                                                                          : Section { 0.0, 1.0, rz, 0.0, 1.0, rp }));

    for (int m = 1; m <= order / 2; ++m)
    {
        const double d = shelfDamping (m, order, q);

        result.add (flat ? StageCoeffs()
                         : shelfSection (sampleRate, freq, highShelf ? Section { rz * rz, d * rz, 1.0, rp * rp, d * rp, 1.0 }
                                                                     : Section { 1.0, d * rz, rz * rz, 1.0, d * rp, rp * rp }));
    }
}

void FilterDesign::addCut (BandStages& result, double sampleRate, double freq, int order, double resoFactor, bool highPass)
{
    order = juce::jlimit (1, 2 * maxStages, order);

    if (order % 2 == 1)
        result.add (highPass ? firstOrderHighPass (sampleRate, freq) : firstOrderLowPass (sampleRate, freq));

    for (int k = 0; k < order / 2; ++k)
    {
        double stageQ = butterworthQ (k, order);

        // Der Reso-Regler wirkt auf die Stufe mit der staerksten Resonanz
        if (k == 0)
            stageQ *= resoFactor;

        result.add (highPass ? FilterDesign::highPass (sampleRate, freq, stageQ)
                             : FilterDesign::lowPass  (sampleRate, freq, stageQ));
    }
}

//==============================================================================
double FilterDesign::analogPeakMagnitude (double frequency, double freq, double q, double gainDb)
{
    const double ag = std::pow (10.0, gainDb / 40.0);
    const double x = frequency / freq;
    return std::sqrt (magnitudeSquared ({ 1.0, ag / q, 1.0, 1.0, 1.0 / (ag * q), 1.0 }, x));
}

double FilterDesign::analogShelfMagnitude (double frequency, double freq, double gainDb, int order, double q, bool highShelf)
{
    order = juce::jlimit (1, 2 * maxStages, order);
    const double g  = std::pow (10.0, gainDb / 20.0);
    const double rz = std::pow (g, 1.0 / (2.0 * order));
    const double rp = 1.0 / rz;
    const double x  = highShelf ? freq / frequency : frequency / freq;   // High Shelf: s -> 1/s

    double m2 = 1.0;

    if (order % 2 == 1)
        m2 *= magnitudeSquared ({ 0.0, 1.0, rz, 0.0, 1.0, rp }, x);

    for (int m = 1; m <= order / 2; ++m)
    {
        const double d = shelfDamping (m, order, q);
        m2 *= magnitudeSquared ({ 1.0, d * rz, rz * rz, 1.0, d * rp, rp * rp }, x);
    }

    return std::sqrt (m2);
}

double FilterDesign::analogCutMagnitude (double frequency, double freq, int order, double resoFactor, bool highPass)
{
    order = juce::jlimit (1, 2 * maxStages, order);
    const double x = frequency / freq;
    double m2 = 1.0;

    if (order % 2 == 1)
        m2 *= magnitudeSquared (highPass ? Section { 0.0, 1.0, 0.0, 0.0, 1.0, 1.0 } : Section { 0.0, 0.0, 1.0, 0.0, 1.0, 1.0 }, x);

    for (int k = 0; k < order / 2; ++k)
    {
        const double sq = butterworthQ (k, order) * (k == 0 ? resoFactor : 1.0);
        m2 *= magnitudeSquared (highPass ? Section { 1.0, 0.0, 0.0, 1.0, 1.0 / sq, 1.0 } : Section { 0.0, 0.0, 1.0, 1.0, 1.0 / sq, 1.0 }, x);
    }

    return std::sqrt (m2);
}
