#pragma once
// ============================================================================
//  fr_render.h - Render-Engine "Flugradar" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//
//  Aufbau:
//   Zeile 0-7   : Uhrzeit (deutsche Ortszeit) | Flugzeug-Symbol + Anzahl
//   Mitte       : dunkle Karte um den Standort, Entfernungsring, Flugzeuge als kleine
//                 Pixel-Sprites (16 Richtungen) mit bisheriger Flugbahn; Farbe = Flughoehe
//                 (orange tief -> gelb -> gruen -> cyan -> violett hoch). Die Positionen
//                 werden zwischen zwei Abrufen aus Kurs und Geschwindigkeit fortgeschrieben,
//                 dadurch bewegen sich die Flugzeuge fluessig.
//   Zeile 52-63 : nacheinander die Flugzeuge (naechstes zuerst): Rufzeichen + Hoehe,
//                 abwechselnd Typ + Entfernung und Route (Start>Ziel) + Geschwindigkeit. Das gezeigte Flugzeug ist auf der Karte
//                 weiss mit pulsierendem Ring markiert.
//  Hubschrauber : eigenes Symbol (Rumpf, Heckausleger, drehender Rotor), keine Kondensstreifen
//  Besondere    : Notfall-Squawk (rot blinkend), Rettung/Polizei (Blaulicht-Blitzen),
//                 Militaer / seltene Typen / Ballone (goldener Schein); werden in der
//                 Fusszeile bevorzugt gezeigt (jedes zweite Mal) und dort benannt.
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "um_mirror.h"

namespace fr {

constexpr int W = 64;
constexpr int H = 64;
constexpr int PX = W * H;
constexpr int MAP_SRC = 128;                 // Kantenlaenge der Karten-Abfrage (2x Supersampling)
constexpr int MAX_AC = 64;
constexpr int MAP_Y0 = 8, MAP_Y1 = 51;     // sichtbarer Kartenbereich zwischen Kopf- und Fusszeile
constexpr int MAX_TRK = 80;                  // Flugzeuge mit gespeicherter Flugbahn
constexpr int TRAIL = 48;                    // Bahnpunkte je Flugzeug (bei 10 s Abruf = 8 min)
constexpr int32_t ALT_GROUND = -1;
constexpr int32_t ALT_NONE   = -2;
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK };
enum Kind : uint8_t { K_PLANE, K_HELI, K_BALLOON };
// Rangfolge: kleiner Wert = wichtiger (SP_NONE = 0 bleibt "nichts Besonderes")
enum Special : uint8_t { SP_NONE, SP_HIJACK, SP_RADIO, SP_EMERG, SP_RESCUE, SP_POLICE, SP_MIL, SP_RARE, SP_BALLOON, SP_INTEREST };

struct Aircraft {
  uint32_t hex;          // ICAO-Adresse
  char     cs[9];        // Rufzeichen (oder Kennzeichen)
  char     type[5];      // ICAO-Typ, z.B. A320
  float    lat, lon;     // Position zum Zeitpunkt t0
  int32_t  altFt;        // barometrische Hoehe in Fuss, ALT_GROUND / ALT_NONE
  float    gs;           // Geschwindigkeit ueber Grund in Knoten (<0 = unbekannt)
  float    track;        // Kurs in Grad (<0 = unbekannt)
  uint32_t t0Ms;         // millis() der Position
  uint8_t  kind;         // K_PLANE / K_HELI / K_BALLOON
  uint8_t  special;      // SP_... (0 = normal)
};

// Bisherige Flugbahn eines Flugzeugs (aelteste zuerst)
struct Trail {
  uint32_t hex;
  uint32_t seenMs;       // zuletzt in den Daten enthalten
  uint8_t  n;
  float    lat[TRAIL], lon[TRAIL];
  int32_t  alt[TRAIL];
  uint32_t t[TRAIL];     // millis() des Punkts
};

// Start-/Zielflughafen je Rufzeichen (vom Abruf-Task geschrieben, vom Effekt gelesen)
class RouteCache {
 public:
  static constexpr int N = 160;
  static constexpr uint32_t KEEP_MS = 6UL * 3600UL * 1000UL;   // Routen 6 h merken
  enum : uint8_t { EMPTY = 0, OK = 1, NONE = 2 };

  // true, wenn fuer das Rufzeichen schon etwas bekannt ist (Route oder "keine Route")
  bool known(const char* cs, uint32_t nowMs) const {
    for (int i = 0; i < N; i++) if (e[i].state != EMPTY && !strcmp(e[i].cs, cs)) return nowMs - e[i].ms < KEEP_MS;
    return false;
  }
  // Route als Text, z.B. "FRA>PMI"; false, wenn unbekannt
  bool lookup(const char* cs, char* out, size_t cap) const {
    for (int i = 0; i < N; i++) {
      const Entry& x = e[i];
      if (x.state != OK || strcmp(x.cs, cs)) continue;
      snprintf(out, cap, "%s", x.route);
      return x.state == OK && !strcmp(x.cs, cs);         // nicht gerade ueberschrieben worden
    }
    return false;
  }
  void store(const char* cs, const char* route, uint32_t nowMs) {
    Entry* t = nullptr;
    for (int i = 0; i < N && !t; i++) if (e[i].state != EMPTY && !strcmp(e[i].cs, cs)) t = &e[i];
    for (int i = 0; i < N && !t; i++) if (e[i].state == EMPTY) t = &e[i];
    if (!t) { t = &e[0]; for (int i = 1; i < N; i++) if ((int32_t)(e[i].ms - t->ms) < 0) t = &e[i]; }
    t->state = EMPTY;                                    // waehrend des Schreibens ungueltig
    snprintf(t->cs, sizeof t->cs, "%s", cs);
    snprintf(t->route, sizeof t->route, "%s", route ? route : "");
    t->ms = nowMs;
    t->state = route ? OK : NONE;
  }

 private:
  struct Entry { char cs[9]; char route[10]; volatile uint8_t state; uint32_t ms; };
  Entry e[N] = {};
};

