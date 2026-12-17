#pragma once
// ============================================================================
//  dp_render.h - Render-Engine "Abfahrten" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//  Je Seite eine Haltestelle: Kopfzeile mit Name und Uhrzeit, darunter bis zu 6 Abfahrten
//  [Linie] Ziel ............ Minuten
//  - Linienfeld farbig nach Verkehrsmittel (Fernzug, Regionalzug, S-Bahn, Tram/U, Bus, SEV)
//  - Minuten farbig nach Verspaetung (gruen puenktlich ... rot stark verspaetet, grau = ohne Echtzeit)
//  - lange Ziele laufen langsam hin und her, Seitenwechsel mit Ueberblendung
//  Hintergrund: weich animiertes Licht in Nachtblau, wie bei den anderen Effekten
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "um_mirror.h"

namespace dp {

constexpr int W = 64, H = 64;
constexpr int MAXP = 4;          // Seiten (Haltestellen)
constexpr int MAXD = 16;         // gemerkte Abfahrten je Seite
constexpr int ROWS = 6;          // sichtbare Zeilen
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK, S_NOT_FOUND };
enum Cat : uint8_t { C_LONG, C_REG, C_SBAHN, C_TRAM, C_BUS, C_SEV, C_OTHER };

struct Dep {
  char    line[8];               // "RE1", "3B", "ICE"
  char    dest[36];              // fertig fuer die Anzeige (Grossbuchstaben, ohne Umlaute)
  int64_t tPlan = 0, tEst = 0;   // UTC-Sekunden; tEst = 0: keine Echtzeit
  uint8_t cat = C_OTHER;
  bool    cancelled = false;
};

struct Page {
  uint8_t status = S_LOADING;
  char    title[40] = "";
  char    err[24]   = "";
  uint8_t n = 0;
  Dep     d[MAXD];
};

// EFA-Verkehrsmittelklassen -> Kategorie
inline uint8_t catOf(int cls) {
  switch (cls) {
    case 0: case 14: case 15: case 16: return C_LONG;
    case 13: case 18:                  return C_REG;
    case 1:                            return C_SBAHN;
    case 2: case 3: case 4:            return C_TRAM;
    case 5: case 6: case 7: case 10: case 19: return C_BUS;
    case 17:                           return C_SEV;
    default:                           return C_OTHER;
  }
}
// Linienfeld: Hintergrund, Schrift
static const uint8_t CAT_BG[7][3] = {{235,235,240},{205,25,35},{0,150,70},{30,100,210},{135,55,175},{235,125,0},{110,115,125}};
static const uint8_t CAT_FG[7][3] = {{190,10,25},{255,255,255},{255,255,255},{255,255,255},{255,255,255},{255,255,255},{255,255,255}};

// ----------------------------------------------------------------- Font 3x5
static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ /(),'&>";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{2,5,2,5,2},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0},{1,1,2,4,4},{1,2,2,2,1},{4,2,2,2,4},
  {0,0,0,2,4},{2,2,0,0,0},{2,5,2,5,3},{4,2,1,2,4}
};
constexpr int GLYPH_SPACE = 41;

// ----------------------------------------------------------------- Zeit
inline int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
// "2026-12-12T17:20:00Z" -> UTC-Sekunden (0 bei Fehler)
inline int64_t parseIsoUtc(const char* s) {
  if (!s || strlen(s) < 19 || s[4] != '-' || s[10] != 'T') return 0;
  int y = atoi(s), mo = atoi(s + 5), d = atoi(s + 8), h = atoi(s + 11), mi = atoi(s + 14), se = atoi(s + 17);
  return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
}
// deutsche Ortszeit (MEZ/MESZ), unabhaengig von der WLED-Zeitzone
inline int64_t germanLocal(int64_t utc) {
  auto lastSunday = [](int y, int m) -> int64_t { int64_t d = daysFromCivil(y, m, 31); return d - ((d % 7) + 7 + 4) % 7; };
  int64_t days = utc >= 0 ? utc / 86400 : (utc - 86399) / 86400;
  int y = 1970 + (int)(days / 365);
  while (daysFromCivil(y, 1, 1) > days) y--;
  while (daysFromCivil(y + 1, 1, 1) <= days) y++;
  int64_t start = lastSunday(y, 3) * 86400 + 3600, end = lastSunday(y, 10) * 86400 + 3600;
  return utc + ((utc >= start && utc < end) ? 7200 : 3600);
}

static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

