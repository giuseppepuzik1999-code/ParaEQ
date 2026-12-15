# EQT

Ein parametrischer **EQ mit bis zu 16 dynamischen Bändern** als VST3-Plugin (plus Standalone-App),
gebaut mit JUCE 8.

![EQT](docs/screenshot.png)

> **Neuer Name:** Das Plugin hieß früher **ParaEQ** und heißt jetzt **EQT**. Alte FL-Projekte laden weiter
> (die interne Plugin-Kennung ist gleich geblieben). Nach dem ersten Bauen mit dem neuen Namen:
> die alte `ParaEQ.vst3` in `C:\Program Files\Common Files\VST3` löschen (macht `Bauen.bat` automatisch)
> und in FL Studio einmal neu scannen (Abschnitt 5). Das Repo und der Ordner `C:\Dev\ParaEQ` heißen weiter ParaEQ.

**Was er kann (Version 0.17.0):**

> **Neu in 0.17.0:** Die **LFO-Regler** (Rate bzw. Notenwert, Amount, Phase) lassen sich jetzt selbst
> modulieren: einen anderen LFO oder ein Makro per Drag & Drop auf den Regler ziehen (beim Ziehen über
> einen LFO-Reiter schaltet das LFO-Feld um), Tiefe per Rechtsklick. Jedes **Makro** hat außerdem
> einen kleinen **Amount-Regler** (-100 bis +100 %, 0 = aus), der die Wirkung des Makros auf allen
> Zielen gemeinsam skaliert. Alte Projekte laden weiter.

> **Neu in 0.16.0:** Das Plugin heißt jetzt **EQT** (statt ParaEQ). Neu sind eine **Makro-Leiste**
> ganz unten (4 Makros, per Drag & Drop auf Regler ziehen, Tiefe per Rechtsklick) und **wählbare
> RTA-Stile** im Analyzer (Feld „RTA …“ unten rechts: Linie, Fläche, Farbverlauf, Terz-Balken, LED,
> Spektrogramm, dazu Neigung, Glättung, Bereich und Peak-Hold). Das Fenster ist etwas höher.
> **Wichtig nach dem Bauen:** die alte `ParaEQ.vst3` in `C:\Program Files\Common Files\VST3` löschen
> (macht `Bauen.bat` automatisch) und in FL Studio einmal **neu scannen**. Alte Projekte laden weiter.

> **Neu in 0.15.0 (Klang-Update):** Filter klingen jetzt wie ihr analoges Vorbild, auch in den Höhen,
> Drehen/Automation/LFO knacken nicht mehr, Low Cut und High Cut sind beim Einfügen aus.
> **Achtung bei alten Projekten:** Bänder in den Höhen (über ca. 5 kHz) und steile Shelves klingen
> etwas anders als vorher. Low Cut / High Cut bleiben so, wie sie gespeichert wurden.

- **Neue Oberfläche (seit 0.14.0)**: schwarzer Hintergrund, hellgraue Felder für die Regler, klare
  eckige Kanten. Unter dem großen Analyzer liegt die **Bandleiste** (LC, alle Bänder, „+ Band“, HC):
  Klick auf ein Feld wählt das Band, das **leuchtende Kästchen** darin schaltet es ein/aus,
  Rechtsklick = Menü (ein/aus, entfernen). Darunter gibt es nur noch **einen Parameterbereich für
  das ausgewählte Band** (wie bei Waves F6) mit großen Reglern: **Filter** (Freq, Gain, Q, Order,
  Typ, Entfernen), **Dynamik** (Spectral, Sidechain-Quelle, Thresh, Range, Attack, Release und eine
  Anzeige für Gain-Änderung und Pegel mit Threshold-Strich) und **LFO**. Jede Gruppe hat ihre
  Akzentfarbe als Oberkante. Auswahlfelder wie „‹ Peak ›“ oder „‹ Sinus ›“ schalten mit dem
  **Mausrad** um, ohne aufzuklappen (Klick öffnet weiterhin die Liste). Schalter sind leuchtende
  Kästchen statt Häkchen. „OUT“ (Ausgangspegel) steht oben rechts: ziehen oder Mausrad,
  Doppelklick = 0 dB.

- **Mehrere EQs in Reihe** (bis zu 4) in einer Plugin-Instanz: Reiter oben über dem Analyzer
  („EQ 1“, „EQ 2“ …). Klick auf einen Reiter zeigt diesen EQ, „+ EQ“ hängt einen neuen an (startet
  neutral, ohne Low/High Cut), das „×“ im gewählten Reiter entfernt ihn. Der Punkt links im Reiter
  (leuchtendes Kästchen) schaltet den ganzen EQ an/aus (Bypass). Rechtsklick auf einen Reiter: Duplizieren, nach
  vorne/hinten schieben, entfernen. Das Signal läuft von links nach rechts durch alle EQs, danach
  kommt der Output-Regler. Der Analyzer zeigt Pre/Post des gerade gewählten EQs. Latenz durch
  Spectral-Bänder in mehreren EQs wird zusammengezählt. Alte Projekte laden mit einem EQ