// ICAO-Typkennung -> lesbarer Name (max. 9 Zeichen); unbekannte Typen bleiben als Kennung stehen
inline const char* typeName(const char* t) {
  static const char* const T[][2] = {
    {"A20N","A320NEO"},{"A21N","A321NEO"},{"A19N","A319NEO"},{"A332","A330-200"},{"A333","A330-300"},
    {"A339","A330NEO"},{"A359","A350-900"},{"A35K","A350-1000"},{"A388","A380"},{"A306","A300"},
    {"BCS1","A220-100"},{"BCS3","A220-300"},{"A400","A400M"},
    {"B737","737-700"},{"B738","737-800"},{"B739","737-900"},{"B37M","737MAX7"},{"B38M","737MAX8"},
    {"B39M","737MAX9"},{"B3XM","737MAX10"},{"B744","747-400"},{"B748","747-8"},{"B752","757-200"},
    {"B763","767-300"},{"B772","777-200"},{"B77L","777-200LR"},{"B77W","777-300ER"},{"B778","777-8"},
    {"B779","777-9"},{"B788","787-8"},{"B789","787-9"},{"B78X","787-10"},
    {"E75L","E175"},{"E75S","E175"},{"E290","E190-E2"},{"E295","E195-E2"},
    {"CRJ7","CRJ700"},{"CRJ9","CRJ900"},{"CRJX","CRJ1000"},{"AT75","ATR72"},{"AT76","ATR72-600"},
    {"AT45","ATR42"},{"AT46","ATR42-600"},{"DH8D","DASH8-400"},{"SB20","SAAB2000"},{"SF34","SAAB340"},
    {"PC12","PILATUS12"},{"PC24","PILATUS24"},{"C172","CESSNA172"},{"C152","CESSNA152"},
    {"C25A","CJ2"},{"C25B","CJ3"},{"C25C","CJ4"},{"C56X","CITATIONX"},{"C68A","LATITUDE"},
    {"C700","LONGITUDE"},{"E55P","PHENOM300"},{"E50P","PHENOM100"},{"GLF6","G650"},{"GLEX","GLOBAL"},
    {"EC35","EC135"},{"EC45","EC145"},{"H145","H145"},{"H135","H135"},{"A139","AW139"},{"R44","R44"},
    {"A169","AW169"},{"A189","AW189"},{"A109","AW109"},{"EC30","EC130"},{"EC55","EC155"},{"EC75","EC175"},
    {"AS50","ECUREUIL"},{"AS65","DAUPHIN"},{"NH90","NH90"},{"H60","BLACKHAWK"},{"H47","CHINOOK"},
    {"H64","APACHE"},{"TIGR","TIGER"},{"EXPL","MD902"},{"B06","JETRANGER"},
    {"A124","AN-124"},{"A225","AN-225"},{"AN22","AN-22"},{"BLCF","DREAMLIFT"},{"A3ST","BELUGA"},
    {"A337","BELUGA XL"},{"C5M","GALAXY"},{"C17","C-17"},{"C130","HERCULES"},{"C30J","C-130J"},
    {"E3TF","AWACS"},{"E3CF","AWACS"},{"K35R","KC-135"},{"KC2","KC-390"},{"P8","P-8"},{"B52","B-52"},
    {"F35","F-35"},{"EUFI","EUROFIGHT"},{"TOR","TORNADO"},{"F16","F-16"},{"F18","F-18"},{"U2","U-2"},
    {"CONC","CONCORDE"},{"DC3","DC-3"},{"JU52","JU 52"},{"DC6","DC-6"},{"B742","747-200"},{"B741","747-100"},
    {"B74S","747SP"},{"A342","A340-200"},{"A343","A340-300"},{"A345","A340-500"},{"A346","A340-600"},
  };
  for (const auto& e : T) if (!strcmp(t, e[0])) return e[1];
  return t;
}

// Hubschrauber-Typen (Rueckfall, falls die ADS-B-Kategorie fehlt)
inline bool heliType(const char* t) {
  static const char* const T[] = {"EC20","EC25","EC30","EC35","EC45","EC55","EC75","H135","H145","H155","H160","H175",
    "A109","A119","A139","A169","A189","AS32","AS3B","AS50","AS55","AS65","B06","B06T","B105","B407","B412","B429",
    "B505","BK17","R22","R44","R66","NH90","H60","H47","H64","TIGR","EXPL","S76","S92","G2CA","MI8","LYNX","PUMA","UH1"};
  for (const char* x : T) if (!strcmp(t, x)) return true;
  return false;
}
// Seltene/auffaellige Flugzeugtypen
inline bool rareType(const char* t) {
  static const char* const T[] = {"A388","B741","B742","B744","B748","B74S","A124","A225","AN22","BLCF","A3ST","A337",
    "C5M","C17","E3TF","E3CF","K35R","B52","U2","CONC","DC3","JU52","DC6","A400","P8","F35","EUFI","TOR","F16","F18",
    "A342","A343","A345","A346","H47","H64","TIGR"};
  for (const char* x : T) if (!strcmp(t, x)) return true;
  return false;
}
static inline bool csStarts(const char* cs, const char* p) { return !strncmp(cs, p, strlen(p)); }

// Art und Besonderheit aus den ADS-B-Feldern bestimmen
inline void classify(Aircraft& a, const char* category, int dbFlags, const char* squawk, const char* emergency) {
  a.kind = K_PLANE;
  if (!strcmp(category, "A7") || heliType(a.type)) a.kind = K_HELI;
  else if (!strcmp(category, "B2")) a.kind = K_BALLOON;
  a.special = SP_NONE;
  bool em = emergency[0] && strcmp(emergency, "none");
  if (!strcmp(squawk, "7500") || !strcmp(emergency, "unlawful")) a.special = SP_HIJACK;
  else if (!strcmp(squawk, "7600") || !strcmp(emergency, "nordo")) a.special = SP_RADIO;
  else if (!strcmp(squawk, "7700") || em) a.special = SP_EMERG;
  else if (csStarts(a.cs, "CHX") || csStarts(a.cs, "CHRIST") || csStarts(a.cs, "LIFELN") || csStarts(a.cs, "SAR")) a.special = SP_RESCUE;
  else if (csStarts(a.cs, "HUMMEL") || csStarts(a.cs, "PIRAT") || csStarts(a.cs, "EDELWEIS") || csStarts(a.cs, "LIBELLE")
           || csStarts(a.cs, "ZXP")) a.special = SP_POLICE;
  else if (dbFlags & 1) a.special = SP_MIL;
  else if (rareType(a.type)) a.special = SP_RARE;
  else if (a.kind == K_BALLOON) a.special = SP_BALLOON;
  else if (dbFlags & 2) a.special = SP_INTEREST;
}

