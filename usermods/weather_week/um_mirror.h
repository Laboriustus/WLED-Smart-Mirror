// um_mirror.h - Spiegel-Modus fuer die 64x64-Effekte
// (identische Kopie in weather_current, weather_week, weather_radar, flight_radar, air_quality, indoor_climate)
//
// Hinter einem Spionspiegel ist Schwarz unsichtbar (wirkt wie Spiegel). Flaechige Hintergruende
// (Himmel, Aurora-Licht, Karten) reichen sonst bis an den Panelrand und zeigen das 19x19-cm-Quadrat.
// apply() blendet nur diese Hintergrundebene zu den Raendern hin weich nach Schwarz aus
// (abgerundetes Quadrat, Superellipse n=4). Text, Symbole, Flugzeuge usw. werden danach gezeichnet
// und bleiben voll hell -> die Inhalte "schweben" im Spiegel.
// Die Maske (ein Viertel, 32x32 Byte) liegt im Renderer-Objekt (PSRAM), kein interner RAM.
#pragma once
#include <stdint.h>
#include <math.h>

struct UmMirror {
  static constexpr int N = 32;           // Viertel einer 64x64-Matrix
  uint8_t q[N * N];
  bool    built = false;

  // r0: bis hier volle Helligkeit, r1: hier waere es ganz schwarz (Pixel vom Mittelpunkt; 1 px ~ 3 mm)
  // 21.5..32.3: sehr weicher Verlauf ueber ~3 cm, halbe Helligkeit ~1,5 cm vor dem Panelrand,
  // 0,5 cm vor dem Rand noch ~10 %, die aeusserste Pixelreihe praktisch schwarz.
  void build(float r0 = 21.5f, float r1 = 32.3f) {
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
      float dx = 31.5f - x, dy = 31.5f - y;
      float d = powf(dx * dx * dx * dx + dy * dy * dy * dy, 0.25f);
      float t = (d - r0) / (r1 - r0);
      if (t < 0) t = 0; if (t > 1) t = 1;
      float m = 1.f - t * t * (3.f - 2.f * t);       // smoothstep
      q[y * N + x] = (uint8_t)(m * 255.f + 0.5f);
    }
    built = true;
  }

  // fb: RGB, 64x64; nur Zeilen y0..y1 bearbeiten
  void apply(uint8_t* fb, int y0 = 0, int y1 = 63) {
    if (!built) build();
    for (int y = y0; y <= y1; y++) {
      int my = y < N ? y : 63 - y;
      for (int x = 0; x < 64; x++) {
        int mx = x < N ? x : 63 - x;
        uint16_t m = q[my * N + mx];
        if (m == 255) continue;
        uint8_t* p = &fb[(y * 64 + x) * 3];
        p[0] = (uint8_t)((p[0] * m) >> 8); p[1] = (uint8_t)((p[1] * m) >> 8); p[2] = (uint8_t)((p[2] * m) >> 8);
      }
    }
  }
};
