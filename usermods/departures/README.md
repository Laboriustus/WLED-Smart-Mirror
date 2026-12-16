# Abfahrten (departures)

WLED-Effekt **„Abfahrten“** für eine 64x64-HUB75-Matrix (ESP32-S3 mit PSRAM).

- Live-Abfahrten mit Echtzeit für bis zu 4 Haltestellen, **je Haltestelle eine Seite**
  (Seitenwechsel mit Überblendung, Punkte unten zeigen die aktuelle Seite)
- Kopfzeile: Name der Haltestelle (läuft durch, wenn er zu lang ist) und Uhrzeit (MEZ/MESZ)
- darunter bis zu 6 Abfahrten: `[Linie]  Ziel  Minuten`
  - Linienfeld farbig nach Verkehrsmittel: weiß = Fernverkehr (ICE, IC, THA …), rot = Regionalzug
    (RE/RB), grün = S-Bahn, blau = Straßenbahn/U-Bahn, violett = Bus, orange = Schienenersatzverkehr
  - Minuten bis zur Abfahrt, mit Verspätung eingerechnet. Farbe = Verspätung:
    grün pünktlich (< 2 min), gelb 2–4 min, orange 5–9 min, rot ab 10 min, grau = keine Echtzeitdaten
  - `0` pulsiert: fährt jetzt
  - Ausfall: rotes `X` und „Ziel – FÄLLT AUS“
  - lange Ziele laufen langsam hin und her; der Ortsname der Haltestelle wird weggelassen
    („Aachen, Waldfriedhof“ → „WALDFRIEDHOF“), „Hauptbahnhof“ → „HBF“

Daten: EFA-Fahrplanauskunft unter `efa.vrr.de` (DELFI-Daten, deutschlandweit, alle Verkehrsmittel,
ohne API-Schlüssel, HTTPS). Abrufe laufen nur, solange der Effekt angezeigt wird.

## Einstellungen (Einstellungen → Usermods → Departures)

| Feld | Bedeutung |
|---|---|
| `stop1` … `stop4` | Haltestelle je Seite, so wie man sie in einer Fahrplanauskunft eintippen würde (`Aachen Hbf`, `Aachen Bushof`, `Ponttor`). Leer = Seite aus. Zwei Haltestellen mit `+` auf **einer** Seite zusammenfassen: `Aachen Hbf + Aachen Hauptbahnhof Bus` (am Hbf halten Züge und Busse an getrennten Haltestellen). Eine EFA-ID wie `de:05334:1008` geht auch. |
| `lines1` … `lines4` | Welche Linien auf der Seite erscheinen. Leer = alle. Komma-getrennt, Groß-/Kleinschreibung und Leerzeichen egal: `RE1, RE18, Bus 3A`. Gruppen: `Bus`, `Zug` (alle Züge), `S-Bahn`, `Regio`, `Fern`, `Tram`, `SEV`. Platzhalter: `RE*` = alle RE-Linien. Ausschluss mit Minus: `Zug, -RB20` = alle Züge außer RB20; nur `-RB20` = alles außer RB20. |
| `walkMinutes` | Fußweg zur Haltestelle: Abfahrten in weniger Minuten werden ausgeblendet |
| `updateSeconds` | Abrufintervall (Standard 60 s, mindestens 30 s) |
| `pageSeconds` | Anzeigedauer je Seite |
| `german` | deutsche Texte |
| `mirror` | Spiegel-Modus: Hintergrund zum Rand hin weich ausblenden |

Unter **Info** steht für jede Seite die gefundene Haltestelle und die Zahl der passenden Abfahrten,
z. B. `AACHEN HBF: 16 | AACHEN HBF (BUS): 16`. So sieht man, ob die Eingabe richtig erkannt wurde.

Diagnose: `http://<wled>/abfahrten.rgb` liefert das aktuelle Bild als rohe RGB-Daten (64x64x3).
