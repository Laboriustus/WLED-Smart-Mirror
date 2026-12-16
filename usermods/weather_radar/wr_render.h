#pragma once
// ============================================================================
//  wr_render.h - Render-Engine "Regenradar" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//
//  Aufbau (auf Lesbarkeit optimiert):
//   Zeile 0-7   : Uhrzeit des gezeigten Bildes (links) | JETZT / +15M / -5M (rechts)
//   Mitte       : kontrastreiche dunkle Karte (50 km Umkreis), kraeftige Regenechos,
//                 Standortpunkt in der Mitte
//   Zeile 53-63 : Zeitleiste und Klartext-Vorhersage fuer den Standort
//                 ("KEIN REGEN", "REGEN IN 15 MIN", "ENDET IN 10 MIN", "REGEN JETZT")
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "um_mirror.h"
#include "wr_radar.h"

namespace wr {

constexpr int W = 64;
constexpr int H = 64;
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK };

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

class Renderer {
 public:
  bool    german  = true;
  bool    mirror = true;                 // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  uint8_t status  = S_LOADING;
  char    errText[20] = "";                  // kurzer Fehlertext fuer die Statusseite
  float   stepSec = 2.0f;                    // Anzeigedauer pro Zeitschritt

  // UTC-Zeitstempel des "jetzt"-Bildes (0 = unbekannt) und laufende UTC-Uhrzeit (0 = unbekannt);
  // angezeigt in deutscher Ortszeit (MEZ/MESZ)
  int64_t nowUtc  = 0;
  int64_t liveUtc = 0;

  Renderer() { memset(fb, 0, sizeof fb); memset(rainF, 0, sizeof rainF); }

  // Neue Radardaten (Zeiger bleiben gueltig, bis setData erneut aufgerufen wird)
  void setData(const uint8_t* base_, const uint8_t* frames_, uint16_t mask_) {
    base = base_; frames = frames_; mask = mask_;
    for (int i = 0; i < RAD_MAX_FRAMES; i++)
      rainF[i] = (mask & (1u << i)) && rainAtCenter(frames + (size_t)i * RAD_PX * 4);
    buildMessage();
  }
  bool hasData() const { return base && frames && mask; }

