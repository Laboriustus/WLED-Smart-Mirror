#pragma once
// ============================================================================
//  wx_render.h  -  Render-Engine fuer den Wetter-Usermod (64x64 RGB-Matrix)
//  Reines C++ ohne WLED-/Arduino-Abhaengigkeiten (auch am PC testbar).
//  Liefert pro step() einen 64x64 RGB-Framebuffer (uint8_t[64*64*3]).
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "um_mirror.h"

namespace ww {

constexpr int W = 64;
constexpr int H = 64;

// ----------------------------------------------------------------- Datentypen
enum Cond : uint8_t { C_CLEAR, C_PARTLY, C_CLOUDY, C_FOG, C_DRIZZLE, C_RAIN, C_HRAIN, C_SNOW, C_THUNDER };
enum Status : uint8_t { S_LOADING, S_NO_WIFI, S_ERROR, S_OK };

struct Day {
  int16_t tmax = 0, tmin = 0;
  uint8_t code = 0;
  uint8_t wday = 0;     // 0 = Sonntag ... 6 = Samstag
};

struct Data {
  bool    valid = false;
  Day     days[7];      // heute + 6 Folgetage
  int16_t temp = 0;     // aktuelle Temperatur (Marker im Balken von "heute")
  uint8_t code = 0;     // aktuelles Wetter (bestimmt den animierten Hintergrund)
  uint8_t cloud = 255;  // Bewoelkung in % (255 = unbekannt)
  bool    day = true;
};

static inline Cond mapCode(uint8_t c) {
  switch (c) {
    case 0: case 1: return C_CLEAR;
    case 2: return C_PARTLY;
    case 3: return C_CLOUDY;
    case 45: case 48: return C_FOG;
    case 51: case 53: case 55: case 56: case 57: return C_DRIZZLE;
    case 61: case 63: case 66: case 80: case 81: return C_RAIN;
    case 65: case 67: case 82: return C_HRAIN;
    case 71: case 73: case 75: case 77: case 85: case 86: return C_SNOW;
    case 95: case 96: case 99: return C_THUNDER;
    default: return C_CLOUDY;
  }
}

// Himmelszustand: bei "trockenen" Codes (0-3) entscheidet die gemessene/berechnete Bewoelkung.
// Das Modell-Wettercode-Etikett "sonnig" ist bei hoher Bewoelkung (z.B. Hochnebel) oft zu optimistisch.
static inline bool isSkyCode(uint8_t code) { return code <= 3; }
static inline Cond skyCond(uint8_t code, uint8_t cloud) {
  if (!isSkyCode(code) || cloud > 100) return mapCode(code);
  return cloud < 20 ? C_CLEAR : (cloud < 60 ? C_PARTLY : C_CLOUDY);
}

// Szenen-Parameter (werden weich ueberblendet)
enum { P_TOP = 0, P_BOT = 3, P_CLOUD = 6, P_DARK = 7, P_SUN = 8, P_STARS = 9,
       P_MOON = 10, P_RAIN = 11, P_SNOW = 12, P_FOG = 13, P_STORM = 14, NP = 15 };

static inline void targetFor(Cond c, bool day, float* p) {
  memset(p, 0, sizeof(float) * NP);
  auto col = [&](int i, float r, float g, float b) { p[i] = r; p[i + 1] = g; p[i + 2] = b; };
  switch (c) {
    case C_CLEAR:
      if (day) { col(P_TOP, 22, 92, 210); col(P_BOT, 105, 178, 242); p[P_SUN] = 1; }
      else     { col(P_TOP, 3, 6, 26);    col(P_BOT, 15, 24, 62);    p[P_STARS] = 1; p[P_MOON] = 1; }
      break;
    case C_PARTLY:
      if (day) { col(P_TOP, 36, 104, 202); col(P_BOT, 112, 172, 228); p[P_SUN] = 1; p[P_CLOUD] = 0.45f; p[P_DARK] = 0.05f; }
      else     { col(P_TOP, 5, 8, 28);     col(P_BOT, 17, 27, 60);    p[P_STARS] = 0.5f; p[P_MOON] = 1; p[P_CLOUD] = 0.45f; p[P_DARK] = 0.55f; }
      break;
    case C_CLOUDY:
      if (day) { col(P_TOP, 82, 98, 122); col(P_BOT, 138, 150, 168); p[P_CLOUD] = 0.95f; p[P_DARK] = 0.35f; }
      else     { col(P_TOP, 20, 25, 36);  col(P_BOT, 40, 48, 62);    p[P_CLOUD] = 0.95f; p[P_DARK] = 0.78f; }
      break;
    case C_FOG:
      if (day) { col(P_TOP, 132, 143, 154); col(P_BOT, 172, 180, 188); p[P_FOG] = 1; p[P_CLOUD] = 0.5f; p[P_DARK] = 0.1f; }
      else     { col(P_TOP, 32, 37, 46);    col(P_BOT, 58, 64, 72);    p[P_FOG] = 0.8f; p[P_CLOUD] = 0.4f; p[P_DARK] = 0.75f; }
      break;
    case C_DRIZZLE:
      if (day) { col(P_TOP, 70, 82, 102); col(P_BOT, 104, 117, 135); p[P_CLOUD] = 0.9f; p[P_DARK] = 0.5f; p[P_RAIN] = 0.35f; }
      else     { col(P_TOP, 15, 20, 31);  col(P_BOT, 33, 41, 55);    p[P_CLOUD] = 0.9f; p[P_DARK] = 0.8f; p[P_RAIN] = 0.35f; }
      break;
    case C_RAIN:
      if (day) { col(P_TOP, 52, 62, 82); col(P_BOT, 86, 100, 120); p[P_CLOUD] = 1; p[P_DARK] = 0.65f; p[P_RAIN] = 0.7f; }
      else     { col(P_TOP, 11, 16, 27); col(P_BOT, 27, 35, 49);   p[P_CLOUD] = 1; p[P_DARK] = 0.85f; p[P_RAIN] = 0.7f; }
      break;
    case C_HRAIN:
      if (day) { col(P_TOP, 40, 48, 66); col(P_BOT, 70, 82, 100); p[P_CLOUD] = 1; p[P_DARK] = 0.8f; p[P_RAIN] = 1; }
      else     { col(P_TOP, 8, 12, 21);  col(P_BOT, 21, 28, 41);  p[P_CLOUD] = 1; p[P_DARK] = 0.9f; p[P_RAIN] = 1; }
      break;
    case C_SNOW:
      if (day) { col(P_TOP, 104, 119, 140); col(P_BOT, 172, 186, 202); p[P_CLOUD] = 0.85f; p[P_DARK] = 0.15f; p[P_SNOW] = 1; }
      else     { col(P_TOP, 25, 33, 51);    col(P_BOT, 57, 69, 91);    p[P_CLOUD] = 0.85f; p[P_DARK] = 0.6f;  p[P_SNOW] = 1; }
      break;
    case C_THUNDER:
      if (day) { col(P_TOP, 34, 33, 54); col(P_BOT, 62, 62, 86); p[P_CLOUD] = 1; p[P_DARK] = 0.9f; p[P_RAIN] = 0.8f; p[P_STORM] = 1; }
      else     { col(P_TOP, 9, 7, 21);   col(P_BOT, 27, 25, 47); p[P_CLOUD] = 1; p[P_DARK] = 0.95f; p[P_RAIN] = 0.8f; p[P_STORM] = 1; }
      break;
  }
}

// Szenen-Ziel: bei trockenem Wetter stufenlos zwischen klarem und bedecktem Himmel mischen
static inline void targetForSky(uint8_t code, uint8_t cloud, bool day, float* p) {
  if (!isSkyCode(code) || cloud > 100) { targetFor(mapCode(code), day, p); return; }
  float a[NP], b[NP];
  targetFor(C_CLEAR, day, a); targetFor(C_CLOUDY, day, b);
  float f = ((float)cloud - 10.f) / 80.f; f = f < 0 ? 0 : (f > 1 ? 1 : f);
  f = f * f * (3.f - 2.f * f);                                  // weicher Verlauf
  for (int i = 0; i < NP; i++) p[i] = a[i] + (b[i] - a[i]) * f;
}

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

// ============================================================================
class Renderer {
 public:
  bool   german = true;
  bool    mirror = true;                 // Spiegel-Modus: Hintergrund zum Rand hin ausblenden
  UmMirror mmask;
  bool   fahrenheit = false;
  uint8_t status = S_LOADING;
  Data   data;

