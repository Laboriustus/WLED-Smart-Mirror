# Spiegelsteuerung (mirror_control)

Steuert die 64x64-Effekte (Uhr, Wetter, Radar, Flugradar, Luft & Pollen, Raumklima, Abfahrten,
Kalender) mit dem Gestensensor **PAJ7620U2** und schaltet nachts in einem einstellbaren
Zeitfenster den **Nachtmodus** ein. Die Helligkeit bleibt automatisch (LDR AutoBrightness).

## Gesten (Standardbelegung)

| Geste | Aktion |
|---|---|
| links / rechts | nächste / vorherige Anzeige (kurz Punkte am oberen Rand) |
| hoch / runter | Seite vor / zurück in der Anzeige: Haltestelle (Abfahrten), Seite (Kalender), Flugzeug (Flugradar). Danach 30 s kein automatisches Weiterblättern |
| Hand nähern | aufwecken: Display an; nachts für `wakeSeconds` normale statt roter Anzeige |
| Hand entfernen | zurück zur Startanzeige (erste in der Liste, die Uhr) |
| Kreis im Uhrzeigersinn | Daten der Anzeige sofort neu laden |
| Kreis gegen den Uhrzeigersinn | Nachtmodus von Hand umschalten (gilt bis zum nächsten Beginn/Ende des Zeitfensters) |
| winken | Display an/aus |

Jede Geste lässt sich in den Einstellungen einer anderen Aktion zuordnen. Ist das Display aus,
wirken nur „an/aus“ und „aufwecken“.

## Nachtmodus

Zwischen `nightStart` und `nightEnd` (deutsche Ortszeit, auch über Mitternacht) ist der
Nachtmodus an: Zu Beginn wechselt die Anzeige zur Uhr, die Uhr zeigt rote Ziffern auf Schwarz.
Wird nachts eine andere Anzeige gewählt, geht es nach `homeSeconds` ohne Geste zurück zur Uhr.
Mit diesem Usermod gilt für die Uhr das Zeitfenster; die Einstellung `nightLdr` der Uhr wird nur
ohne ihn verwendet.

## Anschluss

- I2C an die globalen Pins (*Einstellungen → Usermods → Global I2C*), Adresse 0x73; kein Konflikt
  mit dem BME280 (0x76/0x77). Versorgung 3,3 V.
- INT-Pin optional (`intPin`); ohne ihn wird der Sensor alle 40 ms abgefragt.
- Der Sensor arbeitet mit Infrarot und erkennt Gesten nur in etwa 5–15 cm Abstand. Hinter einem
  Spionspiegel kann die Erkennung deutlich schlechter sein: vor dem Einbau ausprobieren.
- Ohne Sensor läuft der Rest weiter; er wird alle 10 s neu gesucht. Status auf der Info-Seite.

## Einstellungen (Einstellungen → Usermods → MirrorControl)

| Feld | Standard | Bedeutung |
|---|---|---|
| screens | Uhr, Wetter aktuell, … Kalender | Effektnamen in Blätterreihenfolge; die erste ist die Startanzeige |
| rotation | 0 | Einbaulage des Sensors (0/90/180/270°), falls Richtungen nicht stimmen |
| flip | aus | links/rechts und Kreisrichtung tauschen |
| intPin | −1 | INT-Ausgang des Sensors |
| actUp … actWave | siehe oben | Aktion je Geste |
| nightOn | an | Nachtmodus nach Zeitfenster |
| nightStart / nightEnd | 22:00 / 06:30 | Zeitfenster (HH:MM) |
| wakeSeconds | 30 | Dauer von „aufwecken“ |
| homeSeconds | 60 | nachts zurück zur Startanzeige nach so vielen Sekunden ohne Geste (0 = nie) |

## Test ohne Sensor

`http://<ip>/geste?g=<geste>` löst eine Geste aus, z. B. `?g=links`. Mögliche Werte: `hoch`,
`runter`, `links`, `rechts`, `vor`, `zurueck`, `uhr`, `gegen`, `winken`. Die Einbaulage
(`rotation`, `flip`) wird dabei nicht angewendet.

## Für Effekte

Die Effekte bekommen Befehle und den Nachtmodus über `um_gesture.h` (identische Kopie in jedem
beteiligten Usermod). Ohne mirror_control bleiben die Werte auf ihren Startwerten, die Effekte
verhalten sich dann wie vorher.

Die Registertabellen des Treibers (`paj7620.h`) stammen aus
[RevEng_PAJ7620](https://github.com/acrandal/RevEng_PAJ7620) (MIT-Lizenz, Hinweis in der Datei).

Einbinden: `mirror_control` in `custom_usermods` eintragen (siehe `platformio_override.ini`).
