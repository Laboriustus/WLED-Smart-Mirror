// ============================================================================
//  Usermod "Wetter 7 Tage" fuer WLED (HUB75, ESP32-S3)
//  - 7-Tage-Vorhersage: Wochentag, Icon, Tiefst-/Hoechstwert, farbiger Temperaturbalken
//  - Animierter Hintergrund (Sonne, Mond/Sterne, Wolken, Regen, Schnee, Gewitter, Nebel)
//    passend zum heutigen Wetter
//  - Wird als WLED-Effekt "Wetter 7 Tage" registriert (2D-Effekt)
//  - Eigenstaendiger Usermod (eigener Abruf, eigene Einstellungen); das aktuelle Wetter samt
//    Regenradar ist der Usermod weather_current.
//  Quelle: Wetterdaten Open-Meteo.com
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#include "um_fetch.h"                           // eigener Block-Abruf statt HTTPClient (HTTPClient stuerzte ab)
#include "ww_render.h"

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
static inline bool   umHasPsram()        { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0; }
// genug internen RAM fuer einen Abruf? (TLS-Handshake braucht deutlich mehr als Klartext-HTTP)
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
#ifdef UM_ENGINE_INTERNAL                              // Testschalter: -D UM_ENGINE_INTERNAL legt die Engine in den normalen Heap
  return new (std::nothrow) T();
#else
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
  return p ? new (p) T() : nullptr;
#endif
}

class WeatherWeekUsermod;
static WeatherWeekUsermod* g_ww = nullptr;

class WeatherWeekUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > WeatherWeek) ---
  bool     enabled       = true;
  float    latitude      = 50.7753f;   // Standard: Aachen
  float    longitude     = 6.0839f;
  uint16_t updateMinutes = 30;         // Tagesvorhersage aendert sich langsam
  bool     fahrenheit    = false;
  bool     german        = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)
  String   weatherModel  = "auto";     // "auto", "best_match" oder Open-Meteo-Modellname

  // --- Laufzeit ---
  ww::Renderer*     rend = nullptr;           // liegt im PSRAM (wird beim ersten Rendern angelegt)
  volatile bool     taskStarted = false;
  volatile uint32_t lastRenderMs = 0;           // Effekt zuletzt gezeichnet (Task laeuft nur, solange er angezeigt wird)
  uint32_t          lastAttempt = 0;            // ausserhalb des Tasks, damit ein Neustart nicht sofort neu abruft
  bool              lastOk = false;
  ww::Data          pending;
  volatile bool     newData      = false;
  volatile bool     forceRefresh = true;
  volatile uint8_t  netStatus    = ww::S_LOADING;
  SemaphoreHandle_t mtx          = nullptr;
  uint32_t          lastMs       = 0;
  bool              infoValid    = false;
  char              lastErr[32]  = "";
  char              modelUsed[40] = "";
  uint8_t*          dlBuf        = nullptr;      // Antwortpuffer fuer den Abruf
  static constexpr size_t DL_CAP = 16 * 1024;    // 7-Tage-Antwort ist ca. 1-2 KB
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  // ------------------------------------------------------------ Netzwerk-Task
  static void taskTramp(void* arg) { static_cast<WeatherWeekUsermod*>(arg)->taskLoop(); }

  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe (Task pausiert, Stack im PSRAM)
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = ww::S_NO_WIFI; continue; }
      uint32_t now = millis();
      uint32_t interval = lastOk ? (uint32_t)updateMinutes * 60000UL : 30000UL;
      if (forceRefresh || lastAttempt == 0 || now - lastAttempt >= interval) {
        forceRefresh = false;
        lastAttempt = now;
        lastOk = fetchWeek();
        if (!lastOk && !infoValid) netStatus = ww::S_ERROR;
      }
    }
  }

  // Wettermodell je Standort (Open-Meteo "models"). Leer = best_match (Open-Meteo waehlt selbst).
  static const char* pickModel(float lat, float lon) {
    if (lat >= 46 && lat <= 56 && lon >= 3 && lon <= 20)    return "icon_seamless";          // DWD ICON: Mitteleuropa
    if (lat >= 41 && lat <= 51.5f && lon >= -5.5f && lon <= 8) return "meteofrance_seamless"; // Frankreich
    if (lat >= 49.5f && lat <= 61 && lon >= -11 && lon <= 2) return "ukmo_seamless";         // UK Met Office
    if (lat >= 56 && lat <= 72 && lon >= 4 && lon <= 32)    return "metno_seamless";         // Nordeuropa
    if (lat >= 35 && lat <= 72 && lon >= -25 && lon <= 45)  return "icon_seamless";          // restliches Europa
    if (lat >= 24 && lat <= 72 && lon >= -170 && lon <= -50) return "gfs_seamless";          // Nordamerika
    if (lat >= 24 && lat <= 46 && lon >= 122 && lon <= 146) return "jma_seamless";           // Japan
    if (lat >= -45 && lat <= -10 && lon >= 112 && lon <= 155) return "bom_access_global";    // Australien
    return "";
  }

  // Wochentag: 0 = Sonntag ... 6 = Samstag (Sakamoto)
  static uint8_t weekday(int y, int m, int d) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12) return 0;
    if (m < 3) y -= 1;
    return (uint8_t)((y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7);
  }

  void setErr(const char* e) {
    snprintf(lastErr, sizeof(lastErr), "%s", e);
    Serial.printf("[Wetter 7 Tage] Fehler: %s\n", e);
  }

  bool fetchWeek() {
    UmNetGuard netGuard;
    Serial.printf("[Wetter 7 Tage] Heap intern: %u KB frei, groesster Block %u KB\n", (unsigned)(umFreeInternal() / 1024), (unsigned)(umLargestInternal() / 1024));
    if (!umMemOk(false)) { setErr("wenig Speicher"); return false; }
    String cfg = weatherModel; cfg.trim();
    const char* mdl = (cfg.length() == 0 || cfg == "auto") ? pickModel(latitude, longitude)
                    : (cfg == "best_match" ? "" : cfg.c_str());
    if (!dlBuf) {                                          // Antwortpuffer (einmalig, bevorzugt PSRAM)
      dlBuf = (uint8_t*)heap_caps_malloc(DL_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!dlBuf) dlBuf = (uint8_t*)malloc(DL_CAP);
      if (!dlBuf) { setErr("kein Speicher"); return false; }
    }
    char path[560];
    size_t len = 0; int code = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
      char mp[64] = "";
      if (attempt == 0 && mdl[0]) snprintf(mp, sizeof(mp), "&models=%s", mdl);
      snprintf(path, sizeof(path),
        "/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,weather_code,cloud_cover,is_day"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min"
        "&forecast_days=7&timezone=auto%s%s",
        latitude, longitude, fahrenheit ? "&temperature_unit=fahrenheit" : "", mp);
      {
        WiFiClient client;
        code = umf::get(client, "api.open-meteo.com", 80, path, dlBuf, DL_CAP, len);
      }
      if (code == 200) snprintf(modelUsed, sizeof(modelUsed), "%s", (attempt == 0 && mdl[0]) ? mdl : "best_match");
      if (code == 400 && attempt == 0 && mdl[0]) continue;   // unbekanntes Modell -> ohne Modell wiederholen
      break;
    }
    if (code != 200) {
      snprintf(lastErr, sizeof(lastErr), "HTTP %d", code);
      Serial.printf("[Wetter 7 Tage] Abruf fehlgeschlagen: %s\n", lastErr);
      return false;
    }

    DynamicJsonDocument doc(8192);
    if (deserializeJson(doc, (const char*)dlBuf, len)) { setErr("JSON"); return false; }

    ww::Data d;
    JsonObject cur = doc["current"];
    if (cur.isNull()) { setErr("Daten fehlen"); return false; }
    d.temp  = (int16_t)lroundf(cur["temperature_2m"] | 0.0f);
    d.code  = cur["weather_code"] | 0;
    d.cloud = cur["cloud_cover"] | 255;
    d.day   = (cur["is_day"] | 1) == 1;

    JsonObject dl = doc["daily"];
    JsonArray dt = dl["time"];
    int nd = dt.size() < 7 ? (int)dt.size() : 7;
    if (nd < 7) { setErr("zu wenig Tage"); return false; }
    for (int i = 0; i < nd; i++) {
      d.days[i].tmax = (int16_t)lroundf(dl["temperature_2m_max"][i] | 0.0f);
      d.days[i].tmin = (int16_t)lroundf(dl["temperature_2m_min"][i] | 0.0f);
      d.days[i].code = dl["weather_code"][i] | 0;
      const char* ds = dt[i] | "";                // "2026-12-04"
      if (strlen(ds) >= 10) d.days[i].wday = weekday(atoi(ds), atoi(ds + 5), atoi(ds + 8));
    }
    d.valid = true;

    xSemaphoreTake(mtx, portMAX_DELAY);
    pending = d; newData = true;
    xSemaphoreGive(mtx);
    netStatus = ww::S_OK;
    lastErr[0] = 0;
    return true;
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<ww::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_REFRESH:   forceRefresh = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {                            // Netzwerk-Task erst starten, wenn der Effekt wirklich benutzt wird
      taskStarted = true;
      umStartTask(taskTramp, "wwFetch", 8192, this);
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
    rend->fahrenheit = fahrenheit;
    if (!infoValid) rend->status = netStatus;
    rend->step(dt);

    const uint8_t* f = rend->frame();
    int w = SEGMENT.width();  if (w > ww::W) w = ww::W;
    int h = SEGMENT.height(); if (h > ww::H) h = ww::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * ww::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  // Neuere WLED-Versionen: Effektfunktionen geben void zurueck
  static void mode_week() { if (g_ww) g_ww->renderFrame(); }

 public:
  void setup() override {
    mtx  = xSemaphoreCreateMutex();
    g_ww = this;
    strip.addEffect(255, &mode_week, PSTR("Wetter 7 Tage@;;;2"));
    umInitNetLock();
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Wetter 7 Tage"));
    { JsonArray ha = user.createNestedArray(F("Heap intern")); char hb[40]; snprintf(hb, sizeof(hb), "%u KB frei, Block %u KB", (unsigned)(umFreeInternal() / 1024), (unsigned)(umLargestInternal() / 1024)); ha.add(hb); }
    arr.add(infoValid ? "OK" : (lastErr[0] ? lastErr : "lade"));
    if (modelUsed[0]) { JsonArray ma = user.createNestedArray(F("Modell 7 Tage")); ma.add(modelUsed); }
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]       = enabled;
    top[F("latitude")]      = latitude;
    top[F("longitude")]     = longitude;
    top[F("updateMinutes")] = updateMinutes;
    top[F("fahrenheit")]    = fahrenheit;
    top[F("german")]        = german;
    top[F("mirror")] = mirror;
    top[F("weatherModel")]  = weatherModel;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    float la = latitude, lo = longitude; String oldModel = weatherModel;
    ok &= getJsonValue(top[F("enabled")],       enabled,       true);
    ok &= getJsonValue(top[F("latitude")],      latitude,      50.7753f);
    ok &= getJsonValue(top[F("longitude")],     longitude,     6.0839f);
    ok &= getJsonValue(top[F("updateMinutes")], updateMinutes, (uint16_t)30);
    ok &= getJsonValue(top[F("fahrenheit")],    fahrenheit,    false);
    ok &= getJsonValue(top[F("german")],        german,        true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    ok &= getJsonValue(top[F("weatherModel")],  weatherModel,  String("auto"));
    if (updateMinutes < 10) updateMinutes = 10;   // API schonen
    if (la != latitude || lo != longitude || oldModel != weatherModel) forceRefresh = true;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char WeatherWeekUsermod::_name[] PROGMEM = "WeatherWeek";

static WeatherWeekUsermod weatherWeekUsermod;
REGISTER_USERMOD(weatherWeekUsermod);
