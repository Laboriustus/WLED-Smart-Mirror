# Luft & Pollen (air_quality)

WLED-Effekt **„Luft & Pollen“** für eine 64x64-HUB75-Matrix (ESP32-S3 mit PSRAM).

**Seite 1 – Luftqualität**
- Europäischer Luftqualitätsindex (EAQI) groß, darunter die Bewertung und eine Farbskala:
  0–20 sehr gut, 20–40 gut, 40–60 mäßig, 60–80 schlecht, 80–100 sehr schlecht, über 100 extrem schlecht
- Feinstaub PM2.5 und PM10, Stickstoffdioxid (NO2), Ozon (O3) in µg/m³. Jeder Wert ist in der Farbe
  seiner EAQI-Stufe eingefärbt; der schlechteste Wert bestimmt den Gesamtindex.
- UV-Index: Höchstwert des Tages mit Bewertung (niedrig, mittel, hoch, sehr hoch, extrem)

**Seite 2 – Pollen** für heute und morgen: Erle, Birke, Gräser, Beifuß, Ambrosia, je 4 Stufen
(gering, mittel, hoch, sehr hoch). Außerhalb der Saison steht dort „Kein Pollenflug“.
Hasel ist im Datensatz nicht enthalten. Die Stufen-Schwellen (Körner/m³) sind Anhaltswerte und
stehen in `aq_render.h` (`POL_T`).

Der Hintergrund färbt sich nach der Luftqualität: türkis (gut) über gelb und rot bis violett.

Daten: [Open-Meteo Air Quality API](https://open-meteo.com/en/docs/air-quality-api) (Modelle des
europäischen Copernicus-Dienstes CAMS), kostenlos, ohne API-Schlüssel, über HTTP. Abgerufen wird erst,
wenn der Effekt das erste Mal läuft.

## Einstellungen (Einstellungen → Usermods → AirQuality)

| Feld | Standard | Bedeutung |
|---|---|---|
| latitude / longitude | Aachen | Ort |
| updateMinutes | 30 | Abrufintervall (mind. 15 min, die Daten sind Stundenwerte) |
| pageSeconds | 8 | Anzeigedauer je Seite (3–60 s) |
| showPollen | an | Pollen-Seite anzeigen |
| german | an | deutsche Texte |

Einbinden: `air_quality` in `custom_usermods` eintragen (siehe `platformio_override.ini`).