- **Node- oder Range-Modus pro EQ** (Umschalter „Node | Range“ rechts neben den Reitern, oder
  Rechtsklick auf den Reiter). Im Range-Modus ist das Spektrum lückenlos in Frequenzbereiche
  aufgeteilt (wie bei einem Multiband-Effekt): Die senkrechten Linien im Analyzer sind die Grenzen
  und lassen sich mit der Maus verschieben, die waagerechte Linie eines Bereichs zieht man hoch
  oder runter (Gain). Doppelklick in einen Bereich teilt ihn an dieser Stelle (der neue Bereich
  übernimmt den Gain, der Klang bleibt gleich). Jeder Bereich hat dieselben Regler wie ein Band
  (Gain, Thresh/Range/Attack/Release, Spectral), „Ab“ ist seine untere Grenze. Der Knopf
  **„Smooth“** macht den Übergang zu den Nachbarbereichen weich (6 statt ca. 24 dB/Oktave),
  im Analyzer ist die Grenze dann gestrichelt. Gleicher Gain in allen Bereichen = exakt flach.
  Beim Wechsel in den Range-Modus werden Low Cut und High Cut ausgeschaltet (lassen sich wieder
  einschalten). Sind sie an, sieht man sie in der Kurve, der weggeschnittene Bereich ist abgedunkelt

- Bänder hinzufügen und entfernen (bis zu 16): Knopf „+ Band“, Doppelklick auf eine freie
  Stelle im Analyzer oder Rechtsklick → „Band hier hinzufügen“. Entfernen mit „Entfernen“ im
  Filter-Feld, Rechtsklick auf das Feld in der Bandleiste oder Rechtsklick auf den Punkt → „Band entfernen“. Start: 3 Bänder
  (Low Shelf 100 Hz, Peak 1 kHz, High Shelf 8 kHz).
- Bandtypen: Peak, Low Shelf, High Shelf, Low Cut (Hochpass), High Cut (Tiefpass), Filter-Ordnung (Steilheit) per Drehregler.
  Jedes Band kann ein Hoch- oder Tiefpass sein (Typ-Auswahl oder Rechtsklick > Typ), zusätzlich zu den festen Low/High-Cut-Filtern.
- **Low Cut und High Cut** sind feste, eigene Filter (ganz links/rechts, Punkte „LC“/„HC“),
  Voreinstellung 20 Hz / 20 kHz, beim Einfügen des Plugins ausgeschaltet. Alte Projekte laden weiter und klingen gleich: ein Band, das dort
  Low Cut oder High Cut war, wird automatisch zum festen Filter
- **Klang (seit 0.15.0):** Alle Filter folgen ihrem analogen Vorbild bis in die Höhen (kein „Stauchen“ der Kurve kurz
  vor 20 kHz wie bei einfachen Digital-EQs), die Steilheit der Shelves (6 bis 96 dB/Okt) wirkt wirklich,
  Low/High Cut sind Butterworth (−3 dB bei der Grenzfrequenz). Q ist wie bei den meisten Digital-EQs
  definiert (RBJ: Bandbreite bei halbem Gain); andere EQs können dieselbe Zahl anders meinen.
  Drehen, Automation und LFO gleiten ohne Knacken oder Zirpen, Umschalten (Band an/aus, Typ,
  Steilheit, EQ an/aus, Node/Range) wird kurz übergeblendet, unabhängig von der Puffergröße.
  Grundeinstellung = Signal bitgenau unverändert
- Dynamischer EQ pro Band: Threshold (bis -80 dBFS), Range (-36 bis +36 dB), Attack und Release
- **Spectral-Modus** pro Band (Knopf „Spectral“ oben im Dynamik-Feld): Statt das ganze Band zu
  regeln, werden nur die einzelnen Frequenzen im Band abgesenkt (oder angehoben), die den
  Threshold überschreiten. Der Rest des Bands bleibt unberührt. Gut für wandernde
  Resonanzen. Bringt ca. 43 ms Latenz, die FL Studio automatisch ausgleicht (beim Umschalten während
  der Wiedergabe wird der Ausgang dafür kurz aus- und wieder eingeblendet). Grenze im Bass:
  Das Spektrum ist in ca. 23-Hz-Schritte aufgeteilt (bei 44,1/48 kHz), unter ca. 100 Hz ist
  Spectral deshalb ungenauer (ein lauter Ton wird etwa 10 statt 12 dB abgesenkt, sehr nahe
  Nachbartöne werden etwas mitgeregelt)