// ------------------------------------------------------------ Hilfen
static const double kPi = 3.14159265358979323846;

// bbox = {xmin, ymin, xmax, ymax} in EPSG:3857, Mitte lat/lon, "km" = Mitte bis Rand
inline void mercatorBBox(double latDeg, double lonDeg, double km, double out[4]) {
  const double R = 6378137.0;
  double x = R * lonDeg * kPi / 180.0;
  double y = R * log(tan(kPi / 4.0 + latDeg * kPi / 360.0));
  double half = km * 1000.0 / cos(latDeg * kPi / 180.0);
  out[0] = x - half; out[1] = y - half; out[2] = x + half; out[3] = y + half;
}

static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

// Karte (BKG TopPlusOpen, 128x128 RGBA) -> sehr dunkle 64x64-Karte, Strassen/Orte gedaempft,
// damit die Flugzeuge deutlich hervortreten
inline void makeBase(const uint8_t* rgba, uint8_t* out /* 64*64*3 */) {
  for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
    float r = 0, g = 0, b = 0;
    for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) {
      const uint8_t* s = &rgba[((y * 2 + dy) * MAP_SRC + x * 2 + dx) * 4];
      r += s[0]; g += s[1]; b += s[2];
    }
    r *= 0.25f; g *= 0.25f; b *= 0.25f;
    float L = (0.30f * r + 0.59f * g + 0.11f * b) / 255.f;
    float o[3];
    if (b - r > 12 && b >= g - 2) {                         // Wasser
      o[0] = 4; o[1] = 18; o[2] = 52;
    } else {
      float detail = sqrtf(clamp01((0.95f - L) * 7.0f));    // Strassen/Siedlungen
      if (g > r + 8 && g > b + 8) detail *= 0.15f;          // Wald/Wiese ausblenden
      detail *= detail;                                     // nur Hauptstrassen/Orte bleiben sichtbar
      o[0] = 2 + (40 - 2) * detail;
      o[1] = 3 + (44 - 3) * detail;
      o[2] = 6 + (58 - 6) * detail;
    }
    uint8_t* d = &out[(y * 64 + x) * 3];
    d[0] = (uint8_t)o[0]; d[1] = (uint8_t)o[1]; d[2] = (uint8_t)o[2];
  }
}

// Ersatzhintergrund ohne Karte: fast schwarz mit feinem Gitter
inline void makePlainBase(uint8_t* out) {
  for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
    bool grid = (x % 16 == 0) || (y % 16 == 0);
    uint8_t* d = &out[(y * 64 + x) * 3];
    d[0] = grid ? 14 : 3; d[1] = grid ? 18 : 4; d[2] = grid ? 26 : 8;
  }
}

// UTC -> deutsche Ortszeit (MEZ/MESZ), EU-Regel, unabhaengig von der WLED-Zeitzone
inline int64_t germanLocal(int64_t utc) {
  auto daysFromCivil = [](int y, int m, int d) -> int64_t {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  };
  auto lastSunday = [&](int y, int m) -> int64_t {
    int64_t d = daysFromCivil(y, m, 31);
    return d - ((d % 7) + 7 + 4) % 7;
  };
  int64_t days = utc >= 0 ? utc / 86400 : (utc - 86399) / 86400;
  int y = 1970 + (int)(days / 365);
  while (daysFromCivil(y, 1, 1) > days) y--;
  while (daysFromCivil(y + 1, 1, 1) <= days) y++;
  int64_t start = lastSunday(y, 3) * 86400 + 3600, end = lastSunday(y, 10) * 86400 + 3600;
  return utc + ((utc >= start && utc < end) ? 7200 : 3600);
}

// Hoehe -> Farbe (orange tief, gelb, gruen, cyan, violett ab 40000 ft); Boden grau
inline void altColor(int32_t altFt, float& r, float& g, float& b) {
  if (altFt == ALT_GROUND || altFt == ALT_NONE) { r = 150; g = 150; b = 150; return; }
  static const float S[5][3] = {{255,110,30},{255,215,40},{70,255,90},{50,200,255},{200,110,255}};
  float t = clamp01(altFt / 40000.f) * 4.f;
  int i = (int)t; if (i > 3) i = 3;
  float f = t - i;
  r = S[i][0] + (S[i + 1][0] - S[i][0]) * f;
  g = S[i][1] + (S[i + 1][1] - S[i][1]) * f;
  b = S[i][2] + (S[i + 1][2] - S[i][2]) * f;
}

static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ />";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{2,5,2,5,2},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0},{1,1,2,4,4},{4,2,1,2,4}
};
constexpr int GLYPH_SPACE = 41;

class Renderer {
 public:
  bool    german   = true;
  bool    mirror = true;                 // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  bool    aviation = false;               // true: Fuss/Knoten statt Meter/km/h
  uint8_t status   = S_LOADING;
  char    errText[20] = "";
  float   cycleSec = 4.0f;                // Anzeigedauer je Flugzeug in der Fusszeile
  int64_t liveUtc  = 0;                   // laufende UTC-Uhrzeit (0 = unbekannt)
  bool    stale    = false;               // seit laengerem keine neuen Daten
  uint16_t trailSec = 180;                // Laenge der Flugbahn in Sekunden (0 = aus)
  const RouteCache* routes = nullptr;     // Start/Ziel je Rufzeichen (optional)
  int     visibleCount = 0;               // Flugzeuge im sichtbaren Kartenbereich (nach render)
  bool    highlight = true;               // besondere Flugzeuge hervorheben und bevorzugt zeigen

  Renderer() { memset(fb, 0, sizeof fb); }

