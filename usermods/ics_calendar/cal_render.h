#pragma once
// ============================================================================
//  cal_render.h - Render-Engine "Kalender" (64x64 RGB-Matrix), ohne WLED-Abhaengigkeiten
//
//  Kopfzeile : Wochentag + Datum links, Uhrzeit rechts
//  darunter  : Agenda in Zeilen zu 8 px - je Tag eine Ueberschrift (HEUTE, MORGEN, MO 15.12.),
//              ganztaegige Termine als farbiges Band, dann die Termine mit Uhrzeit:
//              [Farbstreifen] 09:30  TITEL (laeuft bei Bedarf hin und her)
//  - Farbe je Kalender (Streifen / Band)
//  - laufender Termin: weisse Uhrzeit und Fortschrittsbalken unter der Zeile
//  - naechster Termin in den naechsten N Minuten: statt der Uhrzeit pulsierend "12MIN"
//  - vorbei: abgedunkelt; passt der Tag nicht auf eine Seite (oder hidePast), ausgeblendet
//  - passt nicht alles auf eine Seite: mehrere Seiten mit Ueberblendung, Punkte unten
//  Hintergrund: weich animiertes Licht in Nachtblau, wie bei den anderen Effekten
// ============================================================================
#include <math.h>
#include "um_mirror.h"
#include "cal_ics.h"

namespace cal {

constexpr int W = 64, H = 64;
constexpr int ROWS  = 6;                 // Zeilen je Seite
constexpr int MAXPG = 12;                // Seiten
constexpr int MAXL  = MAXE + 16;         // Zeilen insgesamt
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK, S_NO_URL };

