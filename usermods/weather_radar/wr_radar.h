#pragma once
// ============================================================================
//  wr_radar.h - Bildverarbeitung fuer das Regenradar (ohne WLED-Abhaengigkeit)
//  - Kartenausschnitt (Web-Mercator) fuer einen festen Umkreis von 50 km
//  - Basiskarte (BKG TopPlusOpen, 128x128 RGBA)  -> sehr dunkle, ruhige 64x64-Karte
//  - Radarbild  (DWD, 128x128 RGBA)               -> 64x64 RGBA, kraeftige Echofarben
//  - Regen am Standort erkennen (fuer die Textzeile "REGEN IN 15 MIN")
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <math.h>

namespace wr {

constexpr int RAD_KM         = 50;    // Umkreis: Standort -> Kartenrand (fest)
constexpr int RAD_MAX_FRAMES = 9;     // -10, -5, jetzt, +5 ... +30 Minuten
constexpr int RAD_NOW_IDX    = 2;
static const int8_t RAD_OFF_MIN[RAD_MAX_FRAMES] = {-10, -5, 0, 5, 10, 15, 20, 25, 30};
constexpr int RAD_SRC        = 128;   // Kantenlaenge der WMS-Abfrage (2x Supersampling)
constexpr int RAD_PX         = 64 * 64;

// bbox = {xmin, ymin, xmax, ymax} in EPSG:3857, Mitte lat/lon, "km" = Mitte bis Rand
inline void mercatorBBox(double latDeg, double lonDeg, double km, double out[4]) {
  const double R = 6378137.0, kPi = 3.14159265358979323846;
  double x = R * lonDeg * kPi / 180.0;
  double y = R * log(tan(kPi / 4.0 + latDeg * kPi / 360.0));
  double half = km * 1000.0 / cos(latDeg * kPi / 180.0);       // Mercator streckt mit 1/cos(lat)
  out[0] = x - half; out[1] = y - half; out[2] = x + half; out[3] = y + half;
}

static inline float rclamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// Basiskarte: fast schwarzes Land, helle Strassen/Orte, kraeftig blaues Wasser (hoher Kontrast)
inline void makeBase(const uint8_t* rgba, uint8_t* out /* 64*64*3 */) {
  for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
    float r = 0, g = 0, b = 0;
    for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) {
      const uint8_t* s = &rgba[((y * 2 + dy) * RAD_SRC + x * 2 + dx) * 4];
      r += s[0]; g += s[1]; b += s[2];
    }
    r *= 0.25f; g *= 0.25f; b *= 0.25f;
    float L = (0.30f * r + 0.59f * g + 0.11f * b) / 255.f;
    float o[3];
    if (b - r > 12 && b >= g - 2) {                         // Wasser
      o[0] = 12; o[1] = 48; o[2] = 120;
    } else {
      float detail = rclamp01((0.95f - L) * 7.0f);          // Strassen/Siedlungen
      detail = sqrtf(detail);                               // schwache Linien deutlicher anheben
      if (g > r + 8 && g > b + 8) detail *= 0.15f;          // Wald/Wiese ausblenden
      o[0] = 3 + (150 - 3) * detail;
      o[1] = 4 + (160 - 4) * detail;
      o[2] = 7 + (180 - 7) * detail;
    }
    uint8_t* d = &out[(y * 64 + x) * 3];
    d[0] = (uint8_t)o[0]; d[1] = (uint8_t)o[1]; d[2] = (uint8_t)o[2];
  }
}

// Ersatzhintergrund, wenn die Karte nicht geladen werden kann: dunkles Gitter
inline void makePlainBase(uint8_t* out /* 64*64*3 */) {
  for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
    bool grid = (x % 16 == 0) || (y % 16 == 0);
    uint8_t* d = &out[(y * 64 + x) * 3];
    d[0] = grid ? 22 : 10; d[1] = grid ? 26 : 12; d[2] = grid ? 36 : 18;
  }
}

// Echofarbe kraeftiger (Saettigung/Helligkeit) - auf LED-Panels sonst zu blass
inline void boostEcho(float& r, float& g, float& b) {
  float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  if (mx < 1.f) return;
  float s = (mx - mn) / mx; s = s * 1.4f + 0.15f; if (s > 1.f) s = 1.f;
  float v = mx * 1.25f + 40.f; if (v > 255.f) v = 255.f;
  r = v * (1.f - s * (1.f - r / mx)); g = v * (1.f - s * (1.f - g / mx)); b = v * (1.f - s * (1.f - b / mx));
}

// Radarbild auf 64x64 verkleinern (Farbe alpha-gewichtet), Rauschen ausblenden
inline void makeRadarFrame(const uint8_t* rgba, uint8_t* out /* 64*64*4 */) {
  for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
    int sa = 0, sr = 0, sg = 0, sb = 0;
    for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) {
      const uint8_t* s = &rgba[((y * 2 + dy) * RAD_SRC + x * 2 + dx) * 4];
      sa += s[3]; sr += s[0] * s[3]; sg += s[1] * s[3]; sb += s[2] * s[3];
    }
    uint8_t* d = &out[(y * 64 + x) * 4];
    int a = sa / 4;
    if (a < 24 || sa == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
    float fr = (float)sr / sa, fg = (float)sg / sa, fb = (float)sb / sa;
    boostEcho(fr, fg, fb);
    float fa = 0.80f + 0.20f * a / 255.f; if (fa > 1.f) fa = 1.f;   // deckend: klare Kanten
    d[0] = (uint8_t)fr; d[1] = (uint8_t)fg; d[2] = (uint8_t)fb; d[3] = (uint8_t)(fa * 255.f);
  }
}

// UTC -> deutsche Ortszeit (MEZ/MESZ). EU-Regel: Sommerzeit vom letzten Sonntag im Maerz 01:00 UTC
// bis zum letzten Sonntag im Oktober 01:00 UTC. Unabhaengig von der WLED-Zeitzoneneinstellung.
inline int64_t germanLocal(int64_t utc) {
  auto daysFromCivil = [](int y, int m, int d) -> int64_t {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  };
  auto lastSunday = [&](int y, int m) -> int64_t {           // Tag (seit 1970) des letzten Sonntags im Monat
    int64_t d = daysFromCivil(y, m, 31);                     // Maerz und Oktober haben 31 Tage
    int64_t wd = ((d % 7) + 7 + 4) % 7;                      // 1970-01-01 war Donnerstag (4), 0 = Sonntag
    return d - wd;
  };
  int64_t days = utc >= 0 ? utc / 86400 : (utc - 86399) / 86400;
  int y = 1970 + (int)(days / 365);                          // Jahr bestimmen (grob, dann korrigieren)
  while (daysFromCivil(y, 1, 1) > days) y--;
  while (daysFromCivil(y + 1, 1, 1) <= days) y++;
  int64_t start = lastSunday(y, 3) * 86400 + 3600, end = lastSunday(y, 10) * 86400 + 3600;
  return utc + ((utc >= start && utc < end) ? 7200 : 3600);
}

// Regnet es am Standort (Bildmitte, 5x5 Pixel = ca. 8 km)?
inline bool rainAtCenter(const uint8_t* frame /* 64*64*4 */) {
  int hits = 0;
  for (int y = 30; y <= 34; y++) for (int x = 30; x <= 34; x++) if (frame[(y * 64 + x) * 4 + 3] >= 20) hits++;
  return hits >= 3;
}

}  // namespace wr