- Analyzer mit Pre/Post-Anzeige (Klick auf die Legende), Log/Lin-Frequenzachse
- **RTA-Stile**: Unten rechts im Analyzer steht das Feld „RTA“ mit dem Namen des Stils. Mausrad über
  dem Feld schaltet durch die Stile, ein Klick öffnet das Menü mit allen Optionen. Stile: **Standard**
  (Linie + leichte Fläche, wie bisher), **Linie** (nur Kontur mit Leuchten), **Fläche** (kräftige Fläche
  mit Verlauf), **Farbverlauf** (Farbe nach Pegel, laut = gelb), **Terz-Balken** (31 Balken in
  Terzbändern wie ein Hardware-RTA, rosa Rauschen erscheint flach), **LED** (Segment-Balken in
  1/6 Oktave, grün/gelb/rot) und **Spektrogramm** (Verlauf der letzten Sekunden als Farbbild, neueste
  Zeile oben). Im Menü außerdem: **Geschwindigkeit** (Schnell/Mittel/Langsam), **Neigung** (0/3/4.5/6 dB
  pro Oktave um 1 kHz, damit ein Mix waagerecht aussieht), **Glättung** (Aus, 1/12, 1/6, 1/3 Oktave),
  **Bereich** (60/90/120 dB) und **Peak-Hold** (auch per Knopf „Peak“ neben dem Feld: hält die
  Spitzen und lässt sie langsam fallen). Alles wird mit dem Projekt gespeichert.

  ![RTA-Stile](docs/screenshot_rta_stile.png)
- **Zoom im Analyzer**: Knopf „Zoom“ unten links im Analyzer schaltet ihn ein/aus. Ist er an,
  zoomt das Mausrad (über einer freien Stelle) in die Frequenzachse, Ziehen verschiebt den
  Ausschnitt, „1:1“ zeigt wieder alles. Ausschalten zeigt den ganzen Bereich, der Ausschnitt
  bleibt fürs nächste Einschalten gespeichert (auch im Projekt)
- Doppelklick auf einen Regler setzt ihn zurück
- Doppelklick auf einen Punkt im Analyzer schaltet das Band ein oder aus
- Die Threshold-Anzeige („T“ + Pegelbalken) erscheint nur beim ausgewählten Band
- Fenster in der Größe veränderbar (60 % bis 200 %): an der Ecke unten rechts ziehen.
  Alles wächst mit, die Größe wird im Projekt gespeichert
- **Instanzen-Menü** (oben links): zeigt alle EQT-Instanzen im Projekt (mit Spurname, falls
  die DAW ihn mitteilt, sonst „EQT 1, 2 …“). Ein Klick öffnet die Instanz zum Bearbeiten im
  selben Fenster, „Zurück zu …“ führt zur eigenen. Doppelklick auf den Namen = umbenennen.
  **Vergleich**: alle Instanzen untereinander mit Spektrum und EQ-Kurve; Reihenfolge per Pfeilen
  oder „Nach Name sortieren“, das leuchtende Kästchen blendet Instanzen aus und wieder ein. Hat eine Instanz mehrere
  EQs, wählt man in ihrer Zeile „Alle“ (Summe, dazu jeder EQ als farbige Linie) oder einen
  einzelnen EQ (Spektrum direkt nach diesem EQ und seine Kurve); „Öffnen“ zeigt dann genau diesen
  EQ. Name, Reihenfolge und
  Ausblenden werden im Projekt gespeichert. Hinweis: Instanzen, die in FL Studio „gebridged“ bzw. in
  einem eigenen Prozess laufen, erscheinen nicht in der Liste.
- **Sidechain zwischen Instanzen** (im Vergleich per Rechtsklick-Ziehen, siehe unten). Beispiel:
  Band 4 im EQ auf dem Bass reagiert auf Band 4 (60 Hz) im EQ auf der Kick. Threshold, Range,
  Attack und Release des Bass-Bands gelten wie immer, nur der Pegel kommt von der Kick. Hat das
  Band noch keine Dynamik, werden Range −6 dB und Threshold −30 dBFS vorgeschlagen. Die
  Verbindung erscheint als orange Linie, das Band zeigt „SC“ und wird im Projekt gespeichert.
  Grenzen: rechnet die DAW die Kick-Spur nach der Bass-Spur, kommt der Pegel einen Audio-Puffer
  später an (bei 512 Samples ca. 11 ms). Gebridgte Instanzen bzw. eigene Prozesse gehen nicht.
  Mit **Spectral** reagiert das Band pro Frequenz auf die Quelle: Nur die Frequenzen, die im
  Quell-Band gerade laut sind, werden abgesenkt (z. B. nur der Grundton der Kick im Bass), das
  Band zeigt dann „SC SPEC“.
  So verbindet man: **Rechtsklick auf ein Band halten und auf ein Band einer
  anderen Instanz (oder eines anderen EQs) ziehen**. Gezogen wird von der Quelle zum Ziel, also von
  der Kick zum Bass. Die orange Linie zeigt mit wandernden Pfeilen, in welche Richtung das Signal
  läuft (Quelle → Ziel). Rechtsklick ohne Ziehen: Menü mit „Sidechain trennen“. Im Plugin-Fenster
  zeigt das Dynamik-Feld die Quelle („Sidechain: Kick · Band 4“), ein Klick darauf trennt sie.
