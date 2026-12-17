#pragma once
// ============================================================================
//  wf_render.h - Render-Engine "Uhr" (Watchface im Apple-Stil, 64x64), ohne WLED-Abhaengigkeiten
//
//  Aufbau (wie der Sperrbildschirm):
//   Zeile 13     : Datum, z.B. "SA., 12. DEZEMBER" (kuerzt sich selbst, wenn es zu breit wird)
//   Zeile 25-39  : Uhrzeit in der 3x5-Schrift der anderen Effekte (dreifach), Farbverlauf von oben nach unten
//   Zeile 47     : naechster Sonnenauf- bzw. -untergang (Symbol + Uhrzeit)
//  Hintergrund   : Himmelsverlauf mit zwei langsam wandernden Lichtflecken; die Farben folgen dem
//                  Sonnenstand (Nacht -> blaue Stunde -> Morgen-/Abenddaemmerung -> goldene Stunde -> Tag).
//  Lichtsensor   : heller Raum -> kraeftigerer Hintergrund; dunkler Raum -> dunkler und waermer
//                  ("Night Shift"); sehr dunkel -> roter Nachtmodus wie StandBy (schwarz, rote Ziffern).
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "um_mirror.h"

namespace wf {

constexpr int W = 64, H = 64, PX = W * H;

static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)(v + 0.5f)); }
static inline float smooth(float t) { t = clamp01(t); return t * t * (3.f - 2.f * t); }

// ------------------------------------------------------------ Zeit/Datum
inline int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
inline void civilFromDays(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)(yoe + era * 400 + (m <= 2));
}
// UTC -> deutsche Ortszeit (MEZ/MESZ), EU-Regel, unabhaengig von der WLED-Zeitzone
inline int64_t germanLocal(int64_t utc) {
  auto lastSunday = [](int y, int m) -> int64_t { int64_t d = daysFromCivil(y, m, 31); return d - ((d % 7) + 7 + 4) % 7; };
  int64_t days = utc >= 0 ? utc / 86400 : (utc - 86399) / 86400;
  int y, m, d; civilFromDays(days, y, m, d);
  int64_t start = lastSunday(y, 3) * 86400 + 3600, end = lastSunday(y, 10) * 86400 + 3600;
  return utc + ((utc >= start && utc < end) ? 7200 : 3600);
}

// ------------------------------------------------------------ Sonnenstand
// Hoehe der Sonne ueber dem Horizont in Grad; morning = Sonne steht im Osten (Vormittag)
inline float sunElevation(int64_t utc, float lat, float lon, bool* morning = nullptr) {
  const double R = 3.14159265358979 / 180.0;
  double d = utc / 86400.0 - 10957.5;                       // Tage seit J2000
  double g = (357.529 + 0.98560028 * d) * R, q = 280.459 + 0.98564736 * d;
  double L = (q + 1.915 * sin(g) + 0.020 * sin(2 * g)) * R, e = (23.439 - 0.00000036 * d) * R;
  double ra = atan2(cos(e) * sin(L), cos(L)) / R, dec = asin(sin(e) * sin(L));
  double gmst = fmod(18.697374558 + 24.06570982441908 * d, 24.0);
  double ha = fmod(gmst * 15.0 + lon - ra, 360.0); if (ha < 0) ha += 360.0;
  if (morning) *morning = ha > 180.0;
  double la = lat * R;
  return (float)(asin(sin(la) * sin(dec) + cos(la) * cos(dec) * cos(ha * R)) / R);
}

