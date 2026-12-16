#pragma once
// ============================================================================
//  ic_render.h - Render-Engine "Raumklima" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//  Seite 1: Temperatur gross, Luftfeuchte mit Komfortleiste, Luftdruck mit Trend
//  Seite 2: 24-Stunden-Verlauf (Temperatur, Feuchte, Druck)
//  Hintergrund: weich animiertes "Aurora"-Licht, Farbe nach Raumtemperatur
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "um_mirror.h"

namespace ic {

constexpr int W = 64, H = 64, HIST = 144;           // 144 Messpunkte (z.B. alle 10 min = 24 h)

struct Reading {
  bool  valid = false;
  float temp = 0;                                   // in der Einheit des Sensors
  float hum = -1;                                   // % (-1 = Sensor liefert keine Feuchte, z.B. BMP280)
  float press = -1;                                 // hPa (-1 = nicht vorhanden)
  float dew = -1;
  bool  fahrenheit = false;
};

// ----------------------------------------------------------------- Font 3x5
static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ ";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0}
};

static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }
static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// ------------------------------------------------- Hintergrundfarben nach Temperatur
enum { P_TOP = 0, P_BOT = 3, P_B1 = 6, P_B2 = 9, P_B3 = 12, NP = 15 };

static inline void auroraFor(float tc, float* p) {
  static const float T[5] = {10, 18, 22, 26, 31};
  static const float S[5][NP] = {
    {  4, 10, 34,  10, 26, 64,   40,110,255, 100, 70,255,    0,190,255},   // kalt
    {  5, 18, 40,  10, 36, 66,   40,150,255,  80,110,255,    0,200,230},   // kuehl
    {  5, 32, 34,   8, 52, 48,   30,200,150,  50,170,255,  130,235,120},   // behaglich
    { 38, 24,  8,  58, 34, 10,  255,160, 50, 255,110, 60,  255,205, 90},   // warm
    { 48, 10, 10,  80, 16, 12,  255, 70, 40, 255,125, 25,  255, 45, 95}    // heiss
  };
  if (tc <= T[0]) { memcpy(p, S[0], sizeof(float) * NP); return; }
  for (int i = 1; i < 5; i++) if (tc <= T[i]) {
    float t = (tc - T[i - 1]) / (T[i] - T[i - 1]);
    for (int k = 0; k < NP; k++) p[k] = S[i - 1][k] + (S[i][k] - S[i - 1][k]) * t;
    return;
  }
  memcpy(p, S[4], sizeof(float) * NP);
}

// ============================================================================
class Renderer {
 public:
  bool    german = true;
  bool    mirror = true;                 // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  uint8_t valuesSec = 10, graphSec = 8;           // Anzeigedauer der Seiten (graphSec 0 = Verlaufsseite aus)
  const char* statusText = "WARTE...";            // Text, solange keine Sensordaten da sind
  Reading cur;

  Renderer() { memset(fb, 0, sizeof fb); auroraFor(22, p); memcpy(tgt, p, sizeof p); }

  void setReading(const Reading& r) {
    bool first = !cur.valid;
    cur = r;
    float tc = r.fahrenheit ? (r.temp - 32.f) / 1.8f : r.temp;
    auroraFor(tc, tgt);
    if (first) memcpy(p, tgt, sizeof p);
  }

  // Verlaufspunkt (Werte x10). MISSING = Luecke (z.B. ESP war ausgeschaltet)
  static constexpr int16_t MISSING = INT16_MIN;
  struct Sample { int16_t t = 0, h = 0, p = 0; };