- **Bänder im Vergleich bearbeiten**: Bänder per Drag and Drop im Spektrum verschieben wie im
  normalen Fenster (Punkte frei, Low/High Cut nur die Frequenz, im Range-Modus Bereiche im Gain und
  die Grenzen dazwischen seitlich). Ein Klick auf ein Band zeigt **unten ein Feld mit allen Reglern**
  dieses Bands (Freq, Gain, Q, Order, Typ, Thresh, Range, Attack, Release, Spectral; Doppelklick =
  Standardwert, Wert auch eintippbar), oben steht, welches Band es ist (Instanz › EQ › Band).
  „Öffnen“ zeigt die Instanz im Fenster. Hat das Band eine
  Sidechain-Quelle, übernimmt **„Freq. der Quelle“** die Frequenz des Quell-Bands (z. B. 60 Hz von
  der Kick). Klick auf eine freie Stelle oder „×“ hebt die Auswahl auf.

  ![Vergleich](docs/screenshot_vergleich.png)

- **Vergleich: Farben, Sidechain-Linien, Master-RTA**: Punkte und Bereiche im Vergleich haben die
  Farbe ihres EQs (wie die Reiter „EQ 1“, „EQ 2“ …). Eine Sidechain-Linie erscheint nur, wenn
  mindestens einer der beiden beteiligten EQs angezeigt wird (Instanz eingeblendet und der EQ über
  „Alle“ bzw. seinen Knopf gewählt). Ist nur ein Ende zu sehen, ist die Linie blass und das andere
  Ende ein gestrichelter Ring. Oben zeigt ein kleiner **Master-RTA** die Summe aller eingeblendeten
  Instanzen (weiß) und jede Instanz dünn in ihrer Farbe – nur zum Ansehen, abschaltbar mit dem
  Kästchen „Master-RTA“.

  ![Vergleich mit Master-RTA](docs/screenshot_vergleich_master.png)

- **LFO-Modulation**: 4 LFOs pro Instanz (Feld rechts unten, Reiter „1 2 3 4“). Wellenformen
  Sinus, Dreieck, Säge auf/ab, Rechteck, Sample & Hold, Zufall weich. Geschwindigkeit wahlweise
  **frei in Hz** (0,02–30 Hz) oder mit **„Sync“ im Tempo der DAW** (8 Takte bis 1/64, auch
  punktiert „.“ und Triolen „T“; läuft die DAW, sitzt der LFO fest im Taktraster). „Phase“
  verschiebt den Startpunkt. **Amount** (neben Rate) stellt ein, wie stark der LFO alle Regler
  bewegt, denen er zugewiesen ist: 0 = aus, negativ = gegenläufig, 100 % = ±50 % des Reglerwegs.
  **Zuweisen per Drag & Drop** (wie in Serum): den kleinen Griff oben rechts im LFO-Feld
  (Pfeilkreuz mit LFO-Nummer) auf einen Regler ziehen – Freq, Gain, Q, Thresh, Range
  (Low/High Cut: Freq, Reso). Beim Ziehen leuchten alle möglichen Ziele auf. Jeder Regler kann
  einen eigenen LFO haben, auch innerhalb eines Bands. **Rechtsklick auf einen modulierten
  Regler** = Modulation entfernen oder auf einen anderen LFO umstellen. Alte Projekte behalten
  ihre bisherigen Tiefen (Amount steht dort auf 100 %). Die Regler selbst bleiben stehen (Automation bleibt unberührt), um
  jeden modulierten Regler läuft ein farbiger Ring mit dem Bereich und der momentanen Position;
  im Analyzer bewegt sich die Kurve mit (eingestellte Kurve gestrichelt) und ein Ring in der
  LFO-Farbe zeigt, wo der Punkt gerade ist. Range per LFO wirkt auch, wenn Range auf „Off“ steht. Auch im Vergleich bewegen sich
  die Kurven mit der Modulation.

  ![LFO-Modulation](docs/screenshot_lfo.png)

  ![LFO per Drag & Drop](docs/screenshot_lfo_dragdrop.png)

  **Die LFO-Regler sind selbst modulierbar**: **Rate** (im Sync-Modus der Notenwert, springt
  dann in Notenwert-Stufen), **Amount** und **Phase** eines LFOs lassen sich genauso per
  Drag & Drop von einem *anderen* LFO oder einem Makro bewegen. So geht's: den Griff eines LFOs
  (oder Makros) ziehen und dabei über den Reiter des Ziel-LFOs („1 2 3 4“) fahren – das LFO-Feld
  schaltet dann auf diesen LFO um –, und auf Rate, Amount oder Phase loslassen. Ein LFO kann
  sich nicht selbst modulieren (seine eigenen Regler leuchten beim Ziehen nicht auf). Ringe,
  Rechtsklick-Menü (entfernen, umstellen, bei Makros die Tiefe) und Speichern funktionieren wie
  bei den Band-Reglern. Ein synchronisierter LFO, dessen Notenwert moduliert wird, läuft frei
  (nicht mehr fest im Taktraster), damit seine Phase nicht springt.

  ![LFO-Regler moduliert](docs/screenshot_lfo_modulierbar.png)