// ------------------------------------------------------------ Paletten
// je Palette: Himmel oben, Himmel unten, Lichtfleck 1, Lichtfleck 2, Ziffern oben, Ziffern unten, Datum
enum { C_TOP, C_BOT, C_B1, C_B2, C_DT, C_DB, C_DATE, NC };
typedef float Pal[NC][3];
static const Pal P_NIGHT = {{2,3,12},{6,8,26},{18,20,64},{36,16,58},{215,222,255},{140,155,235},{150,160,210}};
static const Pal P_BLUE  = {{5,8,34},{28,22,72},{60,46,150},{120,56,140},{235,228,255},{180,160,255},{185,175,235}};
static const Pal P_DAWN  = {{20,26,80},{150,70,80},{220,100,130},{240,150,100},{255,246,240},{255,200,180},{255,210,200}};
static const Pal P_DUSK  = {{26,14,64},{160,56,34},{230,70,90},{250,130,40},{255,240,225},{255,180,125},{255,200,170}};
static const Pal P_GOLDM = {{40,80,150},{170,120,80},{250,180,110},{120,170,240},{255,255,250},{255,225,190},{255,235,215}};
static const Pal P_GOLDE = {{40,50,120},{170,90,40},{255,140,60},{220,90,120},{255,248,235},{255,205,150},{255,225,195}};
static const Pal P_DAY   = {{14,52,120},{50,110,170},{40,140,230},{110,200,255},{255,255,255},{205,232,255},{215,235,255}};

inline void palFor(float elev, bool morning, Pal& out) {
  struct K { float e; const Pal* p; };
  const K k[5] = {{-18, &P_NIGHT}, {-10, &P_BLUE}, {-3, morning ? &P_DAWN : &P_DUSK}, {4, morning ? &P_GOLDM : &P_GOLDE}, {14, &P_DAY}};
  if (elev <= k[0].e) { memcpy(out, *k[0].p, sizeof(Pal)); return; }
  for (int i = 1; i < 5; i++) if (elev <= k[i].e) {
    float t = smooth((elev - k[i - 1].e) / (k[i].e - k[i - 1].e));
    for (int c = 0; c < NC; c++) for (int j = 0; j < 3; j++)
      out[c][j] = (*k[i - 1].p)[c][j] + ((*k[i].p)[c][j] - (*k[i - 1].p)[c][j]) * t;
    return;
  }
  memcpy(out, *k[4].p, sizeof(Pal));
}

// ------------------------------------------------------------ 3x5-Schrift (proportional fuer . , : Leerzeichen)
static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ /,";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0},{1,1,2,4,4},{0,0,0,1,2}
};
static inline int glyphIdx(char c) { const char* q = c ? strchr(FONT_CHARS, c) : nullptr; return q ? (int)(q - FONT_CHARS) : 41; }
static inline int glyphW(char c) { return (c == '.' || c == ':') ? 1 : (c == ' ' || c == ',') ? 2 : 3; }
static inline int textW(const char* s) { int w = 0; for (; *s; s++) w += glyphW(*s) + 1; return w ? w - 1 : 0; }

class Renderer {
 public:
  bool  mirror = true;
  bool  german = true;
  bool  showSun = true;
  UmMirror mmask;

  // Eingaben (vom Usermod je Frame gesetzt)
  int64_t utc = 0;              // 0 = Uhrzeit unbekannt
  float   lat = 50.7753f, lon = 6.0839f;
  int     ldrRaw = -1;          // 0..4095, -1 = kein Sensor
  int     nightLdr = 30;        // darunter roter Nachtmodus (0 = aus)
  int8_t  nightCtl = -1;        // Nachtmodus von mirror_control: -1 = nicht vorhanden (dann Lichtsensor), 0/1

  // Zustand fuer die Info-Seite
  float   elevation = 0;        // Sonnenhoehe
  float   light = 0.6f;         // 0..1, geglaettetes Raumlicht
  float   redMode = 0;          // 0..1, Anteil Nachtmodus
  const char* phase = "";

  Renderer() { memset(fb, 0, sizeof fb); memset(tmask, 0, sizeof tmask); }