// ============================================================================
class Renderer {
 public:
  bool     german  = true;
  bool     mirror  = true;               // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  uint8_t  pageSec = 10;                 // Anzeigedauer je Seite
  uint8_t  numPages = 1;                 // eingerichtete Haltestellen
  uint8_t  walkMin = 0;                  // Abfahrten unter dieser Minutenzahl ausblenden
  uint8_t  status  = S_LOADING;          // Netzwerkstatus, solange noch keine Seite Daten hat
  char     errText[24] = "";
  int64_t  utcNow = 0;                   // aktuelle UTC-Zeit (0 = unbekannt)

  Renderer() { memset(fb, 0, sizeof fb); }

  void setPage(int i, const Page& p) { if (i >= 0 && i < MAXP) pages[i] = p; }
  // AI: below section was generated by an AI
  // Seite von Hand wechseln (Geste); danach bleibt sie holdSec laenger stehen
  void jump(int dir, float holdSec) {
    int np = numPages < 1 ? 1 : numPages;
    if (np < 2) return;
    prevPage = page; page = ((page + dir) % np + np) % np;
    pageTimer = 0; fadeT = 0; fading = true; hold = holdSec;
  }
  // AI: end

  void step(float dt) {
    animT += dt;
    updatePage(dt);
    render();
  }
  const uint8_t* frame() const { return fb; }

 private:
  uint8_t fb[W * H * 3];
  Page    pages[MAXP];
  float   animT = 0, ga = 1.f, pageTimer = 0, fadeT = 1, hold = 0;
  int     page = 0, prevPage = 0; bool fading = false;
  int     clipX0 = 0, clipX1 = W - 1;