- **Makros**: 4 Makro-Regler pro Instanz in der Leiste ganz unten (0–100 %). Wie beim LFO den
  Griff („M1“ … „M4“) auf einen Regler ziehen – Freq, Gain, Q, Thresh, Range, in jedem Band und
  jedem EQ. Ein Makro kann beliebig viele Regler gleichzeitig steuern (die Zahl „… Regler“
  neben dem Griff zeigt, wie viele). Makro auf 0 % = eingestellter Wert, auf 100 % = Wert +
  Tiefe. Die **Tiefe pro Regler** (−100 … +100 %, negativ = Gegenrichtung, Standard +50 %)
  stellt man im **Rechtsklick-Menü** des Reglers ein; dort auch entfernen oder auf ein anderes
  Makro bzw. einen LFO umstellen. **Doppelklick auf den Namen** = Makro umbenennen. Makros sind
  normale Parameter, lassen sich also in der DAW automatisieren; Namen und Zuweisungen werden
  mit dem Projekt gespeichert. Das Fenster ist dafür etwas höher (Grundgröße 1120 × 970).
  **Amount pro Makro** (kleiner Regler „AMOUNT“ rechts in jeder Makro-Zelle, −100 … +100 %,
  Standard +100 %, Doppelklick = 100 %): skaliert wie der Amount beim LFO die Wirkung des Makros
  auf *allen* Zielen zugleich – 50 % = halber Weg, „Aus“ = Makro wirkt nicht, negativ =
  Gegenrichtung. Die Tiefe pro Regler bleibt zusätzlich im Rechtsklick-Menü. Ältere Projekte
  klingen gleich (Amount dort 100 %).

  ![Makros](docs/screenshot_makros.png)

---

## Inhalt

