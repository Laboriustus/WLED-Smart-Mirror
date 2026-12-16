#pragma once
// ============================================================================
//  aq_render.h - Render-Engine "Luft & Pollen" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//  Seite 1: Europaeischer Luftqualitaetsindex (EAQI) gross mit Bewertung und Farbskala,
//           Feinstaub PM2.5 / PM10, Stickstoffdioxid, Ozon, UV-Index (Tageshoechstwert)
//  Seite 2: Pollenflug heute und morgen (Erle, Birke, Graeser, Beifuss, Ambrosia), je 4 Stufen
//  Hintergrund: weich animiertes Licht, Farbe nach Luftqualitaet (tuerkis gut ... violett schlecht)
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "um_mirror.h"

namespace aq {

constexpr int W = 64, H = 64, NPOL = 5;
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK };

struct Data {
  bool    valid = false;
  float   eaqi = -1, pm25 = -1, pm10 = -1, no2 = -1, o3 = -1;   // -1 = unbekannt
  float   uvMax = -1;                    // UV-Index, Hoechstwert heute
  uint8_t wday[2] = {0, 1};              // Wochentag heute/morgen (0 = Sonntag)
  float   pol[NPOL][2] = {};             // Pollen je Art: Tageshoechstwert heute/morgen (Koerner/m3)
  bool    polAvail = false;              // ueberhaupt Pollendaten geliefert
};

// ----------------------------------------------------------------- Bewertungen
// EAQI-Stufen (EEA): 0-20 sehr gut, 20-40 gut, 40-60 maessig, 60-80 schlecht, 80-100 sehr schlecht, >100 extrem
static const float BAND_C[6][3] = {{80,240,230},{80,210,150},{240,225,60},{255,90,70},{230,40,110},{170,70,230}};
inline int aqiBand(float v) { return v < 20 ? 0 : v < 40 ? 1 : v < 60 ? 2 : v < 80 ? 3 : v < 100 ? 4 : 5; }
// Teilindex eines Schadstoffs (Grenzen der EAQI-Stufen in ug/m3)
inline int subBand(int kind, float v) {
  static const float T[4][5] = {{10,20,25,50,75},{20,40,50,100,150},{40,90,120,230,340},{50,100,130,240,380}};
  int b = 0; for (int i = 0; i < 5; i++) if (v >= T[kind][i]) b = i + 1;
  return b;
}
// UV: 0-2 niedrig, 3-5 mittel, 6-7 hoch, 8-10 sehr hoch, 11+ extrem
inline int uvBand(float v) { int u = (int)lroundf(v); return u <= 2 ? 0 : u <= 5 ? 1 : u <= 7 ? 2 : u <= 10 ? 3 : 4; }
static const float UV_C[5][3] = {{90,220,110},{240,225,60},{255,150,40},{255,70,60},{190,90,255}};

// Pollenstufen 0 (keine) .. 4 (sehr hoch), Schwellen in Koerner/m3 (Anhaltswerte)
static const float POL_T[NPOL][4] = {{1,15,90,300},{1,15,90,300},{1,10,50,150},{1,10,30,80},{1,5,15,50}};
inline int polLevel(int k, float v) { int l = 0; for (int i = 0; i < 4; i++) if (v >= POL_T[k][i]) l = i + 1; return l; }
static const float POL_C[5][3] = {{255,255,255},{90,220,110},{240,225,60},{255,140,40},{255,60,60}};

// ----------------------------------------------------------------- Font 3x5
static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ /";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{2,5,2,5,2},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0},{1,1,2,4,4}
};
constexpr int GLYPH_SPACE = 41;

static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }
static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// ------------------------------------------------- Hintergrundfarben nach Luftqualitaet
enum { P_TOP = 0, P_BOT = 3, P_B1 = 6, P_B2 = 9, P_B3 = 12, NP = 15 };
inline void paletteFor(float eaqi, float* p) {
  // Farbe stufenlos zwischen den Stufenmitten 10, 30, 50, 70, 90, 110
  float t = (eaqi - 10.f) / 20.f; if (t < 0) t = 0; if (t > 5) t = 5;
  int i = (int)t; if (i > 4) i = 4; float f = t - i;
  float c[3];
  for (int k = 0; k < 3; k++) c[k] = BAND_C[i][k] + (BAND_C[i + 1][k] - BAND_C[i][k]) * f;
  for (int k = 0; k < 3; k++) {
    p[P_TOP + k] = 3 + c[k] * 0.05f;
    p[P_BOT + k] = 4 + c[k] * 0.13f;
    p[P_B1 + k]  = c[k];
    p[P_B2 + k]  = c[k] * 0.6f + (k == 0 ? 60 : k == 1 ? 120 : 255) * 0.4f;   // Richtung Blau
    p[P_B3 + k]  = c[k] * 0.75f + 255 * 0.25f;                                 // heller
  }
}

