# Uhr (watchface)

WLED-Effekt **„Uhr“** für eine 64x64-HUB75-Matrix (ESP32-S3), gestaltet wie der Sperrbildschirm
eines iPhones:

- oben das **Datum**, z. B. `SA. 12. DEZEMBER` (wird automatisch gekürzt, wenn es zu breit wäre)
- in der Mitte die **Uhrzeit** in der 3x5-Pixelschrift der anderen Effekte (dreifach vergrößert), mit leichtem
  Farbverlauf und Schatten
- darunter der **nächste Sonnenaufgang (↑) bzw. Sonnenuntergang (↓)**
- Hintergrund: ein Himmelsverlauf mit zwei langsam wandernden Lichtflecken, zum Rand hin
  ausgeblendet (Spiegel-Modus wie bei den anderen Effekten)

Die Uhrzeit kommt per NTP von WLED, angezeigt wird deutsche Ortszeit (MEZ/MESZ). Netzwerkabrufe
gibt es keine.

## Farben nach Tageszeit

Die Farben folgen dem **Sonnenstand** am Ort aus *Einstellungen → Zeit & Makros* (Breite/Länge)
und gehen fließend ineinander über:

| Sonnenhöhe | Stimmung |
|---|---|
| unter −12° | Nacht: fast schwarz, kühles Blauweiß |
| −12° bis −4° | blaue Stunde: Indigo und Violett |
| −4° bis +3° | Morgendämmerung (rosa/pfirsich) bzw. Abenddämmerung (rot/orange) |
| +3° bis +12° | goldene Stunde: warmes Gold, morgens mit Himmelblau, abends mit Rosé |
| über +12° | Tag: klares Blau, weiße Ziffern |

## Lichtsensor

Der Effekt nutzt den Messwert des Usermods **LDR AutoBrightness** (oder einen eigenen Pin, siehe
`ldrPin`):

- **heller Raum**: kräftigerer Hintergrund
- **dunkler Raum**: dunklerer Hintergrund, nachts zusätzlich wärmere Farben (wie *Night Shift*)
- **sehr dunkel** (Wert unter `nightLdr`): roter **Nachtmodus** wie *StandBy* am iPhone:
  schwarzer Hintergrund, gedämpft rote Ziffern, damit das Licht nachts nicht blendet

Ist der Usermod **Spiegelsteuerung** (`mirror_control`) eingebunden, kommt der Nachtmodus
stattdessen aus dessen Zeitfenster (z. B. 22:00–06:30); `nightLdr` wird dann nicht verwendet.

Der aktuelle Sensorwert steht auf der Info-Seite unter „LDR Sensor (Rohwert)“, die gewählte
Stimmung unter „Uhr“.

## Einstellungen (Einstellungen → Usermods → Watchface)

| Feld | Standard | Bedeutung |
|---|---|---|
| german | an | deutsche Wochentage und Monate |
| mirror | an | Hintergrund zum Rand hin ausblenden |
| showSun | an | nächsten Sonnenauf-/untergang anzeigen |
| nightLdr | 30 | Sensor-Rohwert (0–4095), darunter roter Nachtmodus; 0 = nie |
| ldrPin | −1 | −1 = Wert vom Usermod LDR AutoBrightness; sonst eigener ADC-Pin |

## Diagnose

- `http://<ip>/uhr.rgb` liefert das aktuelle Bild als rohe RGB-Daten (64×64×3 Byte).
- `http://<ip>/uhr.rgb?utc=<Unix-Zeit>` gibt eine Uhrzeit vor (`utc=0` = echte Zeit),
  `?ldr=<0..4095>` einen Lichtwert (`ldr=-1` = Sensor). So lassen sich alle Tageszeiten prüfen.

Einbinden: `watchface` in `custom_usermods` eintragen (siehe `platformio_override.ini`).
Der Usermod LDR AutoBrightness stellt dafür seinen geglätteten Messwert bereit (`um_ldr_raw`).