// ----------------------------------------------------------------- Font 3x5
static const char FONT_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.:%+ /(),'&>!?#*=";
static const uint8_t FONT[][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
  {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},
  {7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{7,5,5,5,5},{2,5,5,5,2},
  {6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},
  {7,1,2,4,7},{0,0,7,0,0},{0,0,0,0,2},{0,2,0,2,0},{5,1,2,4,5},
  {0,2,7,2,0},{0,0,0,0,0},{1,1,2,4,4},{1,2,2,2,1},{4,2,2,2,4},
  {0,0,0,2,4},{2,2,0,0,0},{2,5,2,5,3},{4,2,1,2,4},{2,2,2,0,2},
  {7,1,2,0,2},{5,7,5,7,5},{0,5,2,5,0},{0,7,0,7,0}
};
constexpr int GLYPH_SPACE = 41;

static inline uint8_t u8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

// ============================================================================
class Renderer {
 public:
  bool     german   = true;
  bool     mirror   = true;
  bool     hidePast = false;             // vergangene Termine von heute ausblenden
  UmMirror mmask;
  uint8_t  pageSec   = 10;
  uint8_t  days      = 2;                // angezeigte Tage (1 = nur heute)
  uint8_t  remindMin = 15;               // Countdown vor dem naechsten Termin (0 = aus)
  uint8_t  status    = S_LOADING;
  char     errText[24] = "";
  int64_t  utcNow = 0;
  uint8_t  col[MAXCAL][3] = {{60, 140, 255}, {255, 159, 10}, {191, 90, 242}};

  Renderer() { memset(fb, 0, sizeof fb); }
  void setEvents(const Ev* e, int n) { if (n > MAXE) n = MAXE; if (n > 0) memcpy(ev, e, (size_t)n * sizeof(Ev)); nEv = n; hasData = true; }
  void clearEvents() { nEv = 0; hasData = false; }

  void step(float dt) {
    animT += dt;
    nowL = utcNow > 0 ? germanLocal(utcNow) : 0;
    buildPages();
    updatePage(dt);
    render();
  }
  const uint8_t* frame() const { return fb; }

 private:
  enum : uint8_t { K_HEAD, K_ALL, K_TIMED, K_EMPTY };
  struct Line { uint8_t kind, day; int16_t ev; };

  uint8_t fb[W * H * 3];
  Ev      ev[MAXE];
  int     nEv = 0;
  bool    hasData = false;
  int64_t nowL = 0;
  Line    ln[MAXL];
  int     nLn = 0;
  int16_t pg[MAXPG][ROWS];
  uint8_t pgN[MAXPG];
  int     nPg = 0;
  float   animT = 0, ga = 1.f, pageTimer = 0, fadeT = 1;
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
      for (int row = 0; row < 5; row++) for (int c = 0; c < 3; c++) if (gl[row] & (4 >> c))
        blendPx(x + c, y + row, r, g, b, a);
    }
  }
  void text(int x, int y, const char* s, float r, float g, float b, float a = 1.f, bool shadow = true) {
    if (shadow) textPass(x + 1, y + 1, s, 0, 0, 0, a * 0.45f);
    textPass(x, y, s, r, g, b, a);
  }
  void textC(int y, const char* s, float r, float g, float b, float a = 1.f) { text((W - textW(s)) / 2, y, s, r, g, b, a); }
  void textR(int xr, int y, const char* s, float r, float g, float b, float a = 1.f) { text(xr - textW(s) + 1, y, s, r, g, b, a); }

  // Text in [x0,x1]; passt er nicht, laeuft er langsam hin und her (alle Zeilen einer Seite gemeinsam)
  void textScroll(int x0, int x1, int y, const char* s, float r, float g, float b, float a, float t, int syncOver = 0) {
    int over = textW(s) - (x1 - x0 + 1), off = 0;
    if (over > 0) {
      int span = syncOver > over ? syncOver : over;
      const float pause = 2.0f, speed = 7.f;
      float run = span / speed, cyc = 2 * (pause + run), u = fmodf(t, cyc), pos;
      if (u < pause) pos = 0;
      else if (u < pause + run) pos = (u - pause) * speed;
      else if (u < 2 * pause + run) pos = span;
      else pos = span - (u - 2 * pause - run) * speed;
      off = (int)pos; if (off < 0) off = 0; if (off > over) off = over;
    }
    int c0 = clipX0, c1 = clipX1;
    clipX0 = x0 > c0 ? x0 : c0; clipX1 = x1 < c1 ? x1 : c1;
    text(x0 - off, y, s, r, g, b, a);
    clipX0 = c0; clipX1 = c1;
  }

  // ---------------------------------------------------------------- Zeit-Texte
  static void hhmm(int64_t L, char* b, size_t cap) {
    int sod = (int)(((L % 86400) + 86400) % 86400);
    snprintf(b, cap, "%02d:%02d", sod / 3600, (sod / 60) % 60);
  }
  void dayLabel(int64_t day, int rel, char* b, size_t cap, bool header) const {
    static const char* const WDE[7] = {"MO", "DI", "MI", "DO", "FR", "SA", "SO"};
    static const char* const WEN[7] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
    if (header && rel == 0) { snprintf(b, cap, "%s", german ? "HEUTE" : "TODAY"); return; }
    if (header && rel == 1) { snprintf(b, cap, "%s", german ? "MORGEN" : "TOMORROW"); return; }
    int y, m, d; civilFromDays(day, y, m, d);
    int wd = weekday(day);
    if (german) snprintf(b, cap, "%s %d.%d.", WDE[wd], d, m);
    else        snprintf(b, cap, "%s %d/%d", WEN[wd], m, d);
  }

  // ---------------------------------------------------------------- Zeilen und Seiten
  static bool overlaps(const Ev& e, int64_t ds, int64_t de) { return e.s < de && (e.e > ds || (e.e == e.s && e.s >= ds)); }
  bool isPast(const Ev& e) const { return e.e > e.s ? e.e <= nowL : e.s < nowL - 60; }
  void addLine(uint8_t k, uint8_t d, int16_t i) { if (nLn < MAXL) { ln[nLn].kind = k; ln[nLn].day = d; ln[nLn].ev = i; nLn++; } }

  // Vergangene Termine von heute nur zeigen, wenn alles auf eine Seite passt (hidePast: nie)
  void buildPages() {
    nLn = 0; nPg = 0;
    if (!nowL || !hasData) return;
    buildLines(hidePast); paginate();
    if (!hidePast && nPg > 1) { buildLines(true); paginate(); }
  }
  void buildLines(bool hide) {
    nLn = 0;
    const int64_t today = floorDiv(nowL, 86400);
    const int nd = days < 1 ? 1 : days;
    for (int d = 0; d < nd; d++) {
      const int64_t ds = (today + d) * 86400, de = ds + 86400;
      const int first = nLn;
      if (nd > 1) addLine(K_HEAD, d, -1);
      int cnt = 0, hidden = 0;
      for (int pass = 0; pass < 2; pass++)                 // erst ganztaegig, dann mit Uhrzeit
        for (int i = 0; i < nEv; i++) {
          const Ev& e = ev[i];
          if (!overlaps(e, ds, de)) continue;
          bool allRow = e.allDay || e.s < ds;              // mehrtaegige Termine an Folgetagen wie ganztaegig
          if ((pass == 0) != allRow) continue;
          if (!e.allDay && hide && d == 0 && isPast(e)) { hidden++; continue; }
          addLine(allRow ? K_ALL : K_TIMED, d, (int16_t)i);
          cnt++;
        }
      if (!cnt) { if (d == 0) addLine(K_EMPTY, 0, hidden ? 1 : 0); else nLn = first; }
    }
  }
  // auf Seiten verteilen; Tagesueberschrift nie allein am Seitenende, auf Folgeseiten wiederholen
  void paginate() {
    int curHead = -1;
    pgN[0] = 0; nPg = 1;
    for (int i = 0; i < nLn; i++) {
      int n = pgN[nPg - 1];
      if (ln[i].kind == K_HEAD) {
        curHead = i;
        if (n >= ROWS - 1) { if (nPg >= MAXPG) break; pgN[nPg++] = 0; }
      } else if (n >= ROWS) {
        if (nPg >= MAXPG) break;
        pgN[nPg++] = 0;
        if (curHead >= 0) pg[nPg - 1][pgN[nPg - 1]++] = (int16_t)curHead;
      }
      pg[nPg - 1][pgN[nPg - 1]++] = (int16_t)i;
    }
  }

  void updatePage(float dt) {
    int np = nPg < 1 ? 1 : nPg;
    if (page >= np) { page = 0; fading = false; pageTimer = 0; }
    if (prevPage >= np) prevPage = 0;
    pageTimer += dt;
    if (fading) { fadeT += dt / 0.6f; if (fadeT >= 1.f) { fadeT = 1.f; fading = false; } }
    if (!fading && np > 1 && pageTimer >= pageSec) {
      prevPage = page; page = (page + 1) % np; pageTimer = 0; fadeT = 0; fading = true;
    }
  }

  // ---------------------------------------------------------------- Zeichnen
  void render() {
    drawBackground();
    if (mirror) mmask.apply(fb);
    darkenRows(0, H - 1, 0.62f);
    drawHeader();
    if (status == S_NO_URL || !nowL || !hasData || nPg == 0) { drawStatus(26); return; }
    if (fading) {
      ga = 1.f - fadeT; drawPage(prevPage, pageTimer + pageSec);
      ga = fadeT;       drawPage(page, pageTimer);
      ga = 1.f;
    } else drawPage(page, pageTimer);
    drawDots();
    if (status == S_ERROR) rect(1, 61, 2, 2, 255, 70, 60, 0.8f);   // Abruf zuletzt fehlgeschlagen (alte Daten)
  }

  void drawBackground() {
    for (int y = 0; y < H; y++) {
      float t = (float)y / (H - 1);
      uint8_t r = u8(3 + 4 * t), g = u8(6 + 8 * t), b = u8(16 + 22 * t);
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
    }
    const float t = animT;
    const float cx[3] = {32 + 22 * sinf(t * 0.17f), 32 + 24 * cosf(t * 0.11f + 2.f), 32 + 26 * sinf(t * 0.09f + 4.f)};
    const float cy[3] = {20 + 14 * cosf(t * 0.13f), 44 + 12 * sinf(t * 0.15f + 1.f), 32 + 18 * cosf(t * 0.12f + 3.f)};
    const float rr[3] = {30, 34, 28};
    static const float C[3][3] = {{40, 90, 200}, {20, 150, 170}, {110, 60, 190}};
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

  void drawHeader() {
    char b[16];
    if (nowL) {
      dayLabel(floorDiv(nowL, 86400), 0, b, sizeof b, false);
      text(2, 1, b, 255, 255, 255, 0.95f);
      hhmm(nowL, b, sizeof b);
      textR(62, 1, b, 205, 215, 235, 0.85f);
    } else text(2, 1, german ? "KALENDER" : "CALENDAR", 255, 255, 255, 0.95f);
    rect(2, 8, 60, 1, 255, 255, 255, 0.18f);
  }

  void drawDots() {
    if (nPg < 2) return;
    int w = nPg * 4 - 2, x0 = (W - w) / 2;
    for (int i = 0; i < nPg; i++) rect(x0 + i * 4, 61, 2, 2, 255, 255, 255, i == page ? 0.95f : 0.3f);
  }

  void drawStatus(int y) {
    float c[3] = {205, 210, 220};
    const char* s1; const char* s2 = nullptr;
    if (status == S_NO_URL)        { s1 = german ? "KEIN KALENDER" : "NO CALENDAR"; s2 = german ? "LINK EINTRAGEN" : "ADD A LINK"; }
    else if (!nowL)                { s1 = german ? "WARTE AUF" : "WAITING"; s2 = german ? "UHRZEIT" : "FOR TIME"; }
    else if (status == S_NO_WIFI)  s1 = german ? "KEIN WLAN" : "NO WIFI";
    else if (status == S_ERROR)  { s1 = german ? "FEHLER" : "ERROR"; c[0] = 255; c[1] = 150; c[2] = 90; }
    else                           s1 = german ? "LADE..." : "LOADING...";
    textC(y, s1, c[0], c[1], c[2], 0.9f);
    if (s2) textC(y + 8, s2, 170, 180, 200, 0.85f);
    else if (status == S_ERROR && errText[0]) textC(y + 8, errText, 205, 210, 220, 0.85f);
  }

  // Text einer Zeile (fuer Breite und Zeichnen)
  void lineText(const Line& l, char* b, size_t cap) const {
    if (l.kind == K_HEAD) { dayLabel(floorDiv(nowL, 86400) + l.day, l.day, b, cap, true); return; }
    if (l.kind == K_EMPTY) { snprintf(b, cap, "%s", l.ev ? (german ? "KEINE MEHR" : "NO MORE") : (german ? "KEINE TERMINE" : "NO EVENTS")); return; }
    const Ev& e = ev[l.ev];
    const char* t = e.title[0] ? e.title : (german ? "TERMIN" : "EVENT");
    if (l.kind == K_ALL && !e.allDay) {                    // mehrtaegig mit Uhrzeit: Ende heute?
      int64_t ds = (floorDiv(nowL, 86400) + l.day) * 86400;
      if (e.e < ds + 86400) { char hm[8]; hhmm(e.e, hm, sizeof hm); snprintf(b, cap, "%s %s %s", t, german ? "BIS" : "TILL", hm); return; }
    }
    snprintf(b, cap, "%s", t);
  }

  void drawPage(int pi, float t) {
    if (pi < 0 || pi >= nPg) return;
    char b[72];
    int maxOver = 0;                                       // gemeinsamer Lauf aller langen Titel
    for (int k = 0; k < pgN[pi]; k++) {
      const Line& l = ln[pg[pi][k]];
      if (l.kind != K_ALL && l.kind != K_TIMED) continue;
      lineText(l, b, sizeof b);
      int o = textW(b) - (l.kind == K_ALL ? 58 : 37);
      if (o > maxOver) maxOver = o;
    }
    // naechster Termin (fuer den Countdown)
    int nextIdx = -1;
    if (remindMin) for (int i = 0; i < nEv; i++) if (!ev[i].allDay && ev[i].s > nowL) { nextIdx = i; break; }

    for (int k = 0; k < pgN[pi]; k++) {
      const Line& l = ln[pg[pi][k]];
      const int y = 11 + k * 8;
      lineText(l, b, sizeof b);
      if (l.kind == K_HEAD) {
        text(2, y, b, 130, 175, 255, 0.95f);
        int x = 2 + textW(b) + 3;
        if (x < 62) rect(x, y + 2, 62 - x, 1, 130, 175, 255, 0.22f);
        continue;
      }
      if (l.kind == K_EMPTY) { text(4, y, b, 150, 160, 180, 0.85f); continue; }

      const Ev& e = ev[l.ev];
      const uint8_t* c = col[e.cal < MAXCAL ? e.cal : 0];
      const bool past = l.day == 0 && isPast(e);
      const float a = past ? 0.38f : 1.f;
      if (l.kind == K_ALL) {
        rect(2, y - 1, 61, 7, c[0], c[1], c[2], past ? 0.15f : 0.42f);
        rect(2, y - 1, 1, 7, c[0], c[1], c[2], a);
        textScroll(4, 61, y, b, 255, 255, 255, a, t, maxOver);
        continue;
      }
      // Termin mit Uhrzeit
      const bool running = e.s <= nowL && nowL < e.e;
      rect(2, y - 1, 1, 7, c[0], c[1], c[2], a);
      char tm[8];
      if (l.ev == nextIdx && e.s - nowL <= (int64_t)remindMin * 60) {
        int mins = (int)((e.s - nowL + 59) / 60);
        snprintf(tm, sizeof tm, mins < 10 ? "%d MIN" : "%dMIN", mins);
        float pa = 0.65f + 0.35f * (0.5f + 0.5f * sinf(animT * 4.f));
        text(4, y, tm, 255, 214, 90, pa);
      } else {
        hhmm(e.s, tm, sizeof tm);
        if (running) text(4, y, tm, 255, 255, 255, 1.f);
        else         text(4, y, tm, 175, 190, 215, a);
      }
      textScroll(26, 62, y, b, 255, 255, 255, a, t, maxOver);
      if (running && e.e > e.s) {                          // Fortschritt des laufenden Termins
        float f = (float)(nowL - e.s) / (float)(e.e - e.s);
        int w = (int)(f * 59 + 0.5f); if (w < 1) w = 1; if (w > 59) w = 59;
        rect(4, y + 6, 59, 1, c[0], c[1], c[2], 0.2f);
        rect(4, y + 6, w, 1, c[0], c[1], c[2], 0.95f);
      }
    }
  }
};

}  // namespace cal