1. [Kurz erklärt: Was ist GitHub?](#1-kurz-erklärt-was-ist-github)
2. [Einmalig: Programme installieren](#2-einmalig-programme-installieren)
3. [Die Dateien von GitHub holen](#3-die-dateien-von-github-holen)
4. [Bauen und installieren](#4-bauen-und-installieren)
5. [Testen](#5-testen)
6. [Updates holen](#6-updates-holen)
7. [Neue Änderungen von Claude übernehmen (Pull Requests)](#7-neue-änderungen-von-claude-übernehmen-pull-requests)
8. [Andere Plattformen (Mac)](#8-andere-plattformen-mac)
9. [Falls etwas schiefgeht](#9-falls-etwas-schiefgeht)

---

## 1. Kurz erklärt: Was ist GitHub?

Stell dir GitHub wie einen **Online-Ordner mit Gedächtnis** vor:

- Das **Repository** („Repo“) ist dieser Ordner. Hier liegt der gesamte Quellcode von EQT (früher ParaEQ).
- Jede Änderung wird als **Commit** gespeichert, also wie ein Speicherstand mit Beschreibung.
  Man kann jederzeit sehen, was sich wann geändert hat, und zu alten Ständen zurück.
- **main** ist der Hauptstand. Was dort liegt, ist die aktuelle Version, die du baust.
- Neue Änderungen kommen als **Pull Request** („PR“). Das ist ein Vorschlag:
  „Diese Änderungen möchte ich in main übernehmen.“ Du schaust drüber und klickst auf Übernehmen.

Dein Repo ist **privat**. Nur du (eingeloggt) kannst es sehen.

Im Repo liegt **nur der Quellcode**, nicht das fertige Plugin. Das fertige Plugin (`EQT.vst3`)
entsteht erst auf deinem Rechner, wenn du baust (Abschnitt 4). Das ist normal so.

---

## 2. Einmalig: Programme installieren

Das musst du nur ein einziges Mal machen. Falls schon installiert, überspringen.

1. **Visual Studio 2022 Community** (kostenlos): https://visualstudio.microsoft.com/de/vs/community/
   Im Installer den Haken bei **„Desktopentwicklung mit C++“** setzen. CMake ist darin schon enthalten.
2. **Git für Windows**: https://git-scm.com/download/win
   Einfach mit den Standardeinstellungen durchklicken. (Wird gebraucht, weil beim Bauen JUCE automatisch
   heruntergeladen wird.)
3. **GitHub Desktop** (empfohlen, macht Updates super einfach): https://desktop.github.com/
   Nach der Installation mit deinem GitHub-Konto anmelden („Sign in to GitHub.com“).

---

## 3. Die Dateien von GitHub holen

Es gibt zwei Wege. **Weg B (GitHub Desktop) ist der empfohlene**, weil Updates danach nur noch ein Klick sind.

### Weg A: Als ZIP herunterladen (einfach, aber Updates sind umständlicher)

1. Im Browser dein Repo öffnen: https://github.com/giuseppepuzik1999-code/ParaEQ
   (Du musst bei GitHub eingeloggt sein, weil das Repo privat ist.)
2. Oben rechts über der Dateiliste auf den grünen Button **„<> Code“** klicken.
3. Im aufklappenden Fenster ganz unten **„Download ZIP“** wählen.
4. Die Datei heißt `ParaEQ-main.zip`. Rechtsklick darauf > **„Alle extrahieren…“**, als Ziel `C:\Dev` angeben.
5. Den entstandenen Ordner `C:\Dev\ParaEQ-main` in **`ParaEQ`** umbenennen.
   Danach gibt es `C:\Dev\ParaEQ`, und direkt darin liegen `CMakeLists.txt`, `README.md` und der Ordner `Source`.
   (Falls es `C:\Dev\ParaEQ\ParaEQ-main` geworden ist: den inneren Ordner nehmen.)

### Weg B: Mit GitHub Desktop (empfohlen)

1. Falls du schon einen alten Ordner `C:\Dev\ParaEQ` hast (z. B. aus einer früheren ZIP):
   diesen Ordner **vorher löschen oder umbenennen** (z. B. in `ParaEQ_alt`). GitHub Desktop braucht
   einen leeren bzw. nicht vorhandenen Zielordner.
2. GitHub Desktop öffnen.
3. Menü **File > Clone repository…** (Datei > Repository klonen).
4. Reiter **„GitHub.com“**, in der Liste **`giuseppepuzik1999-code/ParaEQ`** anklicken.
5. Unten bei **„Local path“** eintragen: `C:\Dev\ParaEQ`
6. Auf **„Clone“** klicken. Fertig: Der Ordner `C:\Dev\ParaEQ` enthält jetzt alle Dateien
   und ist mit GitHub verbunden.

> **Wichtig bei GitHub Desktop:** Bitte keine Dateien im Ordner `C:\Dev\ParaEQ` selbst ändern.
> Dann gibt es beim Aktualisieren nie Konflikte. Der Ordner `build` wird automatisch ignoriert,
> der stört nicht.

---

## 4. Bauen und installieren

Das fertige Plugin landet automatisch in **`C:\Program Files\Common Files\VST3`**, dem Standardordner,
den FL Studio von selbst durchsucht.

### Der einfache Weg: Bauen.bat (empfohlen)

1. **FL Studio schließen** (sonst ist die alte `EQT.vst3` gesperrt und kann nicht ersetzt werden).
2. Im Explorer den Ordner **`C:\Dev\ParaEQ`** öffnen.
3. **`Bauen.bat` doppelt anklicken.**
4. Windows fragt „Möchten Sie zulassen, dass diese App Änderungen vornimmt?“ → **Ja**.
   (Admin-Rechte braucht es, weil in `C:\Program Files` geschrieben wird.)
5. Ein schwarzes Fenster öffnet sich und baut. Beim ersten Mal dauert es ein paar Minuten,
   weil JUCE heruntergeladen wird, danach meist unter einer Minute.
6. Steht am Ende **„FERTIG!“**, ist das Plugin installiert. Eine Taste drücken, das Fenster schließt sich.
   Steht dort **„Es hat leider nicht geklappt“**: Screenshot machen und an Claude schicken.

Falls Windows beim ersten Start „Der Computer wurde durch Windows geschützt“ zeigt:
auf **„Weitere Informationen“** und dann **„Trotzdem ausführen“** klicken.

### Der manuelle Weg (falls Bauen.bat nicht geht)

1. FL Studio schließen.
2. Im Startmenü nach **„Developer PowerShell for VS 2022“** suchen (gehört zu Visual Studio).
   Rechtsklick > **„Als Administrator ausführen“**.
3. Diese Befehle nacheinander eingeben, jeweils mit Enter bestätigen:

```powershell
cd C:\Dev\ParaEQ
cmake -B build
cmake --build build --config Release
```

Was passiert da?

- `cd C:\Dev\ParaEQ` wechselt in den Projektordner.
- `cmake -B build` bereitet den Build vor (sucht sich die installierte Visual-Studio-Version selbst aus).
  Beim ersten Mal wird JUCE heruntergeladen, das dauert ein paar Minuten.
- `cmake --build build --config Release` kompiliert das Plugin und kopiert es nach
  `C:\Program Files\Common Files\VST3\EQT.vst3`.

Wenn am Ende keine roten Fehlermeldungen stehen, hat es geklappt. `Bauen.bat` macht genau dasselbe,
nur automatisch.

---

## 5. Testen

### Schnelltest ohne DAW: Standalone-App

Beim Bauen entsteht zusätzlich eine eigenständige Programmversion:

```
C:\Dev\ParaEQ\build\ParaEQ_artefacts\Release\Standalone\EQT.exe
```

Doppelklick darauf. Oben links unter **„Options“** (bzw. „Audio/MIDI Settings“) Ein- und Ausgabegerät
wählen. Mit Mikrofon oder Line-In siehst du sofort den Analyzer arbeiten und kannst die Bänder ausprobieren.
(Vorsicht mit Mikrofon + Lautsprecher: Rückkopplung. Lieber Kopfhörer nehmen.)

### Test in FL Studio

1. FL Studio starten.
2. **Options > Manage plugins**.
3. Prüfen, dass `C:\Program Files\Common Files\VST3` in der Ordnerliste steht (ist normalerweise schon drin).
4. Auf **„Find more plugins“** (Scan) klicken. EQT erscheint in der Liste.
5. Im Mixer auf einen Insert-Slot klicken und **EQT** auswählen.

Gute Dinge zum Ausprobieren:

- Audio abspielen und den Analyzer beobachten (Pre/Post per Klick auf die Legende umschalten).
- Ein Band auf Peak stellen, Gain hochziehen, Frequenz durchfahren.
- Dynamik testen: bei einem Band **Range** auf z. B. -6 dB stellen und **Thresh** absenken,
  bis das Band nur bei lauten Stellen eingreift.
- Spectral testen: dasselbe Band zusätzlich auf **Spectral** schalten. Die Kurve im Analyzer
  zeigt dann einzelne „Zacken“ genau bei den lauten Frequenzen statt einer Glocke.

---

## 6. Updates holen

Wenn es eine neue Version gibt (also neue Änderungen in **main**):

### Mit GitHub Desktop (Weg B)

1. **FL Studio schließen.**
2. GitHub Desktop öffnen. Oben sollte als „Current repository“ **ParaEQ** stehen
   und als „Current branch“ **main**.
3. Oben rechts auf **„Fetch origin“** klicken. Wenn es Neues gibt, wird daraus **„Pull origin“**
   (mit einer Zahl daneben). Darauf klicken. Jetzt sind die neuen Dateien in `C:\Dev\ParaEQ`.
4. Im Ordner `C:\Dev\ParaEQ` die Datei **`Bauen.bat` doppelt anklicken** und bei der Admin-Frage **Ja** sagen
   (oder manuell wie in Abschnitt 4 beschrieben).
5. FL Studio starten. Bestehende Projekte behalten ihre Einstellungen.
   Ein Rescan ist meistens nicht nötig.

Den Ordner `build` musst du dabei **nicht** löschen, der Build geht dann viel schneller.
Nur wenn komische Fehler kommen: siehe Abschnitt 9.

### Mit ZIP (Weg A)

1. FL Studio schließen.
2. Den Ordner `C:\Dev\ParaEQ` komplett löschen.
3. Abschnitt 3 Weg A wiederholen (neue ZIP holen, entpacken, umbenennen).
4. Abschnitt 4 wiederholen (bauen).

### Welche Version habe ich?

Auf der GitHub-Seite des Repos steht über der Dateiliste der letzte Commit mit Datum.
Mit Klick auf **„… Commits“** siehst du die ganze Liste aller Änderungen.
In GitHub Desktop siehst du das im Reiter **„History“**.

---

## 7. Neue Änderungen von Claude übernehmen (Pull Requests)

Neue Änderungen am Plugin kommen als **Pull Request** in dieses Repo. So übernimmst du sie nach main:

1. Repo im Browser öffnen, oben auf den Reiter **„Pull requests“** klicken.
2. Den neuen PR anklicken. Unter **„Files changed“** siehst du, was geändert wurde (musst du nicht verstehen).
3. Ganz unten auf den grünen Button **„Merge pull request“** und dann **„Confirm merge“** klicken.
4. Fertig, die Änderungen sind jetzt in main. Danach wie in Abschnitt 6 das Update holen und bauen.

Du willst eine Änderung erst **testen, bevor** du sie übernimmst? In GitHub Desktop oben bei
**„Current branch“** den Branch des PRs auswählen (er beginnt mit `claude/`), bauen und testen.
Danach wieder auf **main** zurückschalten.

### Fertige Dateien herunterladen (automatische Builds)

Bei jedem Pull Request und jeder Änderung in main baut GitHub das Plugin automatisch für **Windows**
und lässt die Tests laufen (das nennt sich „GitHub Actions“). So findest du die fertigen Dateien:

1. Repo im Browser öffnen, oben auf den Reiter **„Actions“** klicken.
2. Links **„Bauen und Testen“** wählen, dann den obersten Lauf anklicken
   (grüner Haken ✓ = alles gebaut und Tests bestanden, rotes ✗ = Fehler).
3. Ganz nach unten scrollen zu **„Artifacts“**. Dort liegen
   `EQT-<Version>-Windows-…` als ZIP zum Herunterladen.
4. ZIP entpacken. Darin ist eine `LIESMICH.txt`, die erklärt, wohin die Dateien kopiert werden.

Bei einem Pull Request geht es auch direkt: unten im PR bei den Checks auf **„Details“** klicken, dann
oben links **„Summary“**. Die Downloads werden nach 14 Tagen automatisch gelöscht.
Wenn ein Lauf rot ist, den Lauf anklicken: Dort steht, welcher Schritt fehlgeschlagen ist.

---

## 8. Andere Plattformen (Mac)

Der Code ist plattformunabhängig. Auf einem Mac geht es so:

1. **Xcode** aus dem App Store installieren, einmal starten. Dann im Terminal:
   `xcode-select --install`
2. **CMake** installieren: https://cmake.org/download/ (oder `brew install cmake`).
3. Dateien holen wie in Abschnitt 3 (GitHub Desktop gibt es auch für Mac). Zum Beispiel nach `~/Dev/ParaEQ`.
4. Im **Terminal** (kein Admin nötig):

```bash
cd ~/Dev/ParaEQ
cmake -B build
cmake --build build --config Release
```

Das Plugin wird automatisch nach `~/Library/Audio/Plug-Ins/VST3/EQT.vst3` kopiert, die Standalone-App
liegt unter `build/ParaEQ_artefacts/Release/Standalone/EQT.app`.
Auf dem Mac wird zusätzlich eine **Audio Unit** (für Logic und GarageBand) gebaut und nach
`~/Library/Audio/Plug-Ins/Components/EQT.component` kopiert.

---

## 9. Falls etwas schiefgeht

- **„cmake“ wird nicht gefunden**: Du bist in der normalen PowerShell statt in der
  „Developer PowerShell for VS 2022“.
- **„Zugriff verweigert“ beim Kopieren nach `Common Files\VST3`**: PowerShell nicht als Administrator gestartet,
  oder FL Studio läuft noch und hält die alte Datei fest. Beides prüfen und den Build-Befehl wiederholen.
- **Komische Fehler beim Bauen, besonders nach einem Update**: den Ordner `build` in `C:\Dev\ParaEQ`
  im Explorer löschen und `Bauen.bat` nochmal starten. Oder manuell in der Developer PowerShell:

```powershell
cd C:\Dev\ParaEQ
Remove-Item -Recurse -Force build
cmake -B build
cmake --build build --config Release
```

- **Plugin erscheint doppelt in FL Studio**: Es liegt noch eine alte Version in
  `C:\Program Files\Common Files\VST3`. Dort `Eight Band EQ.vst3` oder `Six Band EQ.vst3` löschen
  (FL Studio vorher schließen) und neu scannen.
- **GitHub Desktop sagt beim Pull etwas von Konflikten / „changes“**: Du hast vermutlich eine Datei im Ordner
  geändert. Links in der Liste Rechtsklick auf die Änderungen > **„Discard all changes“**, dann nochmal Pull.
- **Fehlermeldung, die du nicht verstehst**: Den Text aus der PowerShell kopieren (markieren, Rechtsklick)
  und an Claude schicken.

---

## Für Entwickler: Projektaufbau

```
ParaEQ/
├─ Bauen.bat                   Doppelklick: baut und installiert das Plugin (Windows)
├─ CMakeLists.txt              Build-Konfiguration (JUCE 8.0.4 wird per FetchContent geholt)
├─ Source/
│  ├─ PluginProcessor.h/.cpp   DSP: Biquads, dynamischer EQ, Glätten/Überblenden, Parameter
│  ├─ FilterDesign.h/.cpp      Filterentwurf analog-genau (Peak, Shelves, Cuts)
│  ├─ PluginEditor.h/.cpp      Oberfläche: Bandleiste, Felder Filter/Dynamik/LFO
│  ├─ LfoPanel.h/.cpp          LFO-Feld, Ringe an modulierten Reglern
│  ├─ MacroPanel.h/.cpp        Makro-Leiste (4 Makros, Griffe zum Ziehen)
│  ├─ ParaLookAndFeel.h/.cpp   Aussehen: Farben, Drehregler, leuchtende Kästchen
│  └─ AnalyzerComponent.h/.cpp Analyzer, EQ-Kurve, Knoten zum Ziehen
└─ docs/                       Screenshots
```

Formate: VST3 und Standalone (auf dem Mac zusätzlich AU). `PLUGIN_CODE Eq06` bleibt bewusst gleich, damit bestehende Projekte
neue Versionen laden.

**Tests und CI:** `tests/ParaEQTests.cpp` prüft den DSP-Code ohne DAW (Frequenzgang von Peak/Cut/Output,
Dynamik, Stabilität mit zufälligen Einstellungen und Automation bei 44,1 bis 192 kHz, Mono, Speichern/Laden,
Öffnen der Oberfläche). Die Gruppe „ParaEQ Klang“ misst den Filterentwurf gegen das analoge Vorbild,
Knacken und Zirpen bei Änderungen und die Unabhängigkeit von der Puffergröße; nur sie: `ParaEQTests Klang`.
Lokal ausführen:

```
cmake -B build -DPARAEQ_BUILD_TESTS=ON -DPARAEQ_COPY_PLUGIN=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

`.github/workflows/build.yml` baut bei Push auf main, bei Pull Requests und von Hand („Run workflow“) auf
Windows, führt die Tests und [pluginval](https://github.com/Tracktion/pluginval)
(Strictness 5) aus und lädt die Ergebnisse als Artifacts hoch.
