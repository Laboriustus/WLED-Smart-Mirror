// ============================================================================
//  Usermod "Luft & Pollen" fuer WLED (HUB75 64x64, ESP32-S3)
//  - Seite 1: Europaeischer Luftqualitaetsindex mit Bewertung, PM2.5, PM10, NO2, O3,
//             UV-Index (Hoechstwert heute)
//  - Seite 2: Pollenflug heute/morgen: Erle, Birke, Graeser, Beifuss, Ambrosia
//  - Animierter Hintergrund, Farbe nach Luftqualitaet
//  - Wird als WLED-Effekt "Luft & Pollen" registriert (2D-Effekt)
//  Quelle: Open-Meteo Air Quality API (CAMS Europa), kostenlos, ohne API-Schluessel, Klartext-HTTP
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#include "um_fetch.h"                           // eigener Block-Abruf statt HTTPClient (HTTPClient stuerzte ab)
#include "aq_render.h"

// ---- Gemeinsame Hilfen gegen Speicher-/Netzwerk-Engpaesse (identische Kopie in jedem Netzwerk-Usermod) ----
#include <new>
#include <esp_heap_caps.h>
extern "C" { __attribute__((weak)) SemaphoreHandle_t um_net_lock = nullptr; }   // wird von allen Usermods gemeinsam genutzt
static inline void umInitNetLock() { if (!um_net_lock) um_net_lock = xSemaphoreCreateRecursiveMutex(); }
struct UmNetGuard {                                    // serialisiert Netzwerkabrufe ueber alle Usermods hinweg
  UmNetGuard()  { if (um_net_lock) xSemaphoreTakeRecursive(um_net_lock, portMAX_DELAY); }
  ~UmNetGuard() { if (um_net_lock) xSemaphoreGiveRecursive(um_net_lock); }
};
static inline size_t umFreeInternal()    { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
static inline size_t umLargestInternal() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }
static inline bool   umMemOk(bool tls)   { return tls ? (umFreeInternal() > 80 * 1024 && umLargestInternal() > 32 * 1024)
                                                      : (umFreeInternal() > 40 * 1024 && umLargestInternal() > 16 * 1024); }
// Netzwerk-Task starten: Stack (8-16 KB) im PSRAM, damit der knappe interne RAM nicht zerstueckelt wird.
// Der Task bleibt dauerhaft bestehen und pausiert, solange sein Effekt nicht angezeigt wird.
// (Die Tasks duerfen deshalb nie selbst in den Flash schreiben.)
static inline bool umStartTask(TaskFunction_t fn, const char* name, uint32_t stack, void* arg) {
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
    StackType_t*  stk = (StackType_t*)heap_caps_malloc(stack, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    StaticTask_t* tcb = (StaticTask_t*)heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (stk && tcb && xTaskCreateStaticPinnedToCore(fn, name, stack, arg, 1, stk, tcb, 0)) return true;
    heap_caps_free(stk); heap_caps_free(tcb);
  }
  return xTaskCreatePinnedToCore(fn, name, stack, arg, 1, nullptr, 0) == pdPASS;
}
template <class T> static T* umNewInPsram() {          // grosse Objekte nicht in den knappen internen RAM legen
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
  return p ? new (p) T() : nullptr;
}

class AirQualityUsermod;
static AirQualityUsermod* g_aq = nullptr;

class AirQualityUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > AirQuality) ---
  bool     enabled       = true;
  float    latitude      = 50.7753f;   // Standard: Aachen
  float    longitude     = 6.0839f;
  uint16_t updateMinutes = 30;         // Werte sind Stundenwerte
  uint8_t  pageSeconds   = 8;          // Anzeigedauer je Seite
  bool     showPollen    = true;       // Seite "Pollen" anzeigen
  bool     german        = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)

  // --- Laufzeit ---
  aq::Renderer*     rend = nullptr;
  volatile bool     taskStarted = false;
  volatile uint32_t lastRenderMs = 0;           // Effekt zuletzt gezeichnet (Task laeuft nur, solange er angezeigt wird)
  uint32_t          lastAttempt = 0;            // ausserhalb des Tasks, damit ein Neustart nicht sofort neu abruft
  bool              lastOk = false;
  aq::Data          pending;
  volatile bool     newData      = false;
  volatile bool     forceRefresh = true;
  volatile uint8_t  netStatus    = aq::S_LOADING;
  SemaphoreHandle_t mtx          = nullptr;
  uint32_t          lastMs       = 0;
  bool              infoValid    = false;
  char              lastErr[24]  = "";
  float             infoAqi      = -1;
  uint8_t*          dlBuf        = nullptr;
  static constexpr size_t DL_CAP = 16 * 1024;    // Antwort ca. 3 KB
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  // ------------------------------------------------------------ Netzwerk-Task
  static void taskTramp(void* arg) { static_cast<AirQualityUsermod*>(arg)->taskLoop(); }
  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe (Task pausiert, Stack im PSRAM)
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = aq::S_NO_WIFI; continue; }
      uint32_t now = millis();
      uint32_t interval = lastOk ? (uint32_t)updateMinutes * 60000UL : 60000UL;
      if (forceRefresh || lastAttempt == 0 || now - lastAttempt >= interval) {
        forceRefresh = false;
        lastAttempt = now;
        lastOk = fetchData();
        if (!lastOk && !infoValid) netStatus = aq::S_ERROR;
      }
    }
  }

  static uint8_t weekday(int y, int m, int d) {         // 0 = Sonntag (Sakamoto)
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12) return 0;
    if (m < 3) y -= 1;
    return (uint8_t)((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
  }
  void setErr(const char* e) { snprintf(lastErr, sizeof(lastErr), "%s", e); Serial.printf("[Luft/Pollen] Fehler: %s\n", e); }

  bool fetchData() {
    UmNetGuard netGuard;
    if (!umMemOk(false)) { setErr("wenig Speicher"); return false; }
    if (!dlBuf) {
      dlBuf = (uint8_t*)heap_caps_malloc(DL_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!dlBuf) dlBuf = (uint8_t*)malloc(DL_CAP);
      if (!dlBuf) { setErr("kein Speicher"); return false; }
    }
    char path[400];
    snprintf(path, sizeof(path),
      "/v1/air-quality?latitude=%.4f&longitude=%.4f"
      "&current=european_aqi,pm10,pm2_5,nitrogen_dioxide,ozone"
      "&hourly=uv_index,alder_pollen,birch_pollen,grass_pollen,mugwort_pollen,ragweed_pollen"
      "&forecast_days=2&timezone=auto", latitude, longitude);
    size_t len = 0; int code;
    {
      WiFiClient client;
      code = umf::get(client, "air-quality-api.open-meteo.com", 80, path, dlBuf, DL_CAP, len, "WLED-Luft");
    }
    if (code != 200) { char e[24]; snprintf(e, sizeof(e), "HTTP %d", code); setErr(e); return false; }

    PSRAMDynamicJsonDocument doc(24 * 1024);
    if (deserializeJson(doc, (const char*)dlBuf, len)) { setErr("JSON"); return false; }
    JsonObject cur = doc["current"];
    JsonObject hr  = doc["hourly"];
    if (cur.isNull() || hr.isNull()) { setErr("Daten fehlen"); return false; }

    aq::Data d;
    d.eaqi = cur["european_aqi"].isNull()     ? -1.f : cur["european_aqi"].as<float>();
    d.pm25 = cur["pm2_5"].isNull()            ? -1.f : cur["pm2_5"].as<float>();
    d.pm10 = cur["pm10"].isNull()             ? -1.f : cur["pm10"].as<float>();
    d.no2  = cur["nitrogen_dioxide"].isNull() ? -1.f : cur["nitrogen_dioxide"].as<float>();
    d.o3   = cur["ozone"].isNull()            ? -1.f : cur["ozone"].as<float>();

    // Stundenwerte -> Tageshoechstwerte fuer heute (Tag 0) und morgen (Tag 1)
    JsonArray tm = hr["time"];
    const char* first = tm[0] | "";
    if (strlen(first) < 10) { setErr("Daten fehlen"); return false; }
    int y = atoi(first), m = atoi(first + 5), dd = atoi(first + 8);
    d.wday[0] = weekday(y, m, dd); d.wday[1] = (d.wday[0] + 1) % 7;
    static const char* const KEYS[aq::NPOL] = {"alder_pollen", "birch_pollen", "grass_pollen", "mugwort_pollen", "ragweed_pollen"};
    JsonArray uv = hr["uv_index"];
    JsonArray pa[aq::NPOL];
    for (int k = 0; k < aq::NPOL; k++) pa[k] = hr[KEYS[k]];
    int n = tm.size();
    for (int i = 0; i < n; i++) {
      const char* ts = tm[i] | "";
      int day = strncmp(ts, first, 10) == 0 ? 0 : 1;
      if (day == 0 && !uv[i].isNull()) { float v = uv[i].as<float>(); if (v > d.uvMax) d.uvMax = v; }
      for (int k = 0; k < aq::NPOL; k++) {
        if (pa[k].isNull() || pa[k][i].isNull()) continue;
        d.polAvail = true;
        float v = pa[k][i].as<float>();
        if (v > d.pol[k][day]) d.pol[k][day] = v;
      }
    }
    d.valid = true;

    xSemaphoreTake(mtx, portMAX_DELAY);
    pending = d; newData = true;
    xSemaphoreGive(mtx);
    infoAqi = d.eaqi;
    netStatus = aq::S_OK;
    lastErr[0] = 0;
    return true;
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<aq::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_REFRESH:   forceRefresh = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {                                    // Abrufe erst, wenn der Effekt benutzt wird
      taskStarted = true;
      umStartTask(taskTramp, "aqFetch", 8192, this);
    }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (newData && xSemaphoreTake(mtx, 0) == pdTRUE) {
      rend->setData(pending);
      infoValid = true;
      newData = false;
      xSemaphoreGive(mtx);
    }
    rend->german     = german;
    rend->mirror = mirror;
    rend->pageSec    = pageSeconds;
    rend->showPollen = showPollen;
    rend->status     = netStatus;
    snprintf(rend->errText, sizeof(rend->errText), "%s", lastErr);
    rend->step(dt);

    const uint8_t* f = rend->frame();
    int w = SEGMENT.width();  if (w > aq::W) w = aq::W;
    int h = SEGMENT.height(); if (h > aq::H) h = aq::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * aq::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  static void mode_air() { if (g_aq) g_aq->renderFrame(); }

 public:
  void setup() override {
    mtx  = xSemaphoreCreateMutex();
    g_aq = this;
    strip.addEffect(255, &mode_air, PSTR("Luft & Pollen@;;;2"));
    umInitNetLock();
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Luft & Pollen"));
    char b[32];
    if (infoValid) { snprintf(b, sizeof(b), "EAQI %d%s%s", (int)lroundf(infoAqi), lastErr[0] ? ", " : "", lastErr); arr.add(b); }
    else arr.add(lastErr[0] ? lastErr : (taskStarted ? "lade..." : "inaktiv"));
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]       = enabled;
    top[F("latitude")]      = latitude;
    top[F("longitude")]     = longitude;
    top[F("updateMinutes")] = updateMinutes;
    top[F("pageSeconds")]   = pageSeconds;
    top[F("showPollen")]    = showPollen;
    top[F("german")]        = german;
    top[F("mirror")] = mirror;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    float la = latitude, lo = longitude;
    ok &= getJsonValue(top[F("enabled")],       enabled,       true);
    ok &= getJsonValue(top[F("latitude")],      latitude,      50.7753f);
    ok &= getJsonValue(top[F("longitude")],     longitude,     6.0839f);
    ok &= getJsonValue(top[F("updateMinutes")], updateMinutes, (uint16_t)30);
    ok &= getJsonValue(top[F("pageSeconds")],   pageSeconds,   (uint8_t)8);
    ok &= getJsonValue(top[F("showPollen")],    showPollen,    true);
    ok &= getJsonValue(top[F("german")],        german,        true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    if (updateMinutes < 15) updateMinutes = 15;          // Stundenwerte: oefter abrufen bringt nichts
    pageSeconds = constrain(pageSeconds, 3, 60);
    if (la != latitude || lo != longitude) forceRefresh = true;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char AirQualityUsermod::_name[] PROGMEM = "AirQuality";

static AirQualityUsermod airQualityUsermod;
REGISTER_USERMOD(airQualityUsermod);