  // aktuellen Messwert in die Historie uebernehmen (vom Usermod im festen Intervall aufgerufen)
  void addSample() {
    if (!cur.valid) return;
    hist[hhead].t = (int16_t)lroundf(cur.temp * 10.f);
    hist[hhead].h = (int16_t)lroundf((cur.hum < 0 ? 0 : cur.hum) * 10.f);
    hist[hhead].p = (int16_t)lroundf((cur.press < 0 ? 0 : cur.press) * 10.f);
    hhead = (hhead + 1) % HIST; if (hn < HIST) hn++;
  }
  // n fehlende Messpunkte einfuegen (werden im Diagramm nicht verbunden)
  void addGap(int n) {
    if (n > HIST) n = HIST;
    for (int i = 0; i < n; i++) {
      hist[hhead].t = hist[hhead].h = hist[hhead].p = MISSING;
      hhead = (hhead + 1) % HIST; if (hn < HIST) hn++;
    }
  }
  int historyCount() const { return hn; }
  int validCount() const {
    int c = 0, start = (hhead - hn + HIST) % HIST;
    for (int i = 0; i < hn; i++) if (hist[(start + i) % HIST].t != MISSING) c++;
    return c;
  }
  // Rohzugriff zum Speichern/Laden (Usermod sichert den Verlauf im Dateisystem)
  Sample* historyBuf() { return hist; }
  int  historyHead() const { return hhead; }
  void setHistoryState(int n, int head) {
    hn = (n < 0 || n > HIST) ? 0 : n; hhead = (head < 0 || head >= HIST) ? 0 : head;
  }

