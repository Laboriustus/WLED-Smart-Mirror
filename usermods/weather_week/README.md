# weather_week - Wetter 7 Tage (64x64 HUB75, ESP32-S3)

Ordner nach `usermods/weather_week/` kopieren. Effekt: **"Wetter 7 Tage"**

Zeigt 7 Tage: Wochentag, Icon, Tiefst-/Hoechstwert, farbiger Temperaturbalken mit Marker fuer die
aktuelle Temperatur. Der animierte Hintergrund folgt dem heutigen Wetter (Sonne, Wolken, Regen, Schnee ...).

Einstellungen (Einstellungen > Usermods > WeatherWeek):
latitude / longitude, updateMinutes (Standard 30), fahrenheit, german, weatherModel.
Braucht nur HTTP zu Open-Meteo (kein TLS, keine Zusatzbibliothek).
Quelle: Open-Meteo.com