  // Neuer Datensatz (Zeiger bleiben gueltig bis zum naechsten Aufruf)
  void setData(const uint8_t* base_, const Aircraft* ac_, int n_, float lat, float lon, float km, uint32_t nowMs) {
    base = base_; ac = ac_; n = n_ > MAX_AC ? MAX_AC : n_;
    if (lat != homeLat || lon != homeLon || km != radiusKm) nTrk = 0;   // neuer Ort: alte Bahnen verwerfen
    homeLat = lat; homeLon = lon; radiusKm = km > 1 ? km : 1;
    cosLat = cosf(lat * (float)kPi / 180.f);
    updateTrails(nowMs);
    // nach Entfernung sortieren (naechstes zuerst), ausgewaehltes Flugzeug beibehalten
    float d[MAX_AC];
    for (int i = 0; i < n; i++) { float x, y; project(ac[i], nowMs, x, y); d[i] = hypotf(x - 31.5f, y - 31.5f); ord[i] = i; }
    for (int i = 1; i < n; i++) { int v = ord[i]; int j = i; while (j > 0 && d[ord[j - 1]] > d[v]) { ord[j] = ord[j - 1]; j--; } ord[j] = v; }
    int keep = -1;
    for (int i = 0; i < n; i++) if (ac[ord[i]].hex == selHex) { keep = i; break; }
    if (keep < 0) { sel = -1; selT = 0; } else sel = keep;   // -1: step() waehlt das naechste sichtbare
    hasData_ = true;
  }
  bool hasData() const { return hasData_ && base; }

  void step(float dt, uint32_t nowMs) {
    animT += dt; selT += dt;
    // Fusszeile zeigt nur Flugzeuge, die gerade auf der Karte zu sehen sind
    bool cur = sel >= 0 && sel < n && visibleAc(ac[ord[sel]], nowMs);
    if (!cur || selT >= cycleSec + hold) { hold = 0; pickNext(nowMs); }
    render(nowMs);
  }
  // AI: below section was generated by an AI
  // Naechstes (dir > 0) bzw. vorheriges sichtbares Flugzeug von Hand waehlen (Geste);
  // es bleibt dann holdSec laenger in der Fusszeile stehen
  void jump(int dir, uint32_t nowMs, float holdSec) {
    if (n <= 0) return;
    int start = sel >= 0 && sel < n ? sel : (dir > 0 ? -1 : 0);
    for (int k = 1; k <= n; k++) {
      int i = ((start + (dir > 0 ? k : -k)) % n + n) % n;
      const Aircraft& a = ac[ord[i]];
      if (!visibleAc(a, nowMs)) continue;
      sel = i; selHex = a.hex; selT = 0; hold = holdSec;
      lastWasSp = isSp(a);
      (lastWasSp ? curSpHex : curNormHex) = a.hex;
      return;
    }
  }
  // AI: end
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[PX * 3];
  const uint8_t*  base = nullptr;
  const Aircraft* ac = nullptr;
  int      n = 0;
  int      ord[MAX_AC];
  int      sel = -1;
  uint32_t selHex = 0;
  float    selT = 0, animT = 0, hold = 0;
  float    homeLat = 0, homeLon = 0, radiusKm = 50, cosLat = 1;
  bool     hasData_ = false;
  Trail    trk[MAX_TRK];
  int      nTrk = 0;
  bool     lastWasSp = false;
  uint32_t curSpHex = 0, curNormHex = 0;

  bool visibleAc(const Aircraft& a, uint32_t nowMs) const {
    float x, y; project(a, nowMs, x, y);
    return x >= 0 && x <= W - 1 && y >= MAP_Y0 && y <= MAP_Y1;
  }
  bool isSp(const Aircraft& a) const { return highlight && a.special != SP_NONE; }
  // naechstes sichtbares Flugzeug (Reihenfolge nach Entfernung); keins sichtbar -> sel = -1.
  // Besondere Flugzeuge kommen jedes zweite Mal dran (eigene Reihe), die anderen der Reihe nach.
  void pickNext(uint32_t nowMs) {
    if (n <= 0) { sel = -1; selHex = 0; selT = 0; return; }
    bool anySp = false;
    for (int i = 0; i < n && !anySp; i++) anySp = isSp(ac[i]) && visibleAc(ac[i], nowMs);
    bool wantSp = anySp && !lastWasSp;
    uint32_t& curHex = wantSp ? curSpHex : curNormHex;
    int start = -1;                                       // Position des zuletzt gezeigten dieser Reihe
    for (int i = 0; i < n; i++) if (ac[ord[i]].hex == curHex) { start = i; break; }
    for (int pass = 0; pass < 2; pass++) {                // 2. Durchgang: egal welche Reihe
      for (int k = 1; k <= n; k++) {
        int i = ((start < 0 ? -1 : start) + k + n) % n;
        const Aircraft& a = ac[ord[i]];
        if (!visibleAc(a, nowMs)) continue;
        if (pass == 0 && anySp && isSp(a) != wantSp) continue;
        sel = i; selHex = a.hex; selT = 0;
        lastWasSp = isSp(a);
        (lastWasSp ? curSpHex : curNormHex) = a.hex;
        return;
      }
    }
    sel = -1; selHex = 0; selT = 0;
  }

