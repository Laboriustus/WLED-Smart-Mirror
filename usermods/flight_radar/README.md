# Flugradar (flight_radar)

WLED-Effekt **„Flugradar“** für eine 64x64-HUB75-Matrix (ESP32-S3 mit PSRAM).

- Live-Flugzeuge im Umkreis um den eingestellten Ort (Standard 50 km bis zum Kartenrand)
- dunkle Karte (BKG TopPlusOpen), gestrichelter Ring = halber Radius, roter Punkt = Standort
- Flugzeuge als kleine Pixel-Flugzeuge (Nase, gepfeilte Flügel, Leitwerk) in 16 Richtungen, mit
  feinem dunklem Rand. Das gezeigte Flugzeug liegt immer obenauf. Farbe = Höhe:
  orange (tief) → gelb → grün → cyan → violett (ab ca. 12 000 m)
- Flugbahn: hinter jedem Flugzeug die Strecke der letzten Minuten (`trailMinutes`), nach hinten
  ausgeblendet. Die Farbe folgt der Höhe am jeweiligen Punkt, Steig- und Sinkflüge erkennt man
  also am Farbverlauf. Die Bahn des gezeigten Flugzeugs ist heller. Die Bahnen entstehen aus den
  eigenen Abrufen: Nach dem Einschalten des Effekts wachsen sie erst nach und nach.
- Die Positionen werden zwischen zwei Abrufen aus Kurs und Geschwindigkeit fortgeschrieben,
  dadurch bewegen sich die Flugzeuge flüssig über die Karte
- Kopfzeile: Uhrzeit (MEZ/MESZ) und Anzahl der Flugzeuge, die gerade auf der Karte zu sehen sind
- Fußzeile: nacheinander jedes Flugzeug, das gerade auf der Karte zu sehen ist (zwischen Kopf- und
  Fußzeile), das nächste zuerst. Fliegt eins aus dem Bild, wird es übersprungen:
  - oben links das **Rufzeichen** (Flugnummer, z. B. `EWG7KM` = Eurowings, `DLH4AB` = Lufthansa;
    bei Privatflugzeugen ohne Rufzeichen das Kennzeichen), oben rechts die **Höhe**
  - unten links der **Flugzeugtyp**: gängige Typen ausgeschrieben (`A320NEO`, `737-800`,
    `PILATUS24`), sonst die ICAO-Typkennung (z. B. `A20N` = Airbus A320neo, `B738` = Boeing 737-800,
    `PC24` = Pilatus PC-24), unten rechts die **Entfernung**
  - danach in derselben Zeile die **Route** als Start>Ziel (IATA-Codes, z. B. `FRA>PMI`) und die
    **Geschwindigkeit**. Ist keine Route bekannt (Privat-/Militärflüge), bleibt der Typ stehen.
    Routen stammen aus der Routen-Datenbank von adsb.lol (`vrs-standing-data.adsb.lol`); sie werden
    nach dem Rufzeichen ermittelt und können bei Sonderflügen auch einmal falsch sein. Je Abruf
    werden höchstens 2 neue Routen geholt (die nächsten Flugzeuge zuerst) und 6 Stunden gemerkt. Das gezeigte Flugzeug ist auf der
  Karte weiß mit pulsierendem Ring markiert.
- **Hubschrauber** (ADS-B-Kategorie A7, sonst nach Typ, z. B. EC135/H145/AW139) haben ein eigenes
  Symbol: runder Rumpf, Heckausleger gegen die Flugrichtung und ein drehender Zweiblatt-Rotor
  (am Boden steht der Rotor still). Sie ziehen keinen Kondensstreifen. **Ballone** sind ein
  kleiner Kreis mit Korb.
- **Besondere Flugzeuge** werden hervorgehoben (`highlight`) und in der Fußzeile bevorzugt gezeigt:
  jedes zweite Mal ist eins davon dran. Die untere Zeile nennt zuerst die Besonderheit:

  | Markierung | Bedeutung | erkannt an |
  |---|---|---|
  | rot blinkend, rote Ringe | `NOTFALL`, `FUNKAUSF.`, `ENTFUEHRT` | Squawk 7700 / 7600 / 7500 bzw. Notfallstatus |
  | blauer Doppelblitz | `RETTUNG` | Rufzeichen CHX…/CHRISTOPH… (Rettungshubschrauber), LIFELN…, SAR… |
  | blauer Doppelblitz | `POLIZEI` | Rufzeichen HUMMEL (NRW), PIRAT (Bundespolizei), EDELWEISS, LIBELLE, ZXP (NL) |
  | goldener Schein | `MILITAER` | Militär-Kennzeichen der adsb.lol-Datenbank (z. B. NATO-AWACS aus Geilenkirchen) |
  | goldener Schein | Typname in Gold | seltene Typen: A380, 747, A340, AN-124, Beluga, Dreamlifter, C-17, A400M, Eurofighter, Ju 52 … |
  | goldener Schein | `BALLON` / `BESONDERS` | Ballone/Luftschiffe, von adsb.lol als „interessant“ markierte Flugzeuge |

Daten: [adsb.lol](https://adsb.lol), ein offenes ADS-B-Netz (ohne API-Schlüssel, HTTPS).
Abgerufen wird nur, solange der Effekt läuft.

## Einstellungen (Einstellungen → Usermods → FlightRadar)

| Feld | Standard | Bedeutung |
|---|---|---|
| latitude / longitude | Aachen | Mittelpunkt der Karte |
| radiusKm | 50 | Standort → Kartenrand (10–200 km) |
| refreshSeconds | 10 | Abrufintervall (5–120 s) |
| cycleSeconds | 4 | Anzeigedauer je Flugzeug in der Fußzeile |
| showGround | aus | Flugzeuge/Fahrzeuge am Boden anzeigen |
| aviationUnits | aus | Fuß/FL und Knoten statt Meter und km/h |
| german | an | deutsche Texte |
| trailMinutes | 3 | Länge der Flugbahn in Minuten (0 = aus, max. 8) |
| showRoute | an | Start- und Zielflughafen abrufen und anzeigen |
| highlight | an | Hubschrauber-Rettung/Polizei, Notfälle, Militär und seltene Typen hervorheben und bevorzugt zeigen |

Einbinden: `flight_radar` in `custom_usermods` eintragen (siehe `platformio_override.ini`).

## Diagnose

- `http://<ip>/flugradar.rgb` liefert das aktuelle Bild als rohe RGB-Daten (64×64×3 Byte).
- `http://<ip>/flugradar.rgb?demo=1` blendet 2 Minuten lang Test-Flugzeuge ein (Polizei- und
  Rettungshubschrauber, Hubschrauber am Boden, AWACS, 747, Notfall, Ballon); `?demo=0` beendet das.