  void step(float dt) {
    anim += dt;
    // Raumlicht (logarithmisch, wie das Auge) weich nachfuehren
    float target = ldrRaw >= 0 ? clamp01(log10f(1.f + ldrRaw) / log10f(4096.f)) : 0.6f;
    light += (target - light) * clamp01(dt / 2.5f);
    // Nachtmodus: vom Zeitfenster (mirror_control), sonst Lichtsensor mit Hysterese; Ueberblendung ~1,5 s
    if (nightCtl >= 0) redOn = nightCtl == 1;
    else if (nightLdr > 0 && ldrRaw >= 0) {
      if (ldrRaw < nightLdr) redOn = true;
      else if (ldrRaw > nightLdr + nightLdr / 2 + 5) redOn = false;
    } else redOn = false;
    redMode += ((redOn ? 1.f : 0.f) - redMode) * clamp01(dt / 1.5f);
    render();
  }
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[PX * 3];
  uint8_t tmask[PX];            // Deckkraft der Uhrzeit (0..255), nur bei Minutenwechsel neu
  float   anim = 0;
  bool    redOn = false;
  char    tStr[8] = "";
  int     tTop = 25;              // Uhrzeit: 3x5-Schrift dreifach (15 px hoch), wie die grossen Zahlen der anderen Effekte
  int64_t sunCalcAt = -1, sunNext = 0; bool sunNextRise = false;