  Renderer() { init(); }

  void init() {
    rs = 0xA5F1C3E7u;
    animT = 0; rainAcc = 0; snowAcc = 0;
    flash = 0; flash2 = 0; boltA = 0; boltN = 0;
    nextFlash = frand(2.f, 5.f);
    targetFor(C_CLOUDY, false, tgt);
    memcpy(p, tgt, sizeof(p));
    for (int i = 0; i < NSTAR; i++) {
      stars[i].x = rnd() % W; stars[i].y = rnd() % 40;
      stars[i].ph = frand(0, 6.28f); stars[i].sp = frand(0.8f, 2.6f);
    }
    for (int i = 0; i < NB; i++) {
      blobs[i].x = i * (float)W / NB + frand(-6, 6);
      blobs[i].y = frand(3, 20);
      blobs[i].rx = frand(12, 19);
      blobs[i].ry = frand(6, 10);
      blobs[i].sp = frand(1.0f, 3.2f);
    }
    for (auto& d : drops) d.on = false;
    for (auto& s : splashes) s.on = false;
    for (auto& f : flakes) f.on = false;
  }

  void setData(const Data& d) {
    bool first = !data.valid;
    data = d; data.valid = true; status = S_OK;
    targetForSky(d.code, d.cloud, d.day, tgt);
    if (first) {                        // erster Datensatz: ohne Blende, Partikel vorwaermen
      memcpy(p, tgt, sizeof(p));
      for (int i = 0; i < 100; i++) simulate(0.05f);
    }
  }