  void step(float dt) { animT += dt; radarT += dt; render(); }
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[W * H * 3];
  const uint8_t* base = nullptr;
  const uint8_t* frames = nullptr;
  uint16_t mask = 0;
  bool     rainF[RAD_MAX_FRAMES];
  float    animT = 0, radarT = 0;
  char     msg[20] = "";
  bool     msgRain = false;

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
    return q ? (int)(q - FONT_CHARS) : 41;
  }
  static int textW(const char* s) { int n = (int)strlen(s); return n ? n * 4 - 1 : 0; }
  void textPass(int x, int y, const char* s, float r, float g, float b, float a) {
    for (; *s; s++, x += 4) {
      const uint8_t* gl = FONT[glyph(*s)];
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++)
        if (gl[row] & (4 >> col)) blendPx(x + col, y + row, r, g, b, a);
    }
  }
  void textC(int y, const char* s, float r, float g, float b) { textPass((W - textW(s)) / 2, y, s, r, g, b, 1.f); }
  void band(int y0, int y1, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y <= y1; y++) for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
  }
  void disc(float cx, float cy, float rad, float R, float G, float B, float a = 1.f) {
    float r2 = rad * rad + 0.3f;
    for (int y = (int)floorf(cy - rad); y <= (int)ceilf(cy + rad); y++)
      for (int x = (int)floorf(cx - rad); x <= (int)ceilf(cx + rad); x++) {
        float dx = x - cx, dy = y - cy;
        if (dx * dx + dy * dy <= r2) blendPx(x, y, R, G, B, a);
      }
  }
  static void timeColor(int off, float& r, float& g, float& b) {   // Vergangenheit weiss, jetzt gelb, Vorhersage blau
    if (off < 0) { r = 225; g = 230; b = 240; } else if (off == 0) { r = 255; g = 210; b = 60; } else { r = 110; g = 190; b = 255; }
  }

  // ------------------------------------------------------------ Zeitleiste
  int order(int* ord) const { int m = 0; for (int i = 0; i < RAD_MAX_FRAMES; i++) if (mask & (1u << i)) ord[m++] = i; return m; }
  float dur(int k, int m, const int* ord) const { return stepSec + (RAD_OFF_MIN[ord[k]] == 0 ? 1.f : 0.f) + (k == m - 1 ? 1.5f : 0.f); }

  // Klartext fuer den Standort aus den Bildern ab "jetzt"
  void buildMessage() {
    int first = -1;                                          // erstes vorhandenes Bild ab "jetzt"
    for (int i = RAD_NOW_IDX; i < RAD_MAX_FRAMES; i++) if (mask & (1u << i)) { first = i; break; }
    msgRain = false;
    if (first < 0) { snprintf(msg, sizeof msg, "%s", german ? "KEINE DATEN" : "NO DATA"); return; }
    if (rainF[first]) {
      msgRain = true;
      for (int i = first + 1; i < RAD_MAX_FRAMES; i++)
        if ((mask & (1u << i)) && !rainF[i]) { snprintf(msg, sizeof msg, german ? "ENDET IN %d MIN" : "STOPS IN %d MIN", RAD_OFF_MIN[i]); return; }
      snprintf(msg, sizeof msg, "%s", german ? "REGEN JETZT" : "RAIN NOW");
      return;
    }
    for (int i = first + 1; i < RAD_MAX_FRAMES; i++)
      if ((mask & (1u << i)) && rainF[i]) { msgRain = true; snprintf(msg, sizeof msg, german ? "REGEN IN %d MIN" : "RAIN IN %d MIN", RAD_OFF_MIN[i]); return; }
    snprintf(msg, sizeof msg, "%s", german ? "KEIN REGEN" : "NO RAIN");
  }

  // ------------------------------------------------------------ Zeichnen
  void overlay(int idx, float wgt) {
    const uint8_t* fr = frames + (size_t)idx * RAD_PX * 4;
    for (int i = 0; i < RAD_PX; i++) {
      const uint8_t* q = &fr[i * 4];
      if (q[3] < 20) continue;
      blendPx(i % W, i / W, q[0], q[1], q[2], (q[3] / 255.f) * wgt);
    }
  }

  void render() {
    if (!hasData()) { drawStatus(); return; }

    // Karte
    for (int i = 0; i < RAD_PX; i++) { uint8_t* q = &fb[i * 3]; q[0] = base[i * 3]; q[1] = base[i * 3 + 1]; q[2] = base[i * 3 + 2]; }

    // aktueller Zeitschritt mit weicher Ueberblendung
    int ord[RAD_MAX_FRAMES]; int m = order(ord);
    float total = 0; for (int k = 0; k < m; k++) total += dur(k, m, ord);
    float t = fmodf(radarT, total > 0.1f ? total : 1.f), acc = 0;
    int k = 0;
    for (; k < m - 1; k++) { float d = dur(k, m, ord); if (t < acc + d) break; acc += d; }
    float within = t - acc; const float FADE = 0.5f;
    if (k > 0 && within < FADE) { float w = within / FADE; overlay(ord[k - 1], 1.f - w); overlay(ord[k], w); }
    else overlay(ord[k], 1.f);
    if (mirror) mmask.apply(fb);

    // Standort: pulsierender Ring + weisser Punkt mit blauem Kern
    float u = fmodf(animT, 2.f) / 2.f, rr = 2.5f + u * 5.f;
    for (int j = 0; j < 20; j++) {
      float a = j * 6.2831853f / 20;
      blendPx((int)lroundf(31.5f + cosf(a) * rr), (int)lroundf(31.5f + sinf(a) * rr), 255, 255, 255, (1.f - u) * 0.7f);
    }
    disc(31.5f, 31.5f, 2.2f, 0, 0, 0, 0.8f);
    disc(31.5f, 31.5f, 1.6f, 255, 255, 255);
    disc(31.5f, 31.5f, 0.7f, 20, 110, 255);

    // Kopfzeile: Uhrzeit des Bildes | relative Zeit
    int off = RAD_OFF_MIN[ord[k]];
    float lr, lg, lb; timeColor(off, lr, lg, lb);
    band(0, 7, 0, 0, 0);
    char b[20];
    if (nowUtc > 0) {
      // "JETZT": laufende Uhrzeit, solange das Bild zum aktuellen 5-Minuten-Intervall gehoert; sonst Bildzeit
      bool live = off == 0 && liveUtc > 0 && liveUtc - nowUtc >= 0 && liveUtc - nowUtc < 300;
      int64_t lt = germanLocal(live ? liveUtc : nowUtc + (int64_t)off * 60);
      int sod = (int)(((lt % 86400) + 86400) % 86400);
      snprintf(b, sizeof b, "%02d:%02d", sod / 3600, (sod / 60) % 60);
      textPass(2, 1, b, 255, 255, 255, 1.f);
    } else textPass(2, 1, "RADAR", 255, 255, 255, 1.f);
    if (off == 0) snprintf(b, sizeof b, "%s", german ? "JETZT" : "NOW"); else snprintf(b, sizeof b, "%+dM", off);
    textPass(62 - textW(b), 1, b, lr, lg, lb, 1.f);

    // Fusszeile: Zeitleiste + Klartext
    band(53, 63, 0, 0, 0);
    if (m > 0) {
      int seg = 56 / m; if (seg < 2) seg = 2;
      int x0 = (W - seg * m + 1) / 2;
      for (int i = 0; i < m; i++) {
        float r, g, bb; timeColor(RAD_OFF_MIN[ord[i]], r, g, bb);
        bool cur = (i == k);
        for (int x = 0; x < seg - 1; x++) for (int y = (cur ? 54 : 55); y <= 56; y++)
          blendPx(x0 + i * seg + x, y, r, g, bb, cur ? 1.f : 0.35f);
        if (rainF[ord[i]] && !cur)                         // Regen am Standort: blaue Linie ueber dem Schritt
          for (int x = 0; x < seg - 1; x++) blendPx(x0 + i * seg + x, 53, 90, 180, 255, 0.9f);
      }
    }
    if (msgRain) textC(58, msg, 110, 195, 255); else textC(58, msg, 150, 230, 160);
  }

  // Solange keine Daten da sind
  void drawStatus() {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
      bool grid = (x % 16 == 0) || (y % 16 == 0);
      uint8_t* q = &fb[(y * W + x) * 3]; q[0] = grid ? 22 : 10; q[1] = grid ? 26 : 12; q[2] = grid ? 36 : 18;
    }
    if (mirror) mmask.apply(fb);
    textC(20, german ? "REGENRADAR" : "RAIN RADAR", 255, 255, 255);
    const char* s = status == S_NO_WIFI ? (german ? "KEIN WLAN" : "NO WIFI")
                  : status == S_ERROR   ? (german ? "FEHLER" : "ERROR")
                                        : (german ? "LADE..." : "LOADING...");
    textC(30, s, 205, 210, 220);
    if (status == S_ERROR && errText[0]) textC(40, errText, 255, 150, 90);
    if (status == S_LOADING) {                              // kleiner Fortschrittspunkt
      int p = (int)(animT * 4) % 3;
      for (int i = 0; i < 3; i++) disc(26.f + i * 6, 46.f, 1.2f, 110, 190, 255, i == p ? 1.f : 0.3f);
    }
  }
};

}  // namespace wr