  // ---------------- Uhrzeit-Maske: dieselbe 3x5-Schrift wie die anderen Effekte, dreifach skaliert
  static constexpr int SC = 3, DH = 5 * SC;
  void buildTime(const char* s) {
    memset(tmask, 0, sizeof tmask);
    int x = (W - textW(s) * SC) / 2;
    for (; *s; s++) {
      const uint8_t* gl = FONT[glyphIdx(*s)];
      int w = glyphW(*s);
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++) {
        if (!(gl[row] & (4 >> col))) continue;
        int xx = w == 3 ? col : (w == 1 ? 0 : col - 1);
        if (xx < 0 || xx >= w) continue;
        for (int dy = 0; dy < SC; dy++) for (int dx = 0; dx < SC; dx++) {
          int px = x + xx * SC + dx, py = tTop + row * SC + dy;
          if ((unsigned)px < (unsigned)W && (unsigned)py < (unsigned)H) tmask[py * W + px] = 255;
        }
      }
      x += (w + 1) * SC;
    }
  }

  // ---------------- Zeichnen
  inline void blend(int x, int y, float r, float g, float b, float a) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || a <= 0) return;
    if (a > 1) a = 1;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + (r - q[0]) * a); q[1] = u8(q[1] + (g - q[1]) * a); q[2] = u8(q[2] + (b - q[2]) * a);
  }
  void text(int x, int y, const char* s, float r, float g, float b, float a = 1.f) {
    for (; *s; s++) {
      const uint8_t* gl = FONT[glyphIdx(*s)];
      int w = glyphW(*s);
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++) {
        if (!(gl[row] & (4 >> col))) continue;
        int xx = w == 3 ? col : (w == 1 ? 0 : col - 1);     // schmale Zeichen: mittlere Spalte(n)
        if (xx < 0 || xx >= w) continue;
        blend(x + xx, y + row, r, g, b, a);
      }
      x += w + 1;
    }
  }
  static void mix3(const float* a, const float* b, float t, float* o) { for (int i = 0; i < 3; i++) o[i] = a[i] + (b[i] - a[i]) * t; }

  void nextSunEvent() {                                     // naechster Auf-/Untergang (-0,833 Grad), alle 5 min neu
    if (sunCalcAt >= 0 && utc >= sunCalcAt && utc - sunCalcAt < 300 && (sunNext == 0 || utc < sunNext)) return;
    sunCalcAt = utc; sunNext = 0;
    float prev = sunElevation(utc, lat, lon) + 0.833f;
    for (int64_t t = utc + 120; t < utc + 26 * 3600; t += 120) {
      float e = sunElevation(t, lat, lon) + 0.833f;
      if ((prev < 0) != (e < 0)) {                          // Nulldurchgang, linear verfeinern
        sunNext = t - 120 + (int64_t)(120.f * prev / (prev - e));
        sunNextRise = e > prev;
        return;
      }
      prev = e;
    }
  }

  void render() {
    // --- Farben bestimmen
    bool morning = true;
    elevation = utc ? sunElevation(utc, lat, lon, &morning) : -30.f;
    Pal pal; palFor(elevation, morning, pal);
    phase = elevation < -12 ? "Nacht" : elevation < -4 ? "blaue Stunde" : elevation < 3 ? (morning ? "Morgendaemmerung" : "Abenddaemmerung")
          : elevation < 12 ? "goldene Stunde" : "Tag";
    float bgK = (0.30f + 0.70f * light) * (1.f - redMode);              // Raumlicht -> Hintergrundhelligkeit
    float warm = clamp01((0.6f - light) / 0.5f) * (elevation < 0 ? 1.f : 0.4f);   // "Night Shift"
    static const float WT[3] = {255, 205, 150}, WB[3] = {255, 160, 90}, WD[3] = {255, 200, 150};
    float dTop[3], dBot[3], dDate[3];
    mix3(pal[C_DT], WT, warm * 0.6f, dTop); mix3(pal[C_DB], WB, warm * 0.6f, dBot); mix3(pal[C_DATE], WD, warm * 0.5f, dDate);
    static const float RT[3] = {150, 22, 12}, RB[3] = {120, 12, 5}, RD[3] = {110, 14, 7};
    mix3(dTop, RT, redMode, dTop); mix3(dBot, RB, redMode, dBot); mix3(dDate, RD, redMode, dDate);

    // --- Hintergrund: Himmelsverlauf + zwei wandernde Lichtflecken (separierbare Gaussglocken)
    float b1x = 20 + 8 * sinf(anim * 0.021f * 10), b1y = 44 + 5 * cosf(anim * 0.017f * 10);
    float b2x = 46 + 7 * cosf(anim * 0.013f * 10), b2y = 26 + 6 * sinf(anim * 0.019f * 10);
    float g1x[W], g1y[H], g2x[W], g2y[H];
    const float s1 = 2.f * (22 * .55f) * (22 * .55f), s2 = 2.f * (20 * .55f) * (20 * .55f);
    for (int i = 0; i < W; i++) { g1x[i] = expf(-(i - b1x) * (i - b1x) / s1); g2x[i] = expf(-(i - b2x) * (i - b2x) / s2); }
    for (int i = 0; i < H; i++) { g1y[i] = expf(-(i - b1y) * (i - b1y) / s1); g2y[i] = expf(-(i - b2y) * (i - b2y) / s2); }
    for (int y = 0; y < H; y++) {
      float t = y / 63.f, row[3];
      mix3(pal[C_TOP], pal[C_BOT], t, row);
      for (int x = 0; x < W; x++) {
        float c[3] = {row[0], row[1], row[2]};
        float a1 = g1x[x] * g1y[y] * 0.55f, a2 = g2x[x] * g2y[y] * 0.55f;
        for (int j = 0; j < 3; j++) { c[j] += (pal[C_B1][j] - c[j]) * a1; c[j] += (pal[C_B2][j] - c[j]) * a2; }
        uint8_t* q = &fb[(y * W + x) * 3];
        q[0] = u8(c[0] * bgK); q[1] = u8(c[1] * bgK); q[2] = u8(c[2] * bgK);
      }
    }
    if (mirror) mmask.apply(fb);

    // --- Uhrzeit (Maske nur bei Aenderung neu)
    char ts[8];
    int64_t lt = utc ? germanLocal(utc) : 0;
    if (utc) { int sod = (int)(((lt % 86400) + 86400) % 86400); snprintf(ts, sizeof ts, "%d:%02d", sod / 3600, (sod / 60) % 60); }
    else snprintf(ts, sizeof ts, "-:--");
    if (strcmp(ts, tStr)) { snprintf(tStr, sizeof tStr, "%s", ts); buildTime(tStr); }
    float shadowK = 0.45f * (1.f - redMode);                 // Schatten 1 px versetzt, wie bei den anderen Effekten
    if (shadowK > 0) for (int y = H - 1; y >= 1; y--) for (int x = W - 1; x >= 1; x--)
      if (tmask[(y - 1) * W + x - 1]) blend(x, y, 0, 0, 0, shadowK);
    for (int y = tTop; y < tTop + DH && y < H; y++) {
      float t = clamp01((y - tTop) / (float)(DH - 1)), c[3];
      mix3(dTop, dBot, t, c);
      for (int x = 0; x < W; x++) { uint8_t m = tmask[y * W + x]; if (m) blend(x, y, c[0], c[1], c[2], m / 255.f); }
    }

    // --- Datum
    if (utc) {
      static const char* const WDE[7] = {"MONTAG", "DIENSTAG", "MITTWOCH", "DONNERSTAG", "FREITAG", "SAMSTAG", "SONNTAG"};
      static const char* const WDS[7] = {"MO.", "DI.", "MI.", "DO.", "FR.", "SA.", "SO."};
      static const char* const MDE[12] = {"JANUAR", "FEBRUAR", "MAERZ", "APRIL", "MAI", "JUNI", "JULI", "AUGUST", "SEPTEMBER", "OKTOBER", "NOVEMBER", "DEZEMBER"};
      static const char* const MDS[12] = {"JAN.", "FEB.", "MAERZ", "APR.", "MAI", "JUNI", "JULI", "AUG.", "SEPT.", "OKT.", "NOV.", "DEZ."};
      static const char* const WEN[7] = {"MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY", "SUNDAY"};
      static const char* const WES[7] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
      static const char* const MEN[12] = {"JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
      static const char* const MES[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
      int64_t days = lt >= 0 ? lt / 86400 : (lt - 86399) / 86400;
      int y, m, d; civilFromDays(days, y, m, d);
      int wd = (int)(((days + 3) % 7 + 7) % 7);               // 1970-01-01 war ein Donnerstag; 0 = Montag
      char cand[4][40];
      if (german) {
        snprintf(cand[0], 40, "%s, %d. %s", WDE[wd], d, MDE[m - 1]);
        snprintf(cand[1], 40, "%s %d. %s", WDS[wd], d, MDE[m - 1]);
        snprintf(cand[2], 40, "%s, %d. %s", WDE[wd], d, MDS[m - 1]);
        snprintf(cand[3], 40, "%s %d. %s", WDS[wd], d, MDS[m - 1]);
      } else {
        snprintf(cand[0], 40, "%s, %s %d", WEN[wd], MEN[m - 1], d);
        snprintf(cand[1], 40, "%s, %s %d", WES[wd], MEN[m - 1], d);
        snprintf(cand[2], 40, "%s, %s %d", WEN[wd], MES[m - 1], d);
        snprintf(cand[3], 40, "%s %s %d", WES[wd], MES[m - 1], d);
      }
      const char* ds = cand[3];
      for (int i = 0; i < 4; i++) if (textW(cand[i]) <= 60) { ds = cand[i]; break; }
      text((W - textW(ds)) / 2, 13, ds, dDate[0], dDate[1], dDate[2], 0.95f);
    }

    // --- naechster Sonnenauf-/untergang
    if (showSun && utc) {
      nextSunEvent();
      if (sunNext) {
        int sod = (int)(((germanLocal(sunNext) % 86400) + 86400) % 86400);
        char b[8]; snprintf(b, sizeof b, "%d:%02d", sod / 3600, (sod / 60) % 60);
        int w = 11 + 3 + textW(b), x = (W - w) / 2, y = 47;
        float ic[3] = {255, 190, 70}; mix3(ic, RD, redMode, ic);
        float k = 0.85f;
        // Pfeil (hoch = Aufgang, runter = Untergang)
        static const uint8_t UP[5] = {2, 7, 2, 2, 2}, DN[5] = {2, 2, 2, 7, 2};
        const uint8_t* ar = sunNextRise ? UP : DN;
        for (int r = 0; r < 5; r++) for (int c = 0; c < 3; c++) if (ar[r] & (4 >> c)) blend(x + c, y + r, dDate[0], dDate[1], dDate[2], k);
        // halbe Sonne ueber dem Horizont
        static const uint8_t SUN[5] = {0x00, 0x1C, 0x3E, 0x7F, 0x00};
        for (int r = 0; r < 4; r++) for (int c = 0; c < 7; c++) if (SUN[r] & (0x40 >> c)) blend(x + 4 + c, y + r, ic[0], ic[1], ic[2], k);
        for (int c = -1; c < 8; c++) blend(x + 4 + c, y + 4, dDate[0], dDate[1], dDate[2], 0.6f);
        text(x + 14, y, b, dDate[0], dDate[1], dDate[2], k);
      }
    }
  }
};

}  // namespace wf