  // ------------------------------------------------------------ Flugbahnen
  const Trail* findTrail(uint32_t hex) const {
    for (int i = 0; i < nTrk; i++) if (trk[i].hex == hex) return &trk[i];
    return nullptr;
  }
  Trail* trailFor(uint32_t hex, uint32_t nowMs) {
    for (int i = 0; i < nTrk; i++) if (trk[i].hex == hex) return &trk[i];
    Trail* t;
    if (nTrk < MAX_TRK) t = &trk[nTrk++];
    else {                                                // voll: am laengsten nicht gesehene ersetzen
      t = &trk[0];
      for (int i = 1; i < nTrk; i++) if ((int32_t)(trk[i].seenMs - t->seenMs) < 0) t = &trk[i];
    }
    t->hex = hex; t->n = 0; t->seenMs = nowMs;
    return t;
  }
  void updateTrails(uint32_t nowMs) {
    for (int i = 0; i < n; i++) {
      const Aircraft& a = ac[i];
      if (a.altFt == ALT_GROUND) continue;
      Trail* t = trailFor(a.hex, nowMs);
      t->seenMs = nowMs;
      if (t->n) {                                         // nur neue Positionen (> 200 m Abstand)
        float dx = (a.lon - t->lon[t->n - 1]) * 111.32f * cosLat, dy = (a.lat - t->lat[t->n - 1]) * 110.57f;
        if (dx * dx + dy * dy < 0.04f) continue;
      }
      if (t->n == TRAIL) {                                // aeltesten Punkt verwerfen
        memmove(t->lat, t->lat + 1, sizeof(float) * (TRAIL - 1));
        memmove(t->lon, t->lon + 1, sizeof(float) * (TRAIL - 1));
        memmove(t->alt, t->alt + 1, sizeof(int32_t) * (TRAIL - 1));
        memmove(t->t,   t->t + 1,   sizeof(uint32_t) * (TRAIL - 1));
        t->n--;
      }
      t->lat[t->n] = a.lat; t->lon[t->n] = a.lon; t->alt[t->n] = a.altFt; t->t[t->n] = a.t0Ms; t->n++;
    }
    for (int i = 0; i < nTrk; ) {                         // seit 2 Minuten verschwunden: entfernen
      if (nowMs - trk[i].seenMs > 120000UL) trk[i] = trk[--nTrk]; else i++;
    }
  }

  // ------------------------------------------------------------ Geometrie
  // Position (fortgeschrieben) -> Pixelkoordinaten; Mitte = 31.5/31.5, Rand = radiusKm
  void project(const Aircraft& a, uint32_t nowMs, float& px, float& py) const {
    float dxKm = (a.lon - homeLon) * 111.32f * cosLat;
    float dyKm = (a.lat - homeLat) * 110.57f;
    if (a.gs > 0 && a.track >= 0 && a.altFt != ALT_GROUND) {
      float dt = (int32_t)(nowMs - a.t0Ms) * 0.001f;
      if (dt < 0) dt = 0;
      if (dt > 90) dt = 90;                               // nicht endlos weiterfliegen
      float dist = a.gs * 1.852f * dt / 3600.f;
      float tr = a.track * (float)kPi / 180.f;
      dxKm += sinf(tr) * dist; dyKm += cosf(tr) * dist;
    }
    float s = 32.f / radiusKm;
    px = 31.5f + dxKm * s; py = 31.5f - dyKm * s;
  }
  void projectLL(float lat, float lon, float& px, float& py) const {
    float s = 32.f / radiusKm;
    px = 31.5f + (lon - homeLon) * 111.32f * cosLat * s;
    py = 31.5f - (lat - homeLat) * 110.57f * s;
  }