  // ---------------------------------------------------------------- Pixel
  inline void blendPx(int x, int y, float r, float g, float b, float a) {
    if (x < clipX0 || x > clipX1 || (unsigned)y >= (unsigned)H || a <= 0) return;
    a *= ga; if (a > 1) a = 1;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + (r - q[0]) * a); q[1] = u8(q[1] + (g - q[1]) * a); q[2] = u8(q[2] + (b - q[2]) * a);
  }
  inline void addPx(int x, int y, float r, float g, float b) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + r); q[1] = u8(q[1] + g); q[2] = u8(q[2] + b);
  }
  void darkenRows(int y0, int y1, float f) {
    for (int y = y0; y <= y1 && y < H; y++) for (int x = 0; x < W; x++) {
      uint8_t* q = &fb[(y * W + x) * 3]; q[0] = u8(q[0] * f); q[1] = u8(q[1] * f); q[2] = u8(q[2] * f);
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
  static int textW(const char* s) { int n = (int)strlen(s); return n ? n * 4 - 1 : 0; }
  void textPass(int x, int y, const char* s, float r, float g, float b, float a) {
    for (; *s; s++, x += 4) {
      if (x > clipX1) break;
      if (x + 3 < clipX0) continue;
      const uint8_t* gl = FONT[glyph(*s)];
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++) if (gl[row] & (4 >> col))
        blendPx(x + col, y + row, r, g, b, a);
    }
  }
  void text(int x, int y, const char* s, float r, float g, float b, float a = 1.f, bool shadow = true) {
    if (shadow) textPass(x + 1, y + 1, s, 0, 0, 0, a * 0.45f);
    textPass(x, y, s, r, g, b, a);
  }
  void textC(int y, const char* s, float r, float g, float b, float a = 1.f) { text((W - textW(s)) / 2, y, s, r, g, b, a); }
  void textR(int xr, int y, const char* s, float r, float g, float b, float a = 1.f) { text(xr - textW(s) + 1, y, s, r, g, b, a); }

  // Text in [x0,x1]: passt er nicht, laeuft er langsam hin und her (Pause an beiden Enden).
  // syncOver: groesster Ueberstand aller gleichzeitig laufenden Zeilen - alle starten und kehren
  // gemeinsam um, kuerzere Texte bleiben am Ende stehen, bis die laengste Zeile fertig ist.
  void textScroll(int x0, int x1, int y, const char* s, float r, float g, float b, float a, float t, int syncOver = 0) {
    int over = textW(s) - (x1 - x0 + 1);
    int off = 0;
    if (over > 0) {
      int span = syncOver > over ? syncOver : over;
      const float pause = 2.0f, speed = 7.f;              // Pixel pro Sekunde
      float run = span / speed, cyc = 2 * (pause + run), u = fmodf(t, cyc);
      float pos;                                          // 0..span
      if (u < pause) pos = 0;
      else if (u < pause + run) pos = (u - pause) * speed;
      else if (u < 2 * pause + run) pos = span;
      else pos = span - (u - 2 * pause - run) * speed;
      off = (int)pos; if (off < 0) off = 0; if (off > over) off = over;
    }
    int c0 = clipX0, c1 = clipX1;
    clipX0 = x0; clipX1 = x1;
    text(x0 - off, y, s, r, g, b, a);
    clipX0 = c0; clipX1 = c1;
  }

  // ---------------------------------------------------------------- Seiten
  void updatePage(float dt) {
    if (numPages < 1) numPages = 1;
    if (page >= numPages) { page = 0; fading = false; pageTimer = 0; }
    pageTimer += dt;
    if (fading) { fadeT += dt / 0.6f; if (fadeT >= 1.f) { fadeT = 1.f; fading = false; } }
    if (!fading && numPages > 1 && pageTimer >= pageSec + hold) {
      prevPage = page; page = (page + 1) % numPages; pageTimer = 0; fadeT = 0; fading = true; hold = 0;
    }
  }

  void render() {
    drawBackground();
    if (mirror) mmask.apply(fb);
    darkenRows(0, H - 1, 0.62f);
    if (fading) {
      ga = 1.f - fadeT; drawPage(prevPage, pageTimer + pageSec);
      ga = fadeT;       drawPage(page, pageTimer);
      ga = 1.f;
    } else drawPage(page, pageTimer);
    drawDots();
  }

  void drawBackground() {
    for (int y = 0; y < H; y++) {
      float t = (float)y / (H - 1);
      uint8_t r = u8(3 + 4 * t), g = u8(6 + 8 * t), b = u8(16 + 22 * t);
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
    }
    const float t = animT;                                // drei langsam wandernde Lichtflaechen
    const float cx[3] = {32 + 22 * sinf(t * 0.17f), 32 + 24 * cosf(t * 0.11f + 2.f), 32 + 26 * sinf(t * 0.09f + 4.f)};
    const float cy[3] = {20 + 14 * cosf(t * 0.13f), 44 + 12 * sinf(t * 0.15f + 1.f), 32 + 18 * cosf(t * 0.12f + 3.f)};
    const float rr[3] = {30, 34, 28};
    static const float C[3][3] = {{40, 90, 200}, {20, 150, 170}, {110, 60, 190}};   // blau, petrol, violett
    for (int k = 0; k < 3; k++) {
      float r2 = rr[k] * rr[k];
      for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float dx = x - cx[k], dy = y - cy[k], q = 1.f - (dx * dx + dy * dy) / r2;
        if (q <= 0) continue;
        q *= q * 0.34f;
        addPx(x, y, C[k][0] * q, C[k][1] * q, C[k][2] * q);
      }
    }
  }

  void drawDots() {
    if (numPages < 2) return;
    int w = numPages * 4 - 2, x0 = (W - w) / 2;
    for (int i = 0; i < numPages; i++) {
      float a = (i == page) ? 0.95f : 0.3f;
      rect(x0 + i * 4, 60, 2, 2, 255, 255, 255, a);
    }
  }

  // Minuten-/Verspaetungsfarbe
  static void delayColor(const Dep& d, float* c) {
    if (d.tEst == 0) { c[0] = 185; c[1] = 195; c[2] = 215; return; }   // keine Echtzeit
    int late = (int)((d.tEst - d.tPlan) / 60);
    if (late < 2)       { c[0] = 90;  c[1] = 230; c[2] = 120; }
    else if (late < 5)  { c[0] = 245; c[1] = 220; c[2] = 70; }
    else if (late < 10) { c[0] = 255; c[1] = 140; c[2] = 40; }
    else                { c[0] = 255; c[1] = 70;  c[2] = 60; }
  }

  void drawStatus(const Page& p, int y) {
    const char* s; float c[3] = {205, 210, 220};
    uint8_t st = p.status == S_LOADING ? status : p.status;
    if (st == S_NO_WIFI)        s = german ? "KEIN WLAN" : "NO WIFI";
    else if (st == S_ERROR)     s = german ? "FEHLER" : "ERROR";
    else if (st == S_NOT_FOUND) s = german ? "NICHT GEFUNDEN" : "NOT FOUND";
    else if (st == S_OK)      { s = german ? "KEINE ABFAHRTEN" : "NO DEPARTURES"; c[0] = 150; c[1] = 160; c[2] = 180; }
    else                        s = german ? "LADE..." : "LOADING...";
    textC(y, s, c[0], c[1], c[2], 0.9f);
    const char* e = p.err[0] ? p.err : errText;
    if ((st == S_ERROR || st == S_NOT_FOUND) && e[0]) textC(y + 8, e, 255, 150, 90, 0.9f);
  }

  void drawPage(int pi, float t) {
    const Page& p = pages[pi];
    char b[12];

    // Kopfzeile: Haltestelle (laeuft bei Bedarf) und Uhrzeit
    int titleX1 = 61;
    if (utcNow > 0) {
      int64_t lt = germanLocal(utcNow); int sod = (int)(((lt % 86400) + 86400) % 86400);
      snprintf(b, sizeof b, "%02d:%02d", sod / 3600, (sod / 60) % 60);
      textR(62, 1, b, 205, 215, 235, 0.85f);
      titleX1 = 62 - textW(b) - 3;
    }
    const char* title = p.title[0] ? p.title : (german ? "ABFAHRTEN" : "DEPARTURES");
    textScroll(2, titleX1, 1, title, 255, 255, 255, 0.95f, t);
    rect(2, 8, 60, 1, 255, 255, 255, 0.18f);

    // sichtbare Abfahrten bestimmen
    int idx[ROWS], n = 0;
    if (p.status == S_OK && utcNow > 0) {
      for (int i = 0; i < p.n && n < ROWS; i++) {
        const Dep& d = p.d[i];
        int64_t te = d.tEst ? d.tEst : d.tPlan;
        long mins = (long)((te - utcNow) / 60);
        if (te < utcNow - 20) continue;                  // schon weg
        if (!d.cancelled && mins < walkMin) continue;      // nicht mehr erreichbar
        idx[n++] = i;
      }
    }
    if (n == 0) { drawStatus(p, 26); return; }

    // Breite der Linienfelder (einheitlich je Seite)
    int bw = 0;
    for (int k = 0; k < n; k++) { int w = textW(p.d[idx[k]].line) + 2; if (w > bw) bw = w; }
    if (bw < 9) bw = 9; if (bw > 23) bw = 23;
    const int xDest = 2 + bw + 2;

    // Minutentexte vorab, damit die Spalte auf der ganzen Seite gleich breit ist
    char mt[ROWS][6]; int mw = 7;
    for (int k = 0; k < n; k++) {
      const Dep& d = p.d[idx[k]];
      if (d.cancelled) snprintf(mt[k], sizeof mt[k], "X");
      else {
        int64_t te = d.tEst ? d.tEst : d.tPlan;
        long mins = (long)((te - utcNow) / 60); if (mins < 0) mins = 0;
        if (mins > 99) snprintf(mt[k], sizeof mt[k], "99+"); else snprintf(mt[k], sizeof mt[k], "%ld", mins);
      }
      int w = textW(mt[k]); if (w > mw) mw = w;
    }
    const int xDestEnd = 62 - mw - 2;
    char cbuf[ROWS][56]; const char* dtx[ROWS]; int maxOver = 0;
    for (int k = 0; k < n; k++) {
      const Dep& d = p.d[idx[k]];
      if (d.cancelled) { snprintf(cbuf[k], sizeof cbuf[k], "%s - %s", d.dest, german ? "FAELLT AUS" : "CANCELLED"); dtx[k] = cbuf[k]; }
      else dtx[k] = d.dest;
      int o = textW(dtx[k]) - (xDestEnd - xDest + 1); if (o > maxOver) maxOver = o;
    }

    for (int k = 0; k < n; k++) {
      const Dep& d = p.d[idx[k]];
      int y = 11 + k * 8;
      // Linienfeld
      const uint8_t* bg = CAT_BG[d.cat]; const uint8_t* fg = CAT_FG[d.cat];
      rect(2, y - 1, bw, 7, bg[0], bg[1], bg[2], d.cancelled ? 0.45f : 0.92f);
      int lw = textW(d.line);
      int c0 = clipX0, c1 = clipX1; clipX0 = 2; clipX1 = 2 + bw - 1;
      text(2 + (bw - lw + 1) / 2, y, d.line, fg[0], fg[1], fg[2], 1.f, false);
      clipX0 = c0; clipX1 = c1;

      // Minuten rechtsbuendig, Farbe nach Verspaetung
      float mc[3];
      if (d.cancelled) { mc[0] = 255; mc[1] = 70; mc[2] = 60; }
      else delayColor(d, mc);
      float ma = 1.f;
      if (!d.cancelled && mt[k][0] == '0' && mt[k][1] == 0) ma = 0.6f + 0.4f * (0.5f + 0.5f * sinf(animT * 5.f));   // faehrt jetzt
      textR(62, y, mt[k], mc[0], mc[1], mc[2], ma);

      // Ziel (laeuft bei Bedarf; alle Zeilen gemeinsam)
      if (d.cancelled) textScroll(xDest, xDestEnd, y, dtx[k], 255, 110, 95, 0.95f, t, maxOver);
      else             textScroll(xDest, xDestEnd, y, dtx[k], 235, 238, 245, 0.95f, t, maxOver);
    }
  }
};

}  // namespace dp
