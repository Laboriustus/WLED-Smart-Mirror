# Indoor Climate Usermod (BME/BMP280 auf 64x64 HUB75)

Dateien in `usermods/indoor_climate/` ablegen: `indoor_climate.cpp`, `ic_render.h`, `library.json`

platformio_override.ini (zusaetzlich zu weather_matrix, BME280_v2 muss ebenfalls eingebunden sein):
```ini
custom_usermods = ${env:esp32s3dev_16MB_opi_hub75.custom_usermods} weather_matrix indoor_climate
```

Effekt: **"Raumklima"**. Die Sensorwerte kommen vom Usermod BME280_v2 (ueber die Info-Schnittstelle),
der I2C-Bus wird nicht zusaetzlich benutzt.

## Einstellungen (Einstellungen > Usermods > IndoorClimate)
| Name | Bedeutung |
|---|---|
| keyTemp / keyHum / keyPress | Suchbegriffe fuer die Eintraege in der Info-Ausgabe (Standard: Temperature / Humidity / Pressure) |
| valuesSeconds / graphSeconds | Anzeigedauer Werte-Seite / Verlaufs-Seite (graphSeconds 0 = aus) |
| historyMinutes | Abstand der Verlaufspunkte, 144 Punkte (10 min = 24 h) |

## Playlist
Je Effekt ein Preset anlegen (z.B. "Wetter", "Raumklima"), beide in einer Playlist zusammenfassen.
Der Wetter-Effekt wechselt intern zwischen Aktuell / 7 Tage / Radar (ca. 40 s pro Durchlauf), die
Playlist-Dauer fuer das Wetter-Preset also entsprechend waehlen (oder die Seiten dort einzeln abschalten).

## Hinweise
- Der Verlauf wird alle `historyMinutes` in `/ic_hist.bin` gespeichert und uebersteht Neustart und Firmware-Update.
  Zeiten, in denen der ESP aus war, erscheinen als Luecke. Die Verlaufsseite erscheint ab 2 Messpunkten.
  Aendert man `historyMinutes`, beginnt der Verlauf neu.
- Bei BMP280 (ohne Feuchte) entfallen Feuchte-Zeile und -Diagramm automatisch.
- Zeigt die Info-Seite unter "Raumklima" "keine Daten", steht in der seriellen Konsole die Liste der
  vorhandenen Info-Eintraege ("[Raumklima] Info-Eintraege: ..."); dann die Suchbegriffe anpassen.