  // ------------------------------------------------------------ Pixel/Text
  inline void blendPx(int x, int y, float r, float g, float b, float a) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || a <= 0) return;
    if (a > 1) a = 1;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + (r - q[0]) * a); q[1] = u8(q[1] + (g - q[1]) * a); q[2] = u8(q[2] + (b - q[2]) * a);
  }
  static int glyph(char c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    const char* q = c ? strchr(FONT_CHARS, c) : nullptr;
    return q ? (int)(q - FONT_CHARS) : GLYPH_SPACE;
  }
  static int textW(const char* s) { int k = (int)strlen(s); return k ? k * 4 - 1 : 0; }
  void text(int x, int y, const char* s, float r, float g, float b) {
    for (; *s; s++, x += 4) {
      const uint8_t* gl = FONT[glyph(*s)];
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++)
        if (gl[row] & (4 >> col)) blendPx(x + col, y + row, r, g, b, 1.f);
    }
  }
  void textC(int y, const char* s, float r, float g, float b) { text((W - textW(s)) / 2, y, s, r, g, b); }
  void band(int y0, int y1) { memset(&fb[y0 * W * 3], 0, (size_t)(y1 - y0 + 1) * W * 3); }
  void disc(float cx, float cy, float rad, float R, float G, float B, float a = 1.f) {
    float r2 = rad * rad + 0.3f;
    for (int y = (int)floorf(cy - rad); y <= (int)ceilf(cy + rad); y++)
      for (int x = (int)floorf(cx - rad); x <= (int)ceilf(cx + rad); x++) {
        float dx = x - cx, dy = y - cy;
        if (dx * dx + dy * dy <= r2) blendPx(x, y, R, G, B, a);
      }
  }
  void ring(float cx, float cy, float rad, float R, float G, float B, float a, int dash = 0) {
    int steps = (int)(rad * 6.3f) + 8;
    int lx = -999, ly = -999;
    for (int j = 0; j < steps; j++) {
      if (dash && (j / dash) % 2) continue;
      float t = j * 6.2831853f / steps;
      int x = (int)lroundf(cx + cosf(t) * rad), y = (int)lroundf(cy + sinf(t) * rad);
      if (x == lx && y == ly) continue;
      lx = x; ly = y;
      blendPx(x, y, R, G, B, a);
    }
  }

  // Flugbahn: alte Positionen bis zur aktuellen (fortgeschriebenen) Position, Farbe = Hoehe
  // am jeweiligen Punkt, nach hinten ausgeblendet
  void drawTrail(const Trail& t, float cx, float cy, int32_t curAlt, bool isSel, uint32_t nowMs) {
    const float aMax = isSel ? 0.9f : 0.4f;
    const float span = trailSec * 1000.f;
    int lx = -999, ly = -999;
    for (int i = 0; i < t.n; i++) {
      float age0 = (float)(int32_t)(nowMs - t.t[i]);
      if (age0 >= span) continue;
      float x0, y0; projectLL(t.lat[i], t.lon[i], x0, y0);
      float x1, y1, age1; int32_t alt1;
      if (i + 1 < t.n) { projectLL(t.lat[i + 1], t.lon[i + 1], x1, y1); age1 = (float)(int32_t)(nowMs - t.t[i + 1]); alt1 = t.alt[i + 1]; }
      else             { x1 = cx; y1 = cy; age1 = 0; alt1 = curAlt; }
      float r0, g0, b0, r1, g1, b1;
      altColor(t.alt[i], r0, g0, b0); altColor(alt1, r1, g1, b1);
      float a0 = aMax * (1.f - age0 / span), a1 = aMax * (1.f - clamp01(age1 / span));
      float dx = x1 - x0, dy = y1 - y0;
      int steps = (int)(sqrtf(dx * dx + dy * dy) * 2.f) + 1;
      for (int s = 0; s <= steps; s++) {
        float f = (float)s / steps;
        int px = (int)lroundf(x0 + dx * f), py = (int)lroundf(y0 + dy * f);
        if (px == lx && py == ly) continue;
        lx = px; ly = py;
        blendPx(px, py, r0 + (r1 - r0) * f, g0 + (g1 - g0) * f, b0 + (b1 - b0) * f, a0 + (a1 - a0) * f);
      }
    }
  }

  // Flugzeug als Pixel-Sprite (7x7) in 16 Richtungen: von Hand gezeichnet fuer 0, 22.5 und 45 Grad,
  // die uebrigen Richtungen entstehen durch Spiegeln/Drehen und bleiben dadurch pixelgenau.
  // 2 = volle Farbe, 1 = halbe Deckkraft. Dazu ein feiner dunkler Rand gegen Karte und Spuren.
  void plane(float cx, float cy, float trackDeg, float r, float g, float b) {
    static const char* const SPR[3][7] = {
      {"...#...", "...#...", "..+#+..", ".#####.", "#+.#.+#", "...#...", "..###.."},   //  0.0 Grad
      {"....#..", "...+#..", "..+##..", "#####+.", "..+###.", "..#..#.", ".###..."},   // 22.5 Grad
      {"......+", ".....#.", "+####..", "...##..", "..#.#..", ".#..#..", "#...+.."},   // 45.0 Grad (symmetrisch zur Diagonale)
    };
    int k = ((int)lroundf(trackDeg / 22.5f)) & 15, q = k >> 2, m = k & 3;
    const char* const* sp = SPR[m == 3 ? 1 : m];
    uint8_t lv[9][9] = {};                                  // Sprite mit 1 Pixel Rand
    for (int y = 0; y < 7; y++) for (int x = 0; x < 7; x++) {
      char c = sp[y][x];
      if (c == '.') continue;
      int px = x - 3, py = y - 3, t;
      if (m == 3) { t = px; px = -py; py = -t; }            // Spiegeln: 22.5 -> 67.5 Grad
      for (int i = 0; i < q; i++) { t = px; px = -py; py = t; }   // je 90 Grad im Uhrzeigersinn
      lv[py + 4][px + 4] = c == '#' ? 2 : 1;
    }
    int ox = (int)lroundf(cx) - 4, oy = (int)lroundf(cy) - 4;
    for (int y = 0; y < 9; y++) for (int x = 0; x < 9; x++) {
      if (lv[y][x]) continue;
      bool edge = false;
      for (int dy = -1; dy <= 1 && !edge; dy++) for (int dx = -1; dx <= 1; dx++) {
        int yy = y + dy, xx = x + dx;
        if (yy >= 0 && yy < 9 && xx >= 0 && xx < 9 && lv[yy][xx] == 2) { edge = true; break; }
      }
      if (edge) blendPx(ox + x, oy + y, 0, 0, 0, 0.45f);
    }
    for (int y = 0; y < 9; y++) for (int x = 0; x < 9; x++)
      if (lv[y][x]) blendPx(ox + x, oy + y, r, g, b, lv[y][x] == 2 ? 1.f : 0.45f);
  }

  // Hubschrauber: runder Rumpf, Heckausleger gegen die Flugrichtung, zwei drehende Rotorblaetter
  void heli(float cx, float cy, float trackDeg, float r, float g, float b, float rotDeg, bool spin) {
    bool hasTrack = trackDeg >= 0;
    float t = (hasTrack ? trackDeg : 0) * (float)kPi / 180.f, fx = sinf(t), fy = -cosf(t);
    float ra = rotDeg * (float)kPi / 180.f, c1 = cosf(ra), s1 = sinf(ra);
    int x0 = (int)floorf(cx - 4), x1 = (int)ceilf(cx + 4), y0 = (int)floorf(cy - 4), y1 = (int)ceilf(cy + 4);
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
      int hb = 0, hr = 0;
      for (int sy = 0; sy < 3; sy++) for (int sx = 0; sx < 3; sx++) {
        float dx = x + (sx + 0.5f) / 3.f - 0.5f - cx, dy = y + (sy + 0.5f) / 3.f - 0.5f - cy;
        float u = dx * fx + dy * fy, v = dx * -fy + dy * fx;
        bool body = dx * dx + dy * dy <= 1.1f;
        bool tail = hasTrack && u <= -0.6f && u >= -3.2f && fabsf(v) <= 0.4f;
        if (body || tail) { hb++; continue; }
        // zwei Blaetter (4 Spitzen) um rotDeg gedreht
        float p = dx * c1 + dy * s1, q = -dx * s1 + dy * c1;
        bool rotor = (fabsf(q) <= 0.38f && fabsf(p) <= 3.3f) || (fabsf(p) <= 0.38f && fabsf(q) <= 3.3f);
        if (rotor) hr++;
      }
      if (hb >= 4) blendPx(x, y, r, g, b, 1.f);
      else if (hb >= 2) blendPx(x, y, r, g, b, 0.35f);
      else if (hr >= 2) blendPx(x, y, r, g, b, spin ? 0.55f : 0.75f);
    }
  }

  // Ballon: kleiner Kreis mit Korb
  void balloon(float cx, float cy, float r, float g, float b) {
    disc(cx, cy - 0.8f, 1.6f, r, g, b, 1.f);
    blendPx((int)lroundf(cx), (int)lroundf(cy + 1.6f), r, g, b, 0.9f);
  }

  // Hervorhebung unter dem Symbol (Notfall: rote Ringe, Rettung/Polizei: Blaulicht, sonst Gold)
  void drawHighlight(const Aircraft& a, float x, float y) {
    if (!highlight || a.special == SP_NONE) return;
    float ph = animT + (a.hex & 0xFF) * 0.013f;
    if (a.special <= SP_EMERG) {                                    // Notfall: rote, schnelle Ringe
      float u = fmodf(ph, 0.7f) / 0.7f;
      ring(x, y, 3.f + u * 5.f, 255, 30, 30, (1.f - u) * 0.95f);
      disc(x, y, 3.6f, 255, 0, 0, 0.25f + 0.2f * sinf(ph * 9.f));
    } else if (a.special == SP_RESCUE || a.special == SP_POLICE) {   // Blaulicht: Doppelblitz
      float u = fmodf(ph, 1.0f);
      bool on = u < 0.08f || (u > 0.16f && u < 0.24f);
      if (on) disc(x, y, 4.2f, 40, 90, 255, 0.55f);
      ring(x, y, 4.f, 40, 90, 255, on ? 0.9f : 0.25f);
    } else {                                                         // Militaer/selten/Ballon: goldener Schein
      float p = 0.5f + 0.5f * sinf(ph * 3.f);
      disc(x, y, 4.3f, 255, 190, 40, 0.10f + 0.12f * p);
      ring(x, y, 4.3f, 255, 200, 60, 0.35f + 0.45f * p);
    }
  }
  static void spColor(uint8_t sp, float& r, float& g, float& b) {
    if (sp <= SP_EMERG && sp != SP_NONE) { r = 255; g = 70; b = 60; }
    else if (sp == SP_RESCUE || sp == SP_POLICE) { r = 110; g = 160; b = 255; }
    else { r = 255; g = 200; b = 60; }
  }
  const char* spLabel(const Aircraft& a) const {
    switch (a.special) {
      case SP_HIJACK:   return german ? "ENTFUEHRT" : "HIJACK";
      case SP_RADIO:    return german ? "FUNKAUSF." : "NORDO";
      case SP_EMERG:    return german ? "NOTFALL" : "EMERGENCY";
      case SP_RESCUE:   return german ? "RETTUNG" : "RESCUE";
      case SP_POLICE:   return german ? "POLIZEI" : "POLICE";
      case SP_MIL:      return german ? "MILITAER" : "MILITARY";
      case SP_RARE:     return german ? "SELTEN" : "RARE";
      case SP_BALLOON:  return german ? "BALLON" : "BALLOON";
      case SP_INTEREST: return german ? "BESONDERS" : "SPECIAL";
    }
    return "";
  }

  // ------------------------------------------------------------ Formatierung
  void fmtAlt(const Aircraft& a, char* o, size_t cap) const {
    if (a.altFt == ALT_GROUND) { snprintf(o, cap, "%s", german ? "BODEN" : "GND"); return; }
    if (a.altFt == ALT_NONE)   { snprintf(o, cap, "---"); return; }
    if (aviation) { if (a.altFt >= 10000) snprintf(o, cap, "FL%03d", (int)((a.altFt + 50) / 100)); else snprintf(o, cap, "%dFT", (int)a.altFt); }
    else snprintf(o, cap, "%dM", (int)lroundf(a.altFt * 0.3048f / 10.f) * 10);
  }
  void fmtSpeed(const Aircraft& a, char* o, size_t cap) const {
    if (a.gs < 0) { o[0] = 0; return; }
    if (aviation) snprintf(o, cap, "%dKT", (int)lroundf(a.gs));
    else          snprintf(o, cap, "%dKMH", (int)lroundf(a.gs * 1.852f));
  }

  // ------------------------------------------------------------ Zeichnen
  void render(uint32_t nowMs) {
    if (!hasData()) { drawStatus(); return; }
    for (int i = 0; i < PX; i++) { fb[i * 3] = base[i * 3]; fb[i * 3 + 1] = base[i * 3 + 1]; fb[i * 3 + 2] = base[i * 3 + 2]; }
    if (mirror) mmask.apply(fb);

    // Entfernungsring (halber Radius) und Standort
    ring(31.5f, 31.5f, 16.f, 120, 140, 170, 0.45f, 2);
    disc(31.5f, 31.5f, 1.3f, 0, 0, 0, 0.7f);
    disc(31.5f, 31.5f, 0.8f, 255, 60, 60);

    float sx = 0, sy = 0; bool selVis = false;
    const Aircraft* sa = (sel >= 0 && sel < n) ? &ac[ord[sel]] : nullptr;
    int vis = 0;
    // zuerst Bodenverkehr, dann nach Hoehe (hohe Flugzeuge oben)
    int idx[MAX_AC];
    for (int i = 0; i < n; i++) idx[i] = i;
    for (int i = 1; i < n; i++) { int v = idx[i]; int j = i; while (j > 0 && ac[idx[j - 1]].altFt > ac[v].altFt) { idx[j] = idx[j - 1]; j--; } idx[j] = v; }
    if (sa) {                                             // gezeigtes Flugzeug zuletzt = obenauf
      for (int k = 0; k < n - 1; k++) if (&ac[idx[k]] == sa) { int v = idx[k]; memmove(&idx[k], &idx[k + 1], sizeof(int) * (n - 1 - k)); idx[n - 1] = v; break; }
    }
    for (int k = 0; k < n && !stale; k++) {
      const Aircraft& a = ac[idx[k]];
      float x, y; project(a, nowMs, x, y);
      if (x >= 0 && x <= W - 1 && y >= MAP_Y0 && y <= MAP_Y1) vis++;
      if (x < -4 || x > 67 || y < -4 || y > 67) continue;
      bool isSel = (&a == sa);
      float r, g, b; altColor(a.altFt, r, g, b);
      if (isSel) { sx = x; sy = y; selVis = true; }
      drawHighlight(a, x, y);
      bool emBlink = highlight && a.special != SP_NONE && a.special <= SP_EMERG && fmodf(animT, 0.5f) < 0.25f;
      if (emBlink) { r = 255; g = 40; b = 40; }
      if (a.kind == K_HELI) {                             // Hubschrauber: Spur, dann Symbol mit Rotor
        bool air = a.altFt != ALT_GROUND;
        const Trail* tr = (trailSec && air) ? findTrail(a.hex) : nullptr;
        if (tr && tr->n) drawTrail(*tr, x, y, a.altFt, isSel, nowMs);
        float rot = air ? fmodf(animT * 420.f + (a.hex & 0xFF), 90.f) : 20.f;
        heli(x, y, a.track, isSel ? 255 : r, isSel ? 255 : g, isSel ? 255 : b, rot, air);
        continue;
      }
      if (a.kind == K_BALLOON) { balloon(x, y, isSel ? 255 : r, isSel ? 255 : g, isSel ? 255 : b); continue; }
      if (a.altFt == ALT_GROUND || a.track < 0) {         // Boden / ohne Kurs: nur ein Punkt
        disc(x, y, 0.8f, r, g, b, isSel ? 1.f : 0.8f);
        continue;
      }
      const Trail* tr = trailSec ? findTrail(a.hex) : nullptr;
      if (tr && tr->n) drawTrail(*tr, x, y, a.altFt, isSel, nowMs);
      if (!tr || tr->n < 2) {
        // noch keine Flugbahn: kurzer Kondensstreifen gegen die Flugrichtung, Laenge nach Geschwindigkeit
        float t = a.track * (float)kPi / 180.f, fx = sinf(t), fy = -cosf(t);
        float len = a.gs > 0 ? a.gs / 70.f : 2.f; if (len < 2) len = 2; if (len > 7) len = 7;
        for (float d = 3.6f; d < 3.6f + len; d += 0.5f)
          blendPx((int)lroundf(x - fx * d), (int)lroundf(y - fy * d), r, g, b, 0.30f * (1.f - (d - 3.6f) / len));
      }
      if (isSel) plane(x, y, a.track, 255, 255, 255);
      else       plane(x, y, a.track, r, g, b);
    }
    if (selVis) {                                         // pulsierender Ring um das gezeigte Flugzeug
      float u = fmodf(animT, 1.2f) / 1.2f;
      ring(sx, sy, 4.5f + u * 3.f, 255, 255, 255, (1.f - u) * 0.8f);
    }

    // Kopfzeile: Uhrzeit | Flugzeug-Symbol + Anzahl
    band(0, 7);
    char b1[24], b2[16];
    if (liveUtc > 0) {
      int64_t lt = germanLocal(liveUtc); int sod = (int)(((lt % 86400) + 86400) % 86400);
      snprintf(b1, sizeof b1, "%02d:%02d", sod / 3600, (sod / 60) % 60);
      text(2, 1, b1, 255, 255, 255);
    } else text(2, 1, german ? "FLUG" : "FLY", 255, 255, 255);
    visibleCount = stale ? 0 : vis;
    snprintf(b2, sizeof b2, "%d", visibleCount);
    int cx = 62 - textW(b2);
    text(cx, 1, b2, 255, 200, 60);
    static const uint8_t ICON[5] = {0x04, 0x0E, 0x1F, 0x04, 0x0E};   // kleines Flugzeug
    for (int r = 0; r < 5; r++) for (int c = 0; c < 5; c++) if (ICON[r] & (0x10 >> c)) blendPx(cx - 7 + c, 1 + r, 255, 200, 60, 1.f);

    // Fusszeile: gezeigtes Flugzeug
    band(52, 63);
    if (stale) { textC(53, german ? "KEINE DATEN" : "NO DATA", 255, 150, 90); if (errText[0]) textC(59, errText, 190, 200, 215); return; }
    if (!sa) { textC(55, german ? "KEIN FLUGZEUG" : "NO AIRCRAFT", 150, 160, 175); return; }
    float r, g, b; altColor(sa->altFt, r, g, b);
    text(1, 53, sa->cs, 255, 255, 255);
    fmtAlt(*sa, b1, sizeof b1);
    text(63 - textW(b1), 53, b1, r, g, b);
    // untere Zeile abwechselnd: Typ + Entfernung, dann Route (Start>Ziel) + Geschwindigkeit;
    // bei besonderen Flugzeugen zuerst die Besonderheit (z.B. MILITAER, RETTUNG) in Signalfarbe
    bool sp = isSp(*sa);
    float ph = fmodf(selT, cycleSec) / cycleSec;
    bool firstHalf = ph < 0.5f;
    char rt[12];
    bool hasRoute = routes && routes->lookup(sa->cs, rt, sizeof rt);
    const char* tn = sa->type[0] ? typeName(sa->type) : (sa->kind == K_HELI ? (german ? "HUBSCHR." : "HELI") : "?");
    if (sp && (ph < 0.34f || (!hasRoute && ph >= 0.67f))) {
      float cr, cg, cb; spColor(sa->special, cr, cg, cb);
      text(1, 59, sa->special == SP_RARE ? tn : spLabel(*sa), cr, cg, cb);
    }
    else if (!firstHalf && hasRoute) text(1, 59, rt, 255, 225, 150);
    else                        text(1, 59, tn, 140, 170, 210);
    bool showDist = firstHalf || sa->gs < 0;
    if (showDist) {
      float x, y; project(*sa, nowMs, x, y);
      float km = hypotf(x - 31.5f, y - 31.5f) * radiusKm / 32.f;
      snprintf(b2, sizeof b2, "%dKM", (int)lroundf(km));
    } else fmtSpeed(*sa, b2, sizeof b2);
    text(63 - textW(b2), 59, b2, 190, 200, 215);
  }

  void drawStatus() {
    if (base) { for (int i = 0; i < PX * 3; i++) fb[i] = base[i] / 2; }
    else makePlainBase(fb);
    if (mirror) mmask.apply(fb);
    textC(20, german ? "FLUGRADAR" : "FLIGHT RADAR", 255, 255, 255);
    const char* s = status == S_NO_WIFI ? (german ? "KEIN WLAN" : "NO WIFI")
                  : status == S_ERROR   ? (german ? "FEHLER" : "ERROR")
                                        : (german ? "LADE..." : "LOADING...");
    textC(30, s, 205, 210, 220);
    if (status == S_ERROR && errText[0]) textC(40, errText, 255, 150, 90);
    if (status == S_LOADING) {
      int p = (int)(animT * 4) % 3;
      for (int i = 0; i < 3; i++) disc(26.f + i * 6, 46.f, 1.2f, 255, 200, 60, i == p ? 1.f : 0.3f);
    }
  }
};

}  // namespace fr
