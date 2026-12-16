// Matrix Clock - WLED 0.15+ usermod
// Adds a 2D effect "Matrix Clock": digital rain background + HH:MM clock + seconds.
// Rain state is kept in its own buffer, so the clock never smears into the trails.
#include "wled.h"

#define MC_MAXW 64
#define MC_MAXH 64

#define MC_STREAMS 48

typedef struct {
  int16_t head;     // head row (negative = above the panel)
  uint8_t x;        // left column
  uint8_t w;        // width 1..3
  uint8_t spd;      // speed in 1/16 rows per step
  uint8_t acc;      // fractional row accumulator
  uint8_t trail;    // trail length in rows
} McStream;

typedef struct {
  uint8_t buf[MC_MAXW][MC_MAXH];   // per-frame render target
  McStream st[MC_STREAMS];
  uint8_t tick;
} MatrixClockData;

// 3x5 font, one byte per row, bit2 = left pixel
static const uint8_t mcFont[10][5] = {
  {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
  {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,1,1}, {7,5,7,5,7}, {7,5,7,1,7}
};

#define MC_WIDE3  1   // number of 3-wide drops
#define MC_WIDE2  6   // number of 2-wide drops (everything else is 1 wide)

static void mcResetStream(McStream* m, int idx, int cols, int rows, bool initial) {
  m->w      = (idx < MC_WIDE3) ? 3 : (idx < MC_WIDE3 + MC_WIDE2 ? 2 : 1);
  m->x      = random(0, max(1, cols - m->w + 1));
  m->spd    = random(3, 17);   // 0.2 to 1 row per step, random per drop
  m->acc    = 0;
  int maxTrail = 8 + ((int)SEGMENT.intensity * (rows - 8)) / 255;
  m->trail  = random(maxTrail / 2, maxTrail + 1);
  m->head   = initial ? random(-rows, rows) : -random(2, rows / 2 + 2);
}

// When set, clock pixels take the same palette colour as the rain in their column
static const uint32_t* mcCols = nullptr;

static void mcBlock(int x, int y, int s, uint32_t c) {
  for (int j = 0; j < s; j++)
    for (int i = 0; i < s; i++) {
      uint32_t cc = mcCols ? mcCols[constrain(x + i, 0, MC_MAXW - 1)] : c;
      SEGMENT.setPixelColorXY(x + i, y + j, cc);
    }
}

static void mcDigit(int digit, int x, int y, int s, uint32_t c) {
  for (int r = 0; r < 5; r++)
    for (int col = 0; col < 3; col++)
      if ((mcFont[digit][r] >> (2 - col)) & 1)
        mcBlock(x + col * s, y + r * s, s, c);
}

static void mode_matrix_clock(void) {
  if (!strip.isMatrix) { SEGMENT.fill(SEGCOLOR(0)); return; }

  const int cols = min((int)SEG_W, MC_MAXW);
  const int rows = min((int)SEG_H, MC_MAXH);

  if (!SEGENV.allocateData(sizeof(MatrixClockData))) return;
  MatrixClockData* d = reinterpret_cast<MatrixClockData*>(SEGENV.data);

  if (SEGENV.call == 0) {
    memset(d, 0, sizeof(MatrixClockData));
    for (int i = 0; i < MC_STREAMS; i++) mcResetStream(&d->st[i], i, cols, rows, true);
  }

  const int nStreams = min((int)MC_STREAMS, (cols * 3) / 4);

  // ---- advance rain ----
  uint16_t interval = ((255 - SEGMENT.speed) * 100) / 255;        // 0..100 ms (0 = every frame)
  if (strip.now - SEGENV.step >= interval) {
    SEGENV.step = strip.now;
    d->tick++;
    for (int i = 0; i < nStreams; i++) {
      McStream* m = &d->st[i];
      m->acc += m->spd;                                   // max 16 = exactly 1 row per step, never skips rows
      if (m->acc >= 16) { m->acc -= 16; m->head++; }
      if (m->head - m->trail > rows) mcResetStream(m, i, cols, rows, false);
    }
  }

  // ---- build rain frame (streams combine with max) ----
  memset(d->buf, 0, sizeof(d->buf));
  for (int i = 0; i < nStreams; i++) {
    McStream* m = &d->st[i];
    for (int k = 0; k < m->trail; k++) {
      int y = m->head - k;
      if (y < 0 || y >= rows) continue;
      uint8_t v = 255;                                    // head
      if (k > 0) {
        uint32_t r = (uint32_t)(m->trail - k);
        v = (uint8_t)((230UL * r * r) / ((uint32_t)m->trail * m->trail));
      }
      for (int xx = m->x; xx < m->x + m->w && xx < cols; xx++)
        if (v > d->buf[xx][y]) d->buf[xx][y] = v;
    }
  }

  // ---- time ----
  int hh = hour(localTime), mm = minute(localTime), ss = second(localTime);
  if (useAMPM) { hh %= 12; if (hh == 0) hh = 12; }

  // ---- clock geometry ----
  int s = (cols >= 48) ? 3 : (cols >= 32 ? 2 : 1);
  int g = max(1, (s * 2) / 3);
  int clockW = 12 * s + s + 4 * g;
  int totalH = 5 * s;
  int x0 = ((cols - clockW) * SEGMENT.custom3) / 31;             // Clock X slider (0-31, ~17 px of travel)
  int y0 = ((rows - totalH) * SEGMENT.custom2) / 255;            // Clock Y slider (0-255, ~49 px of travel)
  int bx0 = x0 - 2, bx1 = x0 + clockW + 1, by0 = y0 - 2, by1 = y0 + totalH + 1;

  // ---- render rain (dimmed behind the clock) ----
  // Rain colour per column from the palette (palette "Default" = colour 1, so green stays green)
  uint32_t colCol[MC_MAXW];
  for (int x = 0; x < cols; x++)
    colCol[x] = SEGMENT.color_from_palette((x * 255) / max(1, cols - 1), false, false, 0);
  uint32_t clkCol  = SEGCOLOR(1);
  SEGMENT.fill(BLACK);
  for (int x = 0; x < cols; x++) {
    for (int y = 0; y < rows; y++) {
      uint8_t v = d->buf[x][y];
      if (v < 10) continue;
      uint32_t c = (v > 235) ? color_blend(colCol[x], WHITE, 150) : colCol[x];
      if (x >= bx0 && x <= bx1 && y >= by0 && y <= by1) v = ((uint16_t)v * SEGMENT.custom1) >> 8;
      SEGMENT.setPixelColorXY(x, y, color_fade(c, v));
    }
  }

  mcCols = colCol;                           // clock uses the same palette as the rain

  // ---- draw clock ----
  int x = x0;
  if (useAMPM && hh < 10) { /* blank leading zero */ } else mcDigit(hh / 10, x, y0, s, clkCol);
  x += 3 * s + g;
  mcDigit(hh % 10, x, y0, s, clkCol);
  x += 3 * s + g;
  if ((ss & 1) == 0) {                       // blinking colon
    mcBlock(x, y0 + s,     s, clkCol);
    mcBlock(x, y0 + 3 * s, s, clkCol);
  }
  x += s + g;
  mcDigit(mm / 10, x, y0, s, clkCol);
  x += 3 * s + g;
  mcDigit(mm % 10, x, y0, s, clkCol);

  mcCols = nullptr;
  return;
}
static const char _data_FX_MODE_MATRIX_CLOCK[] PROGMEM =
  "Matrix Clock@Speed,Trail length,Rain dim behind clock,Clock Y,Clock X;Rain and clock;!;2d;sx=140,ix=200,c1=60,c2=128,c3=16";

static const char _mcName[] PROGMEM = "MatrixClock";

class MatrixClockUsermod : public Usermod {
  private:
    // LDR auto-brightness settings (editable under Settings -> Usermods)
    bool  autoBri  = true;
    int   ldrPin   = 35;      // ADC1, input only
    bool  invert   = false;   // tick if the reading goes DOWN in bright light
    int   minBri   = 8;       // brightness in the dark (0-255)
    int   maxBri   = 160;     // brightness in daylight (0-255)
    int   darkRaw  = 300;     // raw ADC reading (0-4095) treated as "dark"
    int   lightRaw = 2500;    // raw ADC reading treated as "bright"

    float         smoothed = -1.0f;
    unsigned long lastRead = 0, lastApply = 0;

  public:
    void setup() override {
      strip.addEffect(255, &mode_matrix_clock, _data_FX_MODE_MATRIX_CLOCK);
      pinMode(ldrPin, INPUT);
    }

    void loop() override {
      if (!autoBri || millis() - lastRead < 100) return;
      lastRead = millis();

      int raw = analogRead(ldrPin);
      if (invert) raw = 4095 - raw;
      smoothed = (smoothed < 0) ? raw : smoothed + (raw - smoothed) * 0.05f;   // slow smoothing, no flicker

      if (millis() - lastApply < 500) return;
      lastApply = millis();
      if (bri == 0) return;                      // panel switched off: leave it alone

      float t = (smoothed - darkRaw) / (float)max(1, lightRaw - darkRaw);
      t = constrain(t, 0.0f, 1.0f);
      int target = minBri + (int)(t * (maxBri - minBri));
      if (abs(target - (int)bri) >= 2) {
        bri = constrain(target, 1, 255);
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }
    }

    void addToJsonInfo(JsonObject& root) override {
      JsonObject user = root["u"];
      if (user.isNull()) user = root.createNestedObject("u");
      JsonArray arr = user.createNestedArray(F("LDR raw"));
      arr.add((int)smoothed);
      arr.add(F(" /4095"));
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root.createNestedObject(FPSTR(_mcName));
      top["autoBrightness"] = autoBri;
      top["ldrPin"]         = ldrPin;
      top["invert"]         = invert;
      top["minBri"]         = minBri;
      top["maxBri"]         = maxBri;
      top["darkRaw"]        = darkRaw;
      top["lightRaw"]       = lightRaw;
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_mcName)];
      bool ok = !top.isNull();
      ok &= getJsonValue(top["autoBrightness"], autoBri, true);
      ok &= getJsonValue(top["ldrPin"],         ldrPin,  35);
      ok &= getJsonValue(top["invert"],         invert,  false);
      ok &= getJsonValue(top["minBri"],         minBri,  8);
      ok &= getJsonValue(top["maxBri"],         maxBri,  160);
      ok &= getJsonValue(top["darkRaw"],        darkRaw, 300);
      ok &= getJsonValue(top["lightRaw"],       lightRaw, 2500);
      return ok;
    }

    uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

static MatrixClockUsermod matrix_clock;
REGISTER_USERMOD(matrix_clock);