  void step(float dt) {
    animT += dt;
    simulate(dt);
    render();
  }


  void forceFlash() { nextFlash = 0; }          // nur fuer Tests
  const uint8_t* frame() const { return fb; }

 private:
  // ---------------------------------------------------------------- Zustand
  static constexpr int NSTAR = 40, NB = 7, NDROP = 48, NSPL = 32, NFLAKE = 80;
  struct Star  { uint8_t x, y; float ph, sp; };
  struct Blob  { float x, y, rx, ry, sp; };
  struct Drop  { float x, y, vx, vy, iy; bool on; };
  struct Splash{ float x, y, age; bool on; };
  struct Flake { float bx, y, vy, ph, fr, amp; uint8_t layer; bool on; };

  uint8_t fb[W * H * 3];
  float   p[NP], tgt[NP];
  float   animT, rainAcc, snowAcc;
  float   flash, flash2, boltA, nextFlash;
  float   bx[24], by[24]; int boltN;
  Star stars[NSTAR]; Blob blobs[NB]; Drop drops[NDROP]; Splash splashes[NSPL]; Flake flakes[NFLAKE];
  uint32_t rs;
  float    ga = 1.f;                 // globale UI-Transparenz (Seitenwechsel)




  uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
  float frand(float a, float b) { return a + (b - a) * ((rnd() >> 8) * (1.0f / 16777216.0f)); }