  void step(float dt) {
    animT += dt;
    float k = 1.f - expf(-dt / 1.5f);
    for (int i = 0; i < NP; i++) p[i] += (tgt[i] - p[i]) * k;
    updatePage(dt);
    render();
  }
  void showPage(int pg) { page = pg; fading = false; pageTimer = 0; }
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[W * H * 3];               // eigener Bildpuffer (vorher Zeiger ohne Speicher -> Absturz)
  float p[NP], tgt[NP];
  float animT = 0, ga = 1.f, pageTimer = 0, fadeT = 1;
  int   page = 0, prevPage = 0; bool fading = false;
  Sample hist[HIST]; int hn = 0, hhead = 0;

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
  void line(int x0, int y0, int x1, int y1, float r, float g, float b, float a, int* ymin) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
      blendPx(x0, y0, r, g, b, a);
      if ((unsigned)x0 < (unsigned)W && ymin && (ymin[x0] < 0 || y0 < ymin[x0])) ymin[x0] = y0;
      if (x0 == x1 && y0 == y1) break;
      int e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
  }

  // ---------------------------------------------------------------- Seiten
  bool pageOn(int pg) const { return pg == 0 || (graphSec > 0 && cur.valid && validCount() >= 2); }
  void updatePage(float dt) {
    if (!pageOn(page)) { page = 0; fading = false; pageTimer = 0; }
    pageTimer += dt;
    if (fading) { fadeT += dt / 0.6f; if (fadeT >= 1.f) { fadeT = 1.f; fading = false; } }
    if (!fading && pageTimer >= (page == 0 ? valuesSec : graphSec)) {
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
  void drawPage(int pg) { if (pg == 1) drawGraphs(); else drawValues(); }

  void drawBackground() {
    for (int y = 0; y < H; y++) {
      float t = (float)y / (H - 1);
      uint8_t r = u8(p[P_TOP] + (p[P_BOT] - p[P_TOP]) * t), g = u8(p[P_TOP + 1] + (p[P_BOT + 1] - p[P_TOP + 1]) * t), b = u8(p[P_TOP + 2] + (p[P_BOT + 2] - p[P_TOP + 2]) * t);
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
    }
    // drei grosse, langsam wandernde Lichtflaechen ("Aurora")
    const float t = animT;
    const float cx[3] = {32 + 22 * sinf(t * 0.21f), 32 + 24 * cosf(t * 0.13f + 2.f), 32 + 26 * sinf(t * 0.11f + 4.f)};
    const float cy[3] = {22 + 14 * cosf(t * 0.17f), 42 + 12 * sinf(t * 0.19f + 1.f), 32 + 18 * cosf(t * 0.15f + 3.f)};
    const float rr[3] = {30, 34, 28};
    for (int b = 0; b < 3; b++) {
      const float* c = &p[P_B1 + b * 3]; float r2 = rr[b] * rr[b];
      for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float dx = x - cx[b], dy = y - cy[b], q = 1.f - (dx * dx + dy * dy) / r2;
        if (q <= 0) continue;
        q *= q * 0.42f;
        addPx(x, y, c[0] * q, c[1] * q, c[2] * q);
      }
    }
  }

  // ---------------------------------------------------------------- Text
  static int glyph(char c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    if (!c) return 41;
    const char* q = strchr(FONT_CHARS, c);
    return q ? (int)(q - FONT_CHARS) : 41;
  }
  static int textW(const char* s, int sc) { int n = (int)strlen(s); return n ? n * 4 * sc - sc : 0; }
  void textPass(int x, int y, const char* s, int sc, float r, float g, float b, float a) {
    for (; *s; s++, x += 4 * sc) {
      const uint8_t* gl = FONT[glyph(*s)];
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++) if (gl[row] & (4 >> col))
        for (int dy = 0; dy < sc; dy++) for (int dx = 0; dx < sc; dx++) blendPx(x + col * sc + dx, y + row * sc + dy, r, g, b, a);
    }
  }
  void text(int x, int y, const char* s, int sc, float r, float g, float b, float a = 1.f) {
    textPass(x + 1, y + 1, s, sc, 0, 0, 0, a * 0.45f);
    textPass(x, y, s, sc, r, g, b, a);
  }
  void textC(int y, const char* s, int sc, float r, float g, float b, float a = 1.f) { text((W - textW(s, sc)) / 2, y, s, sc, r, g, b, a); }
  void ring4(int x, int y, float a) {
    static const int8_t pt[8][2] = {{1,0},{2,0},{0,1},{3,1},{0,2},{3,2},{1,3},{2,3}};
    for (auto& q : pt) blendPx(x + q[0] + 1, y + q[1] + 1, 0, 0, 0, a * 0.45f);
    for (auto& q : pt) blendPx(x + q[0], y + q[1], 255, 255, 255, a);
  }
  void bitmap(const char* const* rows, int n, int x0, int y0, float r, float g, float b, float a = 1.f) {
    for (int y = 0; y < n; y++) for (int x = 0; rows[y][x]; x++) if (rows[y][x] != '.') blendPx(x0 + x, y0 + y, r, g, b, a);
  }

  void drawStatus() {
    textC(24, german ? "RAUMKLIMA" : "INDOOR", 1, 255, 255, 255, 0.95f);
    textC(32, statusText, 1, 205, 210, 220, 0.9f);
  }

  // ---------------------------------------------------------- Historie
  int series(int kind, float* out) const {            // aelteste -> neueste, in Einheiten des Sensors (NAN = Luecke)
    int start = (hhead - hn + HIST) % HIST;
    for (int i = 0; i < hn; i++) {
      const Sample& s = hist[(start + i) % HIST];
      out[i] = s.t == MISSING ? NAN : (kind == 0 ? s.t : (kind == 1 ? s.h : s.p)) / 10.f;
    }
    return hn;
  }
  // Druckaenderung gegenueber ca. 3 h vorher (NAN, wenn noch zu wenig Historie)
  float pressTrend() const {
    if (cur.press < 0 || hn < 7) return NAN;
    float s[HIST]; int n = series(2, s);
    int back = n > 18 ? 18 : n - 1;                   // 18 Punkte = 3 h bei 10-min-Takt
    return s[n - 1] - s[n - 1 - back];
  }

  // ---------------------------------------------------------- Seite 1: Werte
  const char* humText(float h) const {
    if (german) return h < 30 ? "TROCKEN" : (h < 60 ? "ANGENEHM" : "FEUCHT");
    return h < 30 ? "DRY" : (h < 60 ? "COMFORT" : "HUMID");
  }
  void humColor(float h, float& r, float& g, float& b) const {
    if (h < 30) { r = 255; g = 190; b = 70; }
    else if (h < 40) { float t = (h - 30) / 10; r = 255 + (90 - 255) * t; g = 190 + (220 - 190) * t; b = 70 + (130 - 70) * t; }
    else if (h < 60) { r = 90; g = 220; b = 130; }
    else if (h < 70) { float t = (h - 60) / 10; r = 90 + (70 - 90) * t; g = 220 + (170 - 220) * t; b = 130 + (230 - 130) * t; }
    else { r = 90; g = 140; b = 255; }
  }

  void drawValues() {
    darken(29, 33, 0.56f);
    char b[24];
    textC(3, german ? "INNEN" : "INDOOR", 1, 255, 255, 255, 0.92f);

    if (fabsf(cur.temp) < 100) snprintf(b, sizeof b, "%.1f", cur.temp); else snprintf(b, sizeof b, "%d", (int)lroundf(cur.temp));
    int sc = strlen(b) >= 5 ? 2 : 3, tw = textW(b, sc), x0 = (W - (tw + 2 + 4)) / 2, ty = sc == 3 ? 10 : 12;
    text(x0, ty, b, sc, 255, 255, 255, 1.f);
    ring4(x0 + tw + 2, ty, 1.f);

    if (validCount() >= 2) {                          // Tages-Extremwerte aus der Historie
      static float s[HIST]; int n = series(0, s); float mx = -1e9f, mn = 1e9f;
      for (int i = 0; i < n; i++) { if (isnan(s[i])) continue; if (s[i] > mx) mx = s[i]; if (s[i] < mn) mn = s[i]; }
      snprintf(b, sizeof b, german ? "H:%.1f T:%.1f" : "H:%.1f L:%.1f", mx, mn);
      textC(27, b, 1, 235, 238, 245, 0.85f);
    }
    for (int x = 4; x < 60; x++) blendPx(x, 33, 255, 255, 255, 0.22f);

    int py = 52;                                      // Zeile Luftdruck
    if (cur.hum >= 0) {
      // Tropfen-Symbol + Wert + Komfortwort
      static const char* const drop[7] = {"..X..", "..X..", ".XXX.", "XXXXX", "XXXXX", "XXXXX", ".XXX."};
      bitmap(drop, 7, 2, 37, 90, 175, 255);
      float hr, hg, hb; humColor(cur.hum, hr, hg, hb);
      snprintf(b, sizeof b, "%d", (int)lroundf(cur.hum));
      text(9, 35, b, 2, 255, 255, 255, 1.f);
      int vw = textW(b, 2);
      text(9 + vw + 2, 40, "%", 1, 235, 238, 245, 0.95f);
      const char* w = humText(cur.hum); int ww = textW(w, 1), wxp = 62 - ww;
      if (wxp >= 9 + vw + 2 + 6) text(wxp, 37, w, 1, hr, hg, hb, 1.f);
      // Komfortleiste 0..100 % mit Markierung
      for (int x = 0; x < 60; x++) {
        float r, g, bl; humColor(x * 100.f / 59.f, r, g, bl);
        blendPx(2 + x, 47, r, g, bl, 0.65f); blendPx(2 + x, 48, r, g, bl, 0.65f);
      }
      int mxp = 2 + (int)lroundf(clamp01(cur.hum / 100.f) * 59.f);
      for (int dy = 46; dy <= 49; dy++) { blendPx(mxp, dy, 255, 255, 255, 1.f); blendPx(mxp + 1, dy, 255, 255, 255, 1.f); }
    } else py = 42;                                   // BMP280: Druck mittig

    if (cur.press >= 0) {
      static const char* const gauge[5] = {".XXX.", "X.X.X", "X.XXX", "X...X", ".XXX."};
      bitmap(gauge, 5, 2, py + 2, 150, 230, 160);
      snprintf(b, sizeof b, "%d", (int)lroundf(cur.press));
      text(9, py, b, 2, 255, 255, 255, 1.f);
      int pw = textW(b, 2);
      text(9 + pw + 2, py + 5, "HPA", 1, 235, 238, 245, 0.95f);
      float tr = pressTrend();
      if (!isnan(tr)) {
        static const char* const up[7]   = {"...X...", "..XXX..", ".XXXXX.", "...X...", "...X...", "...X...", "......."};
        static const char* const down[7] = {".......", "...X...", "...X...", "...X...", ".XXXXX.", "..XXX..", "...X..."};
        static const char* const flat[7] = {".......", "....X..", ".....X.", "XXXXXXX", ".....X.", "....X..", "......."};
        int ax = 54, ay = py + 1;
        if (tr >= 1.0f) bitmap(up, 7, ax, ay, 110, 230, 130);
        else if (tr <= -1.0f) bitmap(down, 7, ax, ay, 255, 150, 70);
        else bitmap(flat, 7, ax, ay, 205, 210, 225);
      }
    }
  }

  // ---------------------------------------------------------- Seite 2: Verlauf
  void drawChart(int y0, const char* label, const char* val, int kind, float cr, float cg, float cb, float minSpan) {
    static float s[HIST];
    int n = series(kind, s);
    text(2, y0, label, 1, 235, 238, 245, 0.95f);
    text(62 - textW(val, 1), y0, val, 1, cr, cg, cb, 1.f);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < n; i++) { if (isnan(s[i])) continue; if (s[i] < lo) lo = s[i]; if (s[i] > hi) hi = s[i]; }
    if (lo > hi) return;                                                              // keine gueltigen Punkte
    float span = hi - lo; if (span < minSpan) { float c = (hi + lo) / 2; lo = c - minSpan / 2; hi = c + minSpan / 2; span = minSpan; }
    lo -= span * 0.08f; hi += span * 0.08f;
    const int top = y0 + 7, bot = y0 + 16, plotH = bot - top;
    for (int x = 2; x < 62; x++) blendPx(x, bot + 1, 255, 255, 255, 0.12f);          // Grundlinie
    int ymin[W]; for (int i = 0; i < W; i++) ymin[i] = -1;
    int px = -1, py = -1;
    for (int i = 0; i < n; i++) {
      if (isnan(s[i])) { px = -1; continue; }                                         // Luecke: Linie unterbrechen
      int x = 61 - (int)lroundf((n - 1 - i) * 59.f / (HIST - 1));
      int y = bot - (int)lroundf((s[i] - lo) / (hi - lo) * plotH);
      if (y < top) { y = top; }
      if (y > bot) { y = bot; }
      if (px >= 0) line(px, py, x, y, cr, cg, cb, 1.f, ymin); else { blendPx(x, y, cr, cg, cb, 1.f); if (x < W) ymin[x] = y; }
      px = x; py = y;
    }
    for (int x = 2; x < 62; x++) if (ymin[x] >= 0) for (int y = ymin[x] + 1; y <= bot; y++) blendPx(x, y, cr, cg, cb, 0.22f);
    if (px >= 0) { blendPx(px, py, 255, 255, 255, 1.f); blendPx(px, py - 1, 255, 255, 255, 0.6f); blendPx(px, py + 1, 255, 255, 255, 0.6f); }
  }

  void drawGraphs() {
    darken(0, 0, 0.52f);
    char b[16];
    bool hasH = cur.hum >= 0, hasP = cur.press >= 0;
    int rows = 1 + (hasH ? 1 : 0) + (hasP ? 1 : 0);
    int gap = rows == 3 ? 21 : 28, y0 = rows == 3 ? 1 : 4;
    snprintf(b, sizeof b, "%.1f", cur.temp);
    drawChart(y0, german ? "TEMP" : "TEMP", b, 0, 255, 170, 70, cur.fahrenheit ? 4.f : 2.f);
    int r = 1;
    if (hasH) {
      snprintf(b, sizeof b, "%d%%", (int)lroundf(cur.hum));
      drawChart(y0 + r * gap, german ? "FEUCHTE" : "HUMID", b, 1, 90, 180, 255, 10.f); r++;
    }
    if (hasP) {
      snprintf(b, sizeof b, "%d", (int)lroundf(cur.press));
      drawChart(y0 + r * gap, german ? "DRUCK" : "PRESS", b, 2, 150, 235, 160, 4.f);
    }
  }
};

}  // namespace ic