// ============================================================================
class Renderer {
 public:
  bool    german  = true;
  bool    mirror = true;                 // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  uint8_t pageSec = 8;                   // Anzeigedauer je Seite
  bool    showPollen = true;             // Seite 2 (Pollen) anzeigen
  uint8_t status  = S_LOADING;
  char    errText[24] = "";

  Renderer() { memset(fb, 0, sizeof fb); paletteFor(15, p); memcpy(tgt, p, sizeof p); }

  void setData(const Data& d) {
    bool first = !cur.valid;
    cur = d;
    paletteFor(d.eaqi >= 0 ? d.eaqi : 15, tgt);
    if (first) memcpy(p, tgt, sizeof p);
  }

  void step(float dt) {
    animT += dt;
    float k = 1.f - expf(-dt / 1.5f);
    for (int i = 0; i < NP; i++) p[i] += (tgt[i] - p[i]) * k;
    updatePage(dt);
    render();
  }
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[W * H * 3];
  float   p[NP], tgt[NP];
  float   animT = 0, ga = 1.f, pageTimer = 0, fadeT = 1;
  int     page = 0, prevPage = 0; bool fading = false;
  Data    cur;

  // ---------------------------------------------------------------- Pixel
  inline void blendPx(int x, int y, float r, float g, float b, float a) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || a <= 0) return;
    a *= ga; if (a > 1) a = 1;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + (r - q[0]) * a); q[1] = u8(q[1] + (g - q[1]) * a); q[2] = u8(q[2] + (b - q[2]) * a);
  }
  inline void addPx(int x, int y, float r, float g, float b) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + r); q[1] = u8(q[1] + g); q[2] = u8(q[2] + b);
  }
  void darken(int yStart, int yFull, float fullF) {
    for (int y = yStart; y < H; y++) {
      float f = y >= yFull ? fullF : 1.f - (1.f - fullF) * (y - yStart + 1) / (float)(yFull - yStart + 1);
      f = 1.f - (1.f - f) * ga;
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = u8(q[0] * f); q[1] = u8(q[1] * f); q[2] = u8(q[2] * f); }
    }
  }
  void rect(int x0, int y0, int w, int h, float r, float g, float b, float a) {
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) blendPx(x, y, r, g, b, a);
  }

  // ---------------------------------------------------------------- Text
  static int glyph(char c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    const char* q = c ? strchr(FONT_CHARS, c) : nullptr;
    return q ? (int)(q - FONT_CHARS) : GLYPH_SPACE;
  }
  static int textW(const char* s, int sc = 1) { int n = (int)strlen(s); return n ? n * 4 * sc - sc : 0; }
  void textPass(int x, int y, const char* s, int sc, float r, float g, float b, float a) {
    for (; *s; s++, x += 4 * sc) {
      const uint8_t* gl = FONT[glyph(*s)];
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++) if (gl[row] & (4 >> col))
        for (int dy = 0; dy < sc; dy++) for (int dx = 0; dx < sc; dx++) blendPx(x + col * sc + dx, y + row * sc + dy, r, g, b, a);
    }
  }
  void text(int x, int y, const char* s, int sc, float r, float g, float b, float a = 1.f) {
    textPass(x + 1, y + 1, s, sc, 0, 0, 0, a * 0.45f);   // leichter Schatten
    textPass(x, y, s, sc, r, g, b, a);
  }
  void textC(int y, const char* s, int sc, float r, float g, float b, float a = 1.f) { text((W - textW(s, sc)) / 2, y, s, sc, r, g, b, a); }
  void textR(int xr, int y, const char* s, float r, float g, float b, float a = 1.f) { text(xr - textW(s) + 1, y, s, 1, r, g, b, a); }

  // ---------------------------------------------------------------- Seiten
  bool pageOn(int pg) const { return pg == 0 || (showPollen && cur.valid); }
  void updatePage(float dt) {
    if (!pageOn(page)) { page = 0; fading = false; pageTimer = 0; }
    pageTimer += dt;
    if (fading) { fadeT += dt / 0.6f; if (fadeT >= 1.f) { fadeT = 1.f; fading = false; } }
    if (!fading && pageTimer >= pageSec) {
      int np = 1 - page; pageTimer = 0;
      if (pageOn(np)) { prevPage = page; page = np; fadeT = 0; fading = true; }
    }
  }

  void render() {
    drawBackground();
    if (mirror) mmask.apply(fb);
    if (!cur.valid) { drawStatus(); return; }
    if (fading) { ga = 1.f - fadeT; drawPage(prevPage); ga = fadeT; drawPage(page); ga = 1.f; }
    else drawPage(page);
  }
  void drawPage(int pg) { if (pg == 1) drawPollen(); else drawAir(); }

  void drawBackground() {
    for (int y = 0; y < H; y++) {
      float t = (float)y / (H - 1);
      uint8_t r = u8(p[P_TOP] + (p[P_BOT] - p[P_TOP]) * t), g = u8(p[P_TOP + 1] + (p[P_BOT + 1] - p[P_TOP + 1]) * t), b = u8(p[P_TOP + 2] + (p[P_BOT + 2] - p[P_TOP + 2]) * t);
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
    }
    const float t = animT;                                // drei langsam wandernde Lichtflaechen
    const float cx[3] = {32 + 22 * sinf(t * 0.21f), 32 + 24 * cosf(t * 0.13f + 2.f), 32 + 26 * sinf(t * 0.11f + 4.f)};
    const float cy[3] = {22 + 14 * cosf(t * 0.17f), 42 + 12 * sinf(t * 0.19f + 1.f), 32 + 18 * cosf(t * 0.15f + 3.f)};
    const float rr[3] = {30, 34, 28};
    for (int b = 0; b < 3; b++) {
      const float* c = &p[P_B1 + b * 3]; float r2 = rr[b] * rr[b];
      for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float dx = x - cx[b], dy = y - cy[b], q = 1.f - (dx * dx + dy * dy) / r2;
        if (q <= 0) continue;
        q *= q * 0.36f;
        addPx(x, y, c[0] * q, c[1] * q, c[2] * q);
      }
    }
  }

  void drawStatus() {
    darken(0, 0, 0.6f);
    textC(20, german ? "LUFT/POLLEN" : "AIR/POLLEN", 1, 255, 255, 255, 0.95f);
    const char* s = status == S_NO_WIFI ? (german ? "KEIN WLAN" : "NO WIFI")
                  : status == S_ERROR   ? (german ? "FEHLER" : "ERROR")
                                        : (german ? "LADE..." : "LOADING...");
    textC(30, s, 1, 205, 210, 220, 0.9f);
    if (status == S_ERROR && errText[0]) textC(40, errText, 1, 255, 150, 90, 0.9f);
  }

  // ---------------------------------------------------------- Seite 1: Luft
  const char* aqiWord(int b) const {
    static const char* const DE[6] = {"SEHR GUT", "GUT", "MAESSIG", "SCHLECHT", "SEHR SCHLECHT", "EXTREM SCHLECHT"};
    static const char* const EN[6] = {"VERY GOOD", "GOOD", "MODERATE", "POOR", "VERY POOR", "EXTREMELY POOR"};
    return german ? DE[b] : EN[b];
  }
  const char* uvWord(int b) const {
    static const char* const DE[5] = {"NIEDRIG", "MITTEL", "HOCH", "SEHR HOCH", "EXTREM"};
    static const char* const EN[5] = {"LOW", "MODERATE", "HIGH", "VERY HIGH", "EXTREME"};
    return german ? DE[b] : EN[b];
  }
  // Schadstoffwert: Bezeichnung links, Wert rechtsbuendig in der Farbe seiner EAQI-Stufe
  void pollutant(int xl, int xr, int y, const char* label, int kind, float v) {
    text(xl, y, label, 1, 225, 230, 240, 0.85f);
    char b[8];
    if (v < 0) { textR(xr, y, "-", 150, 155, 165); return; }
    snprintf(b, sizeof b, "%d", (int)lroundf(v));
    const float* c = BAND_C[subBand(kind, v)];
    textR(xr, y, b, c[0], c[1], c[2]);
  }

  void drawAir() {
    darken(30, 36, 0.5f);
    char b[16];
    textC(2, german ? "LUFTQUALITAET" : "AIR QUALITY", 1, 255, 255, 255, 0.92f);
    int band = aqiBand(cur.eaqi >= 0 ? cur.eaqi : 0);
    const float* bc = BAND_C[band];
    if (cur.eaqi >= 0) snprintf(b, sizeof b, "%d", (int)lroundf(cur.eaqi)); else snprintf(b, sizeof b, "-");
    textC(9, b, 3, 255, 255, 255, 1.f);
    textC(26, aqiWord(band), 1, bc[0], bc[1], bc[2], 1.f);

    // Farbskala 0..120 mit Markierung
    for (int x = 0; x < 60; x++) {
      const float* c = BAND_C[aqiBand(x * 120.f / 59.f)];
      blendPx(2 + x, 33, c[0], c[1], c[2], 0.7f); blendPx(2 + x, 34, c[0], c[1], c[2], 0.7f);
    }
    if (cur.eaqi >= 0) {
      int mx = 2 + (int)lroundf(clamp01(cur.eaqi / 120.f) * 59.f);
      for (int y = 32; y <= 35; y++) { blendPx(mx, y, 255, 255, 255, 1.f); blendPx(mx + 1, y, 255, 255, 255, 1.f); }
    }

    pollutant(2, 30, 39, "PM2.5", 0, cur.pm25);
    pollutant(34, 62, 39, "PM10", 1, cur.pm10);
    pollutant(2, 30, 46, "NO2", 2, cur.no2);
    pollutant(34, 62, 46, "O3", 3, cur.o3);

    // UV-Index: Tageshoechstwert
    text(2, 55, "UV", 1, 225, 230, 240, 0.85f);
    if (cur.uvMax >= 0) {
      int ub = uvBand(cur.uvMax); const float* uc = UV_C[ub];
      snprintf(b, sizeof b, "%d", (int)lroundf(cur.uvMax));
      text(12, 55, b, 1, uc[0], uc[1], uc[2]);
      textR(62, 55, uvWord(ub), uc[0], uc[1], uc[2]);
    } else text(12, 55, "-", 1, 150, 155, 165);
  }

  // ---------------------------------------------------------- Seite 2: Pollen
  const char* dayName(uint8_t wd) const {
    static const char* const DE[7] = {"SO", "MO", "DI", "MI", "DO", "FR", "SA"};
    static const char* const EN[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    return german ? DE[wd % 7] : EN[wd % 7];
  }
  // 4 Segmente fuer Stufe 0..4
  void levelBar(int x0, int y, int lvl) {
    const float* c = POL_C[lvl];
    for (int s = 0; s < 4; s++) {
      if (s < lvl) rect(x0 + s * 3, y, 2, 5, c[0], c[1], c[2], 1.f);
      else         rect(x0 + s * 3, y, 2, 5, 255, 255, 255, 0.13f);
    }
  }

  void drawPollen() {
    darken(0, 0, 0.55f);
    static const char* const DE[NPOL] = {"ERLE", "BIRKE", "GRAESER", "BEIFUSS", "AMBROSIA"};
    static const char* const EN[NPOL] = {"ALDER", "BIRCH", "GRASS", "MUGWORT", "RAGWEED"};
    textC(2, "POLLEN", 1, 255, 255, 255, 0.92f);

    int lv[NPOL][2]; bool any = false;
    for (int k = 0; k < NPOL; k++) for (int d = 0; d < 2; d++) { lv[k][d] = polLevel(k, cur.pol[k][d]); if (lv[k][d]) any = true; }
    if (!cur.polAvail || !any) {
      textC(25, german ? "KEIN POLLENFLUG" : "NO POLLEN", 1, 90, 220, 110, 1.f);
      textC(33, german ? "HEUTE UND MORGEN" : "TODAY + TOMORROW", 1, 205, 210, 220, 0.8f);
      return;
    }
    const int cx[2] = {35, 50};                           // Spalten heute / morgen (je 11 px breit)
    for (int d = 0; d < 2; d++) { const char* n = dayName(cur.wday[d]); text(cx[d] + (11 - textW(n)) / 2, 10, n, 1, 205, 210, 220, 0.9f); }
    for (int k = 0; k < NPOL; k++) {
      int y = 18 + k * 9;
      bool active = lv[k][0] || lv[k][1];
      text(2, y, german ? DE[k] : EN[k], 1, 255, 255, 255, active ? 0.95f : 0.5f);
      levelBar(cx[0], y, lv[k][0]);
      levelBar(cx[1], y, lv[k][1]);
    }
  }
};

}  // namespace aq