  // ------------------------------------------------------------ Pixel-Helfer
  inline void blendPx(int x, int y, float r, float g, float b, float a) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || a <= 0) return;
    a *= ga;
    if (a > 1) a = 1;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + (r - q[0]) * a);
    q[1] = u8(q[1] + (g - q[1]) * a);
    q[2] = u8(q[2] + (b - q[2]) * a);
  }
  inline void addPx(int x, int y, float r, float g, float b) {
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) return;
    uint8_t* q = &fb[(y * W + x) * 3];
    q[0] = u8(q[0] + r); q[1] = u8(q[1] + g); q[2] = u8(q[2] + b);
  }
  void splat(float x, float y, float r, float g, float b, float a) {   // Subpixel-Punkt
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    blendPx(ix,     iy,     r, g, b, a * (1 - fx) * (1 - fy));
    blendPx(ix + 1, iy,     r, g, b, a * fx * (1 - fy));
    blendPx(ix,     iy + 1, r, g, b, a * (1 - fx) * fy);
    blendPx(ix + 1, iy + 1, r, g, b, a * fx * fy);
  }
  void line(int x0, int y0, int x1, int y1, float r, float g, float b, float a) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while (true) {
      blendPx(x0, y0, r, g, b, a);
      blendPx(x0 - 1, y0, r, g, b, a * 0.3f);
      blendPx(x0 + 1, y0, r, g, b, a * 0.3f);
      if (x0 == x1 && y0 == y1) break;
      int e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
  }

  // --------------------------------------------------------------- Simulation
  void simulate(float dt) {
    float k = 1.f - expf(-dt / 1.4f);                       // weiche Blende zwischen Wettern
    for (int i = 0; i < NP; i++) p[i] += (tgt[i] - p[i]) * k;

    for (auto& b : blobs) {                                 // Wolken ziehen langsam
      b.x += b.sp * dt;
      if (b.x - b.rx > W + 2) { b.x = -b.rx - 2; b.y = frand(3, 20); }
    }

    // Regentropfen: fallen schraeg und schlagen als Splash auf dem "Display" auf
    rainAcc += p[P_RAIN] * 45.f * dt;
    while (rainAcc >= 1.f) {
      rainAcc -= 1.f;
      for (auto& d : drops) if (!d.on) {
        d.vy = frand(60, 100); d.vx = -d.vy * 0.16f;
        d.iy = frand(8, H - 2);
        float ix = frand(0, W);
        d.x = ix + 0.16f * (d.iy + 4); d.y = -4; d.on = true;
        break;
      }
    }
    for (auto& d : drops) if (d.on) {
      d.x += d.vx * dt; d.y += d.vy * dt;
      if (d.y >= d.iy) {
        d.on = false;
        for (auto& s : splashes) if (!s.on) { s.x = d.x; s.y = d.y; s.age = 0; s.on = true; break; }
      }
    }
    for (auto& s : splashes) if (s.on) { s.age += dt; if (s.age > SPL_LIFE) s.on = false; }

    // Schnee: drei Tiefenebenen
    snowAcc += p[P_SNOW] * 11.f * dt;
    while (snowAcc >= 1.f) {
      snowAcc -= 1.f;
      for (auto& f : flakes) if (!f.on) {
        int r = rnd() % 10;
        f.layer = r < 5 ? 0 : (r < 8 ? 1 : 2);
        f.vy  = f.layer == 0 ? frand(5, 8) : (f.layer == 1 ? frand(9, 13) : frand(14, 19));
        f.amp = f.layer == 0 ? 1.0f : (f.layer == 1 ? 1.8f : 2.8f);
        f.fr = frand(0.8f, 1.6f); f.ph = frand(0, 6.28f);
        f.bx = frand(0, W); f.y = -2; f.on = true;
        break;
      }
    }
    for (auto& f : flakes) if (f.on) { f.y += f.vy * dt; f.ph += f.fr * dt; if (f.y > H + 2) f.on = false; }

    // Gewitter
    flash *= expf(-dt * 8.f);
    if (boltA > 0) boltA -= dt * 3.2f;
    if (flash2 > 0) { flash2 -= dt; if (flash2 <= 0) flash = flash > 0.75f ? flash : 0.75f; }
    if (p[P_STORM] > 0.5f) {
      nextFlash -= dt;
      if (nextFlash <= 0) {
        flash = 1.f; flash2 = frand(0.10f, 0.20f);
        if (rnd() % 100 < 60) makeBolt();
        nextFlash = frand(4.f, 11.f);
      }
    }
  }

  static constexpr float SPL_LIFE = 0.42f;

  void makeBolt() {
    boltN = 0; boltA = 1.f;
    float x = frand(10, 54), y = 0, endY = frand(28, 46);
    while (y < endY && boltN < 24) {
      bx[boltN] = x; by[boltN] = y; boltN++;
      x += frand(-5, 5); y += frand(3, 6);
    }
  }

  // ------------------------------------------------------------------ Render
  void render() {
    drawSky(); drawStars(); drawSun(); drawMoon(); drawClouds(); drawFog();
    drawRain(); drawSnow(); drawLightning();
    if (mirror) mmask.apply(fb);
    drawUI();
  }

  void drawSky() {
    for (int y = 0; y < H; y++) {
      float t = (float)y / (H - 1);
      uint8_t r = u8(p[P_TOP]     + (p[P_BOT]     - p[P_TOP])     * t);
      uint8_t g = u8(p[P_TOP + 1] + (p[P_BOT + 1] - p[P_TOP + 1]) * t);
      uint8_t b = u8(p[P_TOP + 2] + (p[P_BOT + 2] - p[P_TOP + 2]) * t);
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = r; q[1] = g; q[2] = b; }
    }
  }

  void drawStars() {
    float s = p[P_STARS]; if (s < 0.01f) return;
    for (auto& st : stars) {
      float b = 0.55f + 0.45f * sinf(animT * st.sp + st.ph); b *= b;
      addPx(st.x, st.y, 200 * b * s, 210 * b * s, 255 * b * s);
    }
  }

  void drawSun() {
    float s = p[P_SUN]; if (s < 0.01f) return;
    const float cx = 55.f, cy = 7.f;
    float R = 26.f + 1.5f * sinf(animT * 0.7f);
    for (int y = 0; y < 36; y++) for (int x = 24; x < W; x++) {
      float dx = x - cx, dy = y - cy, d2 = dx * dx + dy * dy;
      if (d2 > R * R) continue;
      float d = sqrtf(d2), g = 1.f - d / R; g *= g;
      addPx(x, y, 255 * g * 0.50f * s, 200 * g * 0.45f * s, 90 * g * 0.30f * s);
      float core = 3.6f - d;
      if (core > 0) blendPx(x, y, 255, 246, 205, clamp01(core) * s);
    }
  }

  void drawMoon() {
    float m = p[P_MOON]; if (m < 0.01f) return;
    const float cx = 55.f, cy = 8.f;
    for (int y = 0; y < 26; y++) for (int x = 38; x < W; x++) {
      float dx = x - cx, dy = y - cy, d2 = dx * dx + dy * dy;
      if (d2 < 144) { float g = 1.f - sqrtf(d2) / 12.f; g *= g; addPx(x, y, 38 * g * m, 48 * g * m, 90 * g * m); }
      float ex = x - (cx + 2.6f), ey = y - (cy - 1.6f);
      if (d2 <= 21.2f && ex * ex + ey * ey >= 16.f) blendPx(x, y, 236, 236, 214, m);
    }
  }

  void drawClouds() {
    float amt = p[P_CLOUD]; if (amt < 0.02f) return;
    float dk = p[P_DARK];
    float cr = 238 + (62 - 238) * dk, cg = 243 + (68 - 243) * dk, cb = 252 + (84 - 252) * dk;
    for (int i = 0; i < NB; i++) {
      Blob& b = blobs[i];
      float s = clamp01(amt * NB - i);
      float rx = b.rx * s, ry = b.ry * s;
      if (rx < 1 || ry < 1) continue;
      float irx2 = 1.f / (rx * rx), iry2 = 1.f / (ry * ry);
      int y0 = (int)(b.y - ry), y1 = (int)(b.y + ry) + 1, x0 = (int)(b.x - rx), x1 = (int)(b.x + rx) + 1;
      if (y0 < 0) { y0 = 0; }
      if (y1 > H - 1) { y1 = H - 1; }
      if (x0 < 0) { x0 = 0; }
      if (x1 > W - 1) { x1 = W - 1; }
      for (int y = y0; y <= y1; y++) {
        float dy = y - b.y, ey = dy * dy * iry2;
        if (ey >= 1) continue;
        float sh = 1.f - 0.22f * (dy / ry * 0.5f + 0.5f);          // unten etwas dunkler
        for (int x = x0; x <= x1; x++) {
          float dx = x - b.x, t = 1.f - (dx * dx * irx2 + ey);
          if (t <= 0) continue;
          float a = t * 1.8f; if (a > 1) a = 1;
          blendPx(x, y, cr * sh, cg * sh, cb * sh, a * 0.92f);
        }
      }
    }
  }

  void drawFog() {
    float f = p[P_FOG]; if (f < 0.01f) return;
    float A[W], B[H];
    for (int x = 0; x < W; x++) A[x] = sinf(x * 0.13f + animT * 0.35f);
    for (int y = 0; y < H; y++) B[y] = sinf(y * 0.22f - animT * 0.22f);
    float fr = p[P_BOT] + 70, fg = p[P_BOT + 1] + 70, fb2 = p[P_BOT + 2] + 70;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
      float v = 0.5f + 0.25f * (A[x] + B[y]);
      blendPx(x, y, fr, fg, fb2, f * v * 0.55f);
    }
  }

  void drawRain() {
    for (auto& d : drops) if (d.on) {
      float len = sqrtf(d.vx * d.vx + d.vy * d.vy), ux = d.vx / len, uy = d.vy / len;
      static const float al[4] = {0.9f, 0.55f, 0.3f, 0.12f};
      for (int k = 0; k < 4; k++)
        blendPx((int)lroundf(d.x - ux * k), (int)lroundf(d.y - uy * k), 185, 212, 255, al[k]);
    }
    static const float cs[8] = {1, .707f, 0, -.707f, -1, -.707f, 0, .707f};
    static const float sn[8] = {0, .707f, 1, .707f, 0, -.707f, -1, -.707f};
    for (auto& s : splashes) if (s.on) {
      float u = s.age / SPL_LIFE, r = u * 3.2f, a = (1.f - u) * 0.9f;
      if (r < 0.9f) { blendPx((int)lroundf(s.x), (int)lroundf(s.y), 205, 225, 255, a); }
      else for (int k = 0; k < 8; k++)
        blendPx((int)lroundf(s.x + cs[k] * r), (int)lroundf(s.y + sn[k] * r * 0.7f), 190, 215, 255, a * 0.8f);
    }
  }

  void drawSnow() {
    static const float br[3] = {0.38f, 0.7f, 1.0f};
    for (auto& f : flakes) if (f.on) {
      float x = f.bx + sinf(f.ph) * f.amp, a = br[f.layer] * 1.5f;
      splat(x, f.y, 238, 244, 255, a);
      if (f.layer == 2) { splat(x + 1, f.y, 238, 244, 255, a * 0.45f); splat(x, f.y + 1, 238, 244, 255, a * 0.45f); }
    }
  }

  void drawLightning() {
    if (flash > 0.01f) {
      for (int y = 0; y < H; y++) {
        float k = flash * (1.f - 0.45f * y / H);
        for (int x = 0; x < W; x++) addPx(x, y, 95 * k, 100 * k, 130 * k);
      }
    }
    if (boltA > 0.02f)
      for (int i = 0; i + 1 < boltN; i++)
        line((int)bx[i], (int)by[i], (int)bx[i + 1], (int)by[i + 1], 238, 228, 255, clamp01(boltA));
  }

  // ------------------------------------------------------------------- Text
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
      for (int row = 0; row < 5; row++) for (int col = 0; col < 3; col++)
        if (gl[row] & (4 >> col))
          for (int dy = 0; dy < sc; dy++) for (int dx = 0; dx < sc; dx++)
            blendPx(x + col * sc + dx, y + row * sc + dy, r, g, b, a);
    }
  }
  void text(int x, int y, const char* s, int sc, float r, float g, float b, float a = 1.f) {
    textPass(x + 1, y + 1, s, sc, 0, 0, 0, a * 0.45f);        // weicher Schatten
    textPass(x, y, s, sc, r, g, b, a);
  }
  void textC(int y, const char* s, int sc, float r, float g, float b, float a = 1.f) {
    text((W - textW(s, sc)) / 2, y, s, sc, r, g, b, a);
  }

  // ------------------------------------------------------------------ Icons
  void px8(int x, int y, uint8_t r, uint8_t g, uint8_t b) { blendPx(x, y, r, g, b, 1.f); }

  // --------------------------------------------------------------------- UI

  void drawUI() {
    if (!data.valid) { drawStatus(); return; }
    drawWeek();
  }

  void drawStatus() {
    textC(24, german ? "7 TAGE" : "7 DAYS", 1, 255, 255, 255, 0.9f);
    const char* s = status == S_NO_WIFI ? (german ? "KEIN WLAN" : "NO WIFI")
                  : status == S_ERROR   ? (german ? "FEHLER" : "ERROR")
                                        : (german ? "LADE..." : "LOADING...");
    textC(32, s, 1, 200, 205, 215, 0.9f);
  }

  void darken(int yStart, int yFull, float fullF) {
    for (int y = yStart; y < H; y++) {
      float f = y >= yFull ? fullF : 1.f - (1.f - fullF) * (y - yStart + 1) / (float)(yFull - yStart + 1);
      f = 1.f - (1.f - f) * ga;
      for (int x = 0; x < W; x++) { uint8_t* q = &fb[(y * W + x) * 3]; q[0] = u8(q[0] * f); q[1] = u8(q[1] * f); q[2] = u8(q[2] * f); }
    }
  }

  static void tempColor(float c, float& r, float& g, float& b) {
    static const float st[5][4] = {{0,80,170,255},{10,120,210,160},{20,255,210,70},{28,255,120,40},{36,255,70,40}};
    if (c <= st[0][0]) { r = st[0][1]; g = st[0][2]; b = st[0][3]; return; }
    for (int i = 1; i < 5; i++) if (c <= st[i][0]) {
      float t = (c - st[i-1][0]) / (st[i][0] - st[i-1][0]);
      r = st[i-1][1] + (st[i][1] - st[i-1][1]) * t; g = st[i-1][2] + (st[i][2] - st[i-1][2]) * t; b = st[i-1][3] + (st[i][3] - st[i-1][3]) * t;
      return;
    }
    r = st[4][1]; g = st[4][2]; b = st[4][3];
  }

  void miniIcon(Cond c, int x0, int y0) {                     // 7x7 px
    static const char* const BM[9][7] = {
      {"...O...",".O...O.","..YYY..","O.YYY.O","..YYY..",".O...O.","...O..."},      // klar
      {".O.....","OYY.WW.",".YYWWWW","..WWWWW","..WWWWW","...WWW.","......."},      // teilw. bewoelkt
      {"..GG...",".GGGGG.","GGGWWW.","GGWWWWW",".WWWWWW","..WWWW.","......."},      // bedeckt
      {".......",".GGGGG.",".......","GGGGGG.",".......",".GGGGGG","......."},      // Nebel
      {"..GG...",".GGGGG.","GGGGGGG",".GGGGG.","..B..B.",".......",".B..B.."},      // Niesel
      {"..GG...",".GGGGG.","GGGGGGG",".GGGGG.","..B..B.",".B..B..","B..B..."},      // Regen
      {"..KK...",".KKKKK.","KKKKKKK",".KKKKK.",".B.B.B.","..B.B..",".B.B.B."},      // Starkregen
      {"..GG...",".GGGGG.","GGGGGGG",".GGGGG.","..S..S.",".S..S..","..S..S."},      // Schnee
      {"..KK...",".KKKKK.","KKKKKKK",".KKKKK.","...LL..","..LL...","...L..."}       // Gewitter
    };
    for (int y = 0; y < 7; y++) for (int x = 0; x < 7; x++) {
      char ch = BM[c][y][x]; uint8_t r, g, b;
      switch (ch) {
        case 'W': r = 238; g = 243; b = 252; break;  case 'G': r = 150; g = 160; b = 178; break;
        case 'K': r = 96;  g = 103; b = 122; break;  case 'Y': r = 255; g = 208; b = 60;  break;
        case 'O': r = 255; g = 172; b = 40;  break;  case 'B': r = 80;  g = 165; b = 255; break;
        case 'S': r = 255; g = 255; b = 255; break;  case 'L': r = 255; g = 214; b = 40;  break;
        default: continue;
      }
      px8(x0 + x, y0 + y, r, g, b);
    }
  }

  void drawWeek() {
    darken(5, 8, 0.58f);
    textC(1, german ? "7 TAGE" : "7 DAYS", 1, 235, 238, 245, 0.9f);
    static const char* const DE[7] = {"SO", "MO", "DI", "MI", "DO", "FR", "SA"};
    static const char* const EN[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    int lo = data.days[0].tmin, hi = data.days[0].tmax;
    for (int i = 1; i < 7; i++) { if (data.days[i].tmin < lo) lo = data.days[i].tmin; if (data.days[i].tmax > hi) hi = data.days[i].tmax; }
    if (hi - lo < 1) hi = lo + 1;
    const int bx0 = 36, bw = 14;
    char b[12];
    for (int i = 0; i < 7; i++) {
      const Day& d = data.days[i]; int y0 = 8 + i * 8;
      const char* lab = i == 0 ? (german ? "HEU" : "TOD") : (german ? DE[d.wday % 7] : EN[d.wday % 7]);
      if (i == 0) text(1, y0 + 1, lab, 1, 255, 214, 90, 1.f); else text(1, y0 + 1, lab, 1, 235, 238, 245, 0.95f);
      miniIcon(mapCode(d.code), 13, y0);
      snprintf(b, sizeof b, "%d", d.tmin);
      text(34 - textW(b, 1), y0 + 1, b, 1, 170, 185, 205, 0.95f);
      for (int x = 0; x < bw; x++) for (int k = 2; k <= 4; k++) blendPx(bx0 + x, y0 + k, 255, 255, 255, 0.15f);
      int xl = bx0 + (d.tmin - lo) * (bw - 1) / (hi - lo), xh = bx0 + (d.tmax - lo) * (bw - 1) / (hi - lo);
      for (int x = xl; x <= xh; x++) {
        float t = lo + (x - bx0) * (float)(hi - lo) / (bw - 1), r, g, bl;
        tempColor(fahrenheit ? (t - 32.f) / 1.8f : t, r, g, bl);
        for (int k = 2; k <= 4; k++) blendPx(x, y0 + k, r, g, bl, 1.f);
      }
      if (i == 0) {                                                   // aktuelle Temperatur als Marker
        int xm = bx0 + (data.temp - lo) * (bw - 1) / (hi - lo);
        if (xm < bx0) { xm = bx0; }
        if (xm > bx0 + bw - 1) { xm = bx0 + bw - 1; }
        for (int k = 1; k <= 5; k++) blendPx(xm, y0 + k, 255, 255, 255, 1.f);
      }
      snprintf(b, sizeof b, "%d", d.tmax);
      text(52, y0 + 1, b, 1, 255, 255, 255, 1.f);
    }
  }


  // ---------------------------------------------------------------- Radar
  // Radar-Zeitleiste: nur vorhandene Bilder, in zeitlicher Reihenfolge


  // Kennzeichen-Beschriftungen (werden nur bei geaenderter Karte neu berechnet)


};

}  // namespace ww
