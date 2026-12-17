// ============================================================================
//  Usermod "Uhr" (Watchface) fuer WLED (HUB75 64x64, ESP32-S3)
//  - Uhrzeit und Datum im Stil des Apple-Sperrbildschirms: grosse runde Ziffern, Datum darueber
//  - Farben nach Sonnenstand am eingestellten Ort (WLED: Einstellungen > Zeit > Breite/Laenge)
//  - Lichtsensor (Usermod LDR_autobrightness oder eigener Pin): heller Raum -> kraeftiger,
//    dunkler Raum -> dunkler und waermer, sehr dunkel -> roter Nachtmodus
//  - Eigener WLED-Effekt "Uhr"; kein Netzwerkzugriff (Uhrzeit per NTP von WLED)
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#include <new>
#include <esp_heap_caps.h>
#include "wf_render.h"

// vom Usermod LDR_autobrightness bereitgestellt (-1, wenn er fehlt oder aus ist)
extern "C" { __attribute__((weak)) volatile int16_t um_ldr_raw = -1; }

template <class T> static T* umNewInPsram() {
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
  return p ? new (p) T() : nullptr;
}

class WatchfaceUsermod;
static WatchfaceUsermod* g_wf = nullptr;

class WatchfaceUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > Watchface) ---
  bool    enabled  = true;
  bool    german   = true;
  bool    mirror   = true;
  bool    showSun  = true;      // naechsten Sonnenauf-/untergang anzeigen
  int     nightLdr = 30;        // Rohwert, darunter roter Nachtmodus (0 = aus)
  int8_t  ldrPin   = -1;        // -1: Wert vom Usermod LDR_autobrightness; sonst eigener ADC-Pin

  static const char _name[];
  wf::Renderer* rend = nullptr;
  uint32_t lastMs = 0;
  float    ownLdr = -1;
  uint8_t* snap = nullptr;      // Diagnose-Kopie eines fertigen Bildes
  volatile bool snapReq = false, snapDone = false;
  volatile int  testLdr = -1;   // Diagnose: Lichtwert vorgeben (-1 = Sensor)
  volatile int64_t testUtc = 0; // Diagnose: Uhrzeit vorgeben (0 = echte Zeit)

  int readLdr() {
    if (testLdr >= 0) return testLdr;
    if (ldrPin < 0) return um_ldr_raw;
    int raw = analogRead(ldrPin);
    ownLdr = ownLdr < 0 ? raw : ownLdr * 0.95f + raw * 0.05f;
    return (int)ownLdr;
  }

  void renderFrame() {
    if (!rend) { rend = umNewInPsram<wf::Renderer>(); if (!rend) return; }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    rend->mirror   = mirror;
    rend->german   = german;
    rend->showSun  = showSun;
    rend->nightLdr = nightLdr;
    rend->nightCtl = um_night;
    rend->lat      = latitude;
    rend->lon      = longitude;
    rend->ldrRaw   = readLdr();
    rend->utc      = testUtc ? (int64_t)testUtc : (toki.getTimeSource() > TOKI_TS_BAD ? (int64_t)toki.second() : 0);
    rend->step(dt);

    const uint8_t* fb = rend->frame();
    if (snapReq && snap) { memcpy(snap, fb, (size_t)wf::PX * 3); snapReq = false; snapDone = true; }
    int w = SEGMENT.width();  if (w > wf::W) w = wf::W;
    int h = SEGMENT.height(); if (h > wf::H) h = wf::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &fb[(y * wf::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }
  static void mode_watchface() { if (g_wf && g_wf->enabled) g_wf->renderFrame(); else SEGMENT.fill(BLACK); }

 public:
  void setup() override {
    g_wf = this;
    strip.addEffect(255, &mode_watchface, PSTR("Uhr@;;;2"));
    // Diagnose: aktuelles Bild als rohe RGB-Daten (64x64x3).
    //   ?ldr=<0..4095> gibt den Lichtwert vor (-1 = Sensor), ?utc=<Unix-Zeit> die Uhrzeit (0 = echt)
    server.on(F("/uhr.rgb"), HTTP_GET, [](AsyncWebServerRequest* r) {
      WatchfaceUsermod* u = g_wf;
      if (!u || !u->rend) { r->send(404, F("text/plain"), F("Effekt noch nicht aktiv")); return; }
      bool set = false;
      if (r->hasParam(F("ldr"))) { u->testLdr = r->getParam(F("ldr"))->value().toInt(); set = true; }
      if (r->hasParam(F("utc"))) { u->testUtc = atoll(r->getParam(F("utc"))->value().c_str()); set = true; }
      if (set) { r->send(200, F("text/plain"), F("ok")); return; }
      if (!u->snap) u->snap = (uint8_t*)heap_caps_malloc((size_t)wf::PX * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!u->snap) { r->send(500); return; }
      u->snapDone = false; u->snapReq = true;
      for (int i = 0; i < 40 && !u->snapDone; i++) delay(5);
      if (!u->snapDone) { u->snapReq = false; r->send(503, F("text/plain"), F("Effekt nicht sichtbar")); return; }
      r->send_P(200, F("application/octet-stream"), u->snap, (size_t)wf::PX * 3);
    });
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray a = user.createNestedArray(F("Uhr"));
    if (!rend) { a.add(F("inaktiv")); return; }
    char b[96];
    snprintf(b, sizeof b, "%s, Sonne %.1f Grad, Licht %d%%%s", rend->phase, rend->elevation, (int)(rend->light * 100),
             rend->redMode > 0.5f ? ", Nachtmodus" : "");
    a.add(b);
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]  = enabled;
    top[F("german")]   = german;
    top[F("mirror")]   = mirror;
    top[F("showSun")]  = showSun;
    top[F("nightLdr")] = nightLdr;
    top[F("ldrPin")]   = ldrPin;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    ok &= getJsonValue(top[F("enabled")],  enabled,  true);
    ok &= getJsonValue(top[F("german")],   german,   true);
    ok &= getJsonValue(top[F("mirror")],   mirror,   true);
    ok &= getJsonValue(top[F("showSun")],  showSun,  true);
    ok &= getJsonValue(top[F("nightLdr")], nightLdr, 30);
    ok &= getJsonValue(top[F("ldrPin")],   ldrPin,   (int8_t)-1);
    nightLdr = constrain(nightLdr, 0, 4095);
    if (ldrPin >= 0) pinMode(ldrPin, INPUT);
    ownLdr = -1;
    return ok;
  }

  void appendConfigData(Print& s) override {
    s.print(F("addInfo('Watchface:nightLdr',1,'Lichtwert (0-4095), darunter roter Nachtmodus; 0 = aus. Aktueller Wert: siehe Info-Seite. Nur ohne Usermod MirrorControl, sonst gilt dessen Zeitfenster');"));
    s.print(F("addInfo('Watchface:ldrPin',1,'-1 = Wert vom Usermod LDR AutoBrightness');"));
    s.print(F("addInfo('Watchface:showSun',1,'n&auml;chster Sonnenauf-/untergang unter der Uhrzeit');"));
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char WatchfaceUsermod::_name[] PROGMEM = "Watchface";

static WatchfaceUsermod watchfaceUsermod;
REGISTER_USERMOD(watchfaceUsermod);
