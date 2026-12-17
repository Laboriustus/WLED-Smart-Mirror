# Spiegelsteuerung (mirror_control)

Steuert die 64x64-Effekte (Uhr, Wetter, Radar, Flugradar, Luft & Pollen, Raumklima, Abfahrten,
Kalender) mit dem Gestensensor **PAJ7620U2** und schaltet nachts in einem einstellbaren
Zeitfenster den **Nachtmodus** ein. Optional schaltet ein mmWave-Radar **DFRobot C4002** das
Display an, wenn jemand den Raum betritt, und aus, wenn niemand mehr da ist. Die Helligkeit bleibt
automatisch (LDR AutoBrightness).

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

## Radarsensor C4002 (optional)

- Anschluss: VIN an 5 V (3,6–5,5 V), GND, **TX des C4002 an `radarRx`**, **RX des C4002 an `radarTx`**.
  Beide Pins müssen eingetragen sein; mit −1 ist das Radar aus. Der OUT-Pin wird nicht gebraucht.
- Verbindung über die zweite serielle Schnittstelle (`Serial2`, 115200 Baud). Beim Start und
  immer, wenn 5 s keine Daten kommen, wird der Sensor auf eine Meldung pro Sekunde eingestellt.
- Betritt jemand den Raum (Bewegung oder ruhende Person), geht das Display an. Wurde `absentSeconds`
  lang niemand erkannt, geht es aus. Geschaltet wird nur beim Betreten und Verlassen: Wer das
  Display per Geste ausschaltet, während er im Raum ist, behält es aus.
- Ohne Daten vom Sensor wird nichts geschaltet. Status auf der Info-Seite (Radarsensor, Raum).
- 24-GHz-Radar geht durch Glas und Kunststoff, eine metallische Spiegelbeschichtung (Spionspiegel)
  kann das Signal aber stark dämpfen: vor dem Einbau ausprobieren.
- Der Lichtsensor des C4002 wird nicht genutzt: er misst nur 0–50 Lux, in einem beleuchteten Raum
  ist er damit ständig am Anschlag. Zum Dimmen bleibt der LDR die bessere Wahl.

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
| presenceOn | an | Radar schaltet das Display an/aus |
| radarRx / radarTx | −1 / −1 | Pins zum C4002 (an dessen TX / RX) |
| absentSeconds | 60 | so viele Sekunden niemand erkannt, dann Display aus (10–3600) |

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
