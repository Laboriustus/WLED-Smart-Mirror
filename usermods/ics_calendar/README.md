# Kalender (ics_calendar)

WLED-Effekt **„Kalender“** für eine 64x64-HUB75-Matrix (ESP32-S3 mit PSRAM).

- Kopfzeile: Wochentag, Datum und Uhrzeit (MEZ/MESZ)
- darunter die **Termine von heute** mit Uhrzeit, auf Wunsch auch der nächsten Tage
  (Überschriften `HEUTE`, `MORGEN`, `MI 16.12.`)
- **ganztägige Termine** als farbiges Band oben, mehrtägige Termine an den Folgetagen ebenso
  (mit `BIS 11:00`, wenn sie an dem Tag enden)
- **Farbe je Kalender** (Streifen links bzw. Band)
- **laufender Termin**: weiße Uhrzeit und Fortschrittsbalken unter der Zeile
- **nächster Termin** in den nächsten Minuten (`remindMinutes`): statt der Uhrzeit ein gelb
  pulsierender Countdown, z. B. `9 MIN`
- **vorbei**: abgedunkelt. Passt der Tag nicht auf eine Seite, werden vergangene Termine
  ausgeblendet, damit das Kommende sichtbar bleibt (`hidePast`: immer ausblenden)
- lange Titel laufen langsam hin und her; mehr Termine als 6 Zeilen → mehrere Seiten mit
  Überblendung, Punkte unten zeigen die Seite
- kleiner roter Punkt unten links: der letzte Abruf ist fehlgeschlagen, angezeigt werden die
  zuletzt geladenen Termine

Abrufe laufen nur, solange der Effekt angezeigt wird (alle `updateMinutes` und nach Mitternacht).
Die ICS-Datei wird beim Empfang Zeile für Zeile ausgewertet und nie komplett gespeichert, so gehen
auch große Google-Kalender mit vielen Jahren Verlauf.

## Kalender-Link besorgen

**iCloud** (iPhone/iPad: App *Kalender* → *Kalender* → ⓘ neben dem Kalender; Mac: Rechtsklick
auf den Kalender → *Teilen*):
*Öffentlicher Kalender* einschalten → *Link teilen* → kopieren. Der Link beginnt mit `webcal://`
und kann so eingetragen werden.

**Google** (calendar.google.com im Browser): ⚙ *Einstellungen* → links den Kalender wählen →
*Kalender integrieren* → **Privatadresse im iCal-Format** (endet auf `/basic.ics`).
Diese Adresse funktioniert ohne den Kalender öffentlich zu machen. Für öffentliche Kalender geht
auch die Kalender-ID (z. B. `de.german#holiday@group.v.calendar.google.com` = Feiertage) oder der
Einbettungslink (`.../embed?src=...`).

Andere Dienste (Outlook, Nextcloud, Posteo …) gehen ebenso, wenn sie einen ICS-Link anbieten.

Hinweis: Wer den Link kennt, kann den Kalender lesen. Er steht im Klartext in der WLED-Konfiguration.

## Einstellungen (Einstellungen → Usermods → Calendar)

| Feld | Standard | Bedeutung |
|---|---|---|
| `url1` … `url3` | leer | ICS-Links (leer = aus) |
| `color1` … `color3` | `3C8CFF`, `FF9F0A`, `BF5AF2` | Farbe je Kalender (Hex) |
| `days` | 2 | angezeigte Tage: 1 = nur heute, bis 7 |
| `hidePast` | aus | vergangene Termine von heute immer ausblenden |
| `remindMinutes` | 15 | Countdown so viele Minuten vor dem nächsten Termin (0 = aus) |
| `updateMinutes` | 15 | Abrufintervall (mindestens 5) |
| `pageSeconds` | 10 | Anzeigedauer je Seite |
| `german` | an | deutsche Texte |
| `mirror` | an | Spiegel-Modus: Hintergrund zum Rand hin weich ausblenden |

Unter **Info** steht je Kalender der Name und die Zahl der heutigen Termine, z. B.
`PRIVAT: 3 heute`, oder der Fehler (`LINK UNGUELTIG 404`, `KEIN ICS-LINK` = die Adresse liefert
keine Kalenderdatei, z. B. eine normale Webseite).

## Was unterstützt wird

- Wiederholungen: täglich, wöchentlich, monatlich, jährlich, mit Intervall, Anzahl, Enddatum,
  Wochentagen (`jeden 2. Montag`, `letzten Freitag`), Monatstagen, `BYSETPOS`
  (z. B. „letzter Werktag im Monat“)
- ausgelassene Termine einer Serie und einzeln verschobene oder geänderte Termine
- abgesagte Termine werden ausgeblendet
- Zeitzonen: Europa, USA (mit Sommerzeit) und einige Asiens werden umgerechnet; unbekannte Zonen
  und Zeiten ohne Zone gelten als deutsche Ortszeit
- Umlaute werden zu AE/OE/UE/SS, Emoji fallen weg
- es werden höchstens 64 Termine im Zeitfenster gemerkt (die frühesten)

## Diagnose

- `http://<wled>/kalender.txt`: die geladenen Termine in Ortszeit, Links und Fehler
- `http://<wled>/kalender.rgb`: das aktuelle Bild als rohe RGB-Daten (64×64×3)
- `http://<wled>/kalender.rgb?refresh=1`: sofort neu laden
- `http://<wled>/kalender.rgb?utc=<Unix-Zeit>`: Uhrzeit vorgeben (`utc=0` = echte Zeit)
- `http://<wled>/kalender.rgb?test=<Link>`: einen Link nur testen, ohne ihn zu speichern
  (`test=` leer = wieder die Einstellungen). Auch `file:/name.ics` geht: eine ICS-Datei, die
  vorher per `/edit` oder `/upload` aufs Gerät geladen wurde.

Einbinden: `ics_calendar` in `custom_usermods` eintragen (siehe `platformio_override.ini`).
