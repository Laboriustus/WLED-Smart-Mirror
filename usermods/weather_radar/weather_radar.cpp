// ============================================================================
//  Usermod "Regenradar" fuer WLED (HUB75 64x64, ESP32-S3)  -  Neufassung
//  - Kontrastreiche dunkle Karte, 50 km Umkreis um den eingestellten Ort
//  - Uhrzeit der Bilder in deutscher Ortszeit (MEZ/MESZ), unabhaengig von der WLED-Zeitzone
//  - DWD-Radar: -10 min, -5 min, jetzt, +5 ... +30 min (Analyse + Nowcast)
//  - Klartext fuer den Standort: "KEIN REGEN", "REGEN IN 15 MIN", "ENDET IN 10 MIN" ...
//  - Eigener WLED-Effekt "Regenradar"
//
//  Netzwerk: eigener, schlanker HTTP/1.0-Abruf (kein HTTPClient). Die Antwort wird in grossen
//  Bloecken direkt in den PSRAM gelesen; nach jedem Block bekommt das System Zeit (vTaskDelay).
//  Hintergrund: HTTPClient::writeToStream liest chunked-Antworten byteweise und hat den ESP
//  beim Laden der Karte zum Absturz gebracht.
//
//  Quellen: Radar (c) Deutscher Wetterdienst; Karte (c) BKG (dl-de/by-2-0), TopPlusOpen
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#if defined(WX_NO_TLS)
  #define WR_TLS 0
  #define WR_TLS_NAME "aus (WX_NO_TLS)"
#elif __has_include(<NetworkClientSecure.h>)
  #include <NetworkClientSecure.h>              // Arduino-ESP32 3.x
  typedef NetworkClientSecure WrSecureClient;
  #define WR_TLS 1
  #define WR_TLS_NAME "Arduino"
#elif __has_include(<WiFiClientSecure.h>)
  #include <WiFiClientSecure.h>                 // Arduino-ESP32 2.x
  typedef WiFiClientSecure WrSecureClient;
  #define WR_TLS 1
  #define WR_TLS_NAME "Arduino"
#else
  #define WR_TLS 0
  #define WR_TLS_NAME "keins (nur HTTP)"
#endif
#include "wr_png.h"
#include "wr_http.h"
#include "wr_render.h"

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
static inline bool   umMemOk(bool tls)   { return tls ? (umFreeInternal() > 64 * 1024 && umLargestInternal() > 20 * 1024)
                                                      : (umFreeInternal() > 32 * 1024 && umLargestInternal() > 12 * 1024); }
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

class WeatherRadarUsermod;
static WeatherRadarUsermod* g_wr = nullptr;

class WeatherRadarUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > WeatherRadar) ---
  bool     enabled          = true;
  float    latitude         = 50.7753f;   // Standard: Aachen
  float    longitude        = 6.0839f;
  uint8_t  radarStepSeconds = 2;          // Anzeigedauer pro Zeitschritt
  bool     german           = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)

  // --- Laufzeit ---
  static constexpr size_t DL_CAP = 96 * 1024, WORK_CAP = 68 * 1024;
  static constexpr size_t FRAME_BYTES = (size_t)wr::RAD_PX * 4;
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  wr::Renderer* rend = nullptr;            // im PSRAM
  volatile bool taskStarted = false;
  volatile uint32_t lastRenderMs = 0;           // Effekt zuletzt gezeichnet (Task laeuft nur, solange er angezeigt wird)
  volatile bool forceFetch = false;             // Geste "neu laden" (mirror_control)
  uint32_t      lastTry = 0;                    // ausserhalb des Tasks, damit ein Neustart nicht sofort neu abruft
  bool          ok = false;
  uint32_t      lastMs = 0;

  // Puffer im PSRAM. "st*" schreibt der Netzwerk-Task, "rd*" liest der Render-Thread.
  uint8_t *dlBuf = nullptr, *workBuf = nullptr, *rgbaBuf = nullptr;
  uint8_t *stBase = nullptr, *stFrames = nullptr, *rdBase = nullptr, *rdFrames = nullptr;
  bool     bufsOk = false;

  volatile bool     radarReady = false;    // Task -> Render: neue Daten in st*
  volatile uint16_t stMask = 0;
  volatile int64_t  stNowUtc = 0;
  uint16_t          rdMask = 0;
  volatile bool     configDirty = true;    // Ort geaendert -> Karte neu laden
  bool              baseOk = false;        // Karte fuer den aktuellen Ort geladen
  volatile uint8_t  netStatus = wr::S_LOADING;

  // Zeit aus dem HTTP-Header "Date" (unabhaengig von NTP)
  char     httpDate[40] = "";
  int64_t  utcBase = 0;
  uint32_t utcMs = 0;
  bool     timeOk = false;
  int64_t  fetchedSlot = 0;                // 5-Minuten-Intervall (UTC), fuer das zuletzt geladen wurde

  char     lastErr[24] = "";
  char     mapState[24] = "";
  uint32_t lastOkMs = 0;

  static uint8_t* palloc(size_t n) {        // grosse Puffer nur im PSRAM
    return (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }

  bool allocBufs() {
    if (bufsOk) return true;
    dlBuf    = palloc(DL_CAP);
    workBuf  = palloc(WORK_CAP);
    rgbaBuf  = palloc((size_t)wr::RAD_SRC * wr::RAD_SRC * 4);
    stBase   = palloc((size_t)wr::RAD_PX * 3);
    rdBase   = palloc((size_t)wr::RAD_PX * 3);
    stFrames = palloc((size_t)wr::RAD_MAX_FRAMES * FRAME_BYTES);
    rdFrames = palloc((size_t)wr::RAD_MAX_FRAMES * FRAME_BYTES);
    if (!dlBuf || !workBuf || !rgbaBuf || !stBase || !rdBase || !stFrames || !rdFrames) {
      heap_caps_free(dlBuf); heap_caps_free(workBuf); heap_caps_free(rgbaBuf); heap_caps_free(stBase);
      heap_caps_free(rdBase); heap_caps_free(stFrames); heap_caps_free(rdFrames);
      dlBuf = workBuf = rgbaBuf = stBase = rdBase = stFrames = rdFrames = nullptr;
      return false;
    }
    memset(stFrames, 0, (size_t)wr::RAD_MAX_FRAMES * FRAME_BYTES);
    wr::makePlainBase(stBase);
    bufsOk = true;
    return true;
  }

  void setErr(const char* e) {
    snprintf(lastErr, sizeof(lastErr), "%s", e);
    Serial.printf("[Radar] %s\n", e);
  }

  // ------------------------------------------------------------ Zeit
  static int64_t daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
  }
  // "Fri, 04 Dec 2026 14:03:22 GMT" -> Unix-Zeit
  static bool parseHttpDate(const char* s, int64_t& epoch) {
    int d, y, hh, mm, ss; char mon[4] = {0};
    if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &d, mon, &y, &hh, &mm, &ss) != 6) return false;
    const char* M = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char* p = strstr(M, mon);
    if (!p) return false;
    epoch = daysFromCivil(y, (int)(p - M) / 3 + 1, d) * 86400LL + hh * 3600 + mm * 60 + ss;
    return true;
  }
  // Uhrzeit: bevorzugt die NTP-Zeit des ESP, der "Date"-Header des Servers nur als Notloesung
  // (ein zwischengespeicherter Header lies die Uhr sonst nachgehen)
  static bool ntpOk() { return toki.getTimeSource() > TOKI_TS_BAD; }
  bool haveTime() const { return ntpOk() || timeOk; }
  int64_t utcNow() const {
    if (ntpOk()) return (int64_t)toki.second();
    return utcBase + (int64_t)((millis() - utcMs) / 1000);
  }

  // ------------------------------------------------------------ Netzwerk
  // Ein GET ueber einen bereits erzeugten Client. Antwort -> dlBuf, Body danach am Anfang von dlBuf.
  // Rueckgabe: HTTP-Status oder <0 bei Fehler.
  int doGet(Client& c, const char* host, uint16_t port, const char* path, size_t& bodyLen) {
    bodyLen = 0;
    if (!c.connect(host, port)) return -2;
    char req[640];
    int rl = snprintf(req, sizeof(req),
      "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: WLED-Regenradar\r\nAccept: image/png,*/*\r\nConnection: close\r\n\r\n",
      path, host);
    if (rl <= 0 || rl >= (int)sizeof(req)) { c.stop(); return -3; }
    if (c.write((const uint8_t*)req, rl) != (size_t)rl) { c.stop(); return -4; }

    size_t n = 0, scan = 0, hdrEnd = 0; long need = -1; bool hdr = false, overflow = false;
    uint32_t last = millis();
    while (millis() - last < 15000) {
      int a = c.available();
      if (a > 0) {
        size_t room = DL_CAP - n;
        if (room == 0) { overflow = true; break; }
        size_t want = (size_t)a < 2048 ? (size_t)a : 2048;
        if (want > room) want = room;
        int r = c.read(dlBuf + n, want);
        if (r > 0) { n += r; last = millis(); }
        if (!hdr) {
          for (size_t i = scan; i + 3 < n; i++)
            if (dlBuf[i] == '\r' && dlBuf[i + 1] == '\n' && dlBuf[i + 2] == '\r' && dlBuf[i + 3] == '\n') {
              hdr = true; hdrEnd = i + 4;
              char cl[16];
              if (wr::http::findHeader(dlBuf, n, "Content-Length", cl, sizeof(cl))) need = atol(cl);
              break;
            }
          scan = n > 3 ? n - 3 : 0;
        }
        if (hdr && need >= 0 && n >= hdrEnd + (size_t)need) break;   // vollstaendig
        vTaskDelay(1);                                               // System atmen lassen
      } else {
        if (!c.connected()) break;                                   // Server hat geschlossen
        vTaskDelay(pdMS_TO_TICKS(10));
      }
    }
    c.stop();
    if (overflow) return -5;
    if (n == 0) return -6;
    httpDate[0] = 0;
    wr::http::findHeader(dlBuf, n, "Date", httpDate, sizeof(httpDate));
    int64_t ep;
    if (httpDate[0] && parseHttpDate(httpDate, ep)) { utcBase = ep; utcMs = millis(); timeOk = true; }
    size_t bl = 0;
    int st = wr::http::parseResponse(dlBuf, n, &bl);
    if (st < 0) return -7;
    bodyLen = bl;
    return st;
  }

  int httpGet(const char* host, const char* path, size_t& bodyLen) {
    UmNetGuard netGuard;                                   // nie gleichzeitig mit anderen Usermod-Abrufen
    int code = -1;
#if WR_TLS
    for (int attempt = 0; attempt < 2; attempt++) {
      if (!umMemOk(true)) {
        Serial.printf("[Radar] zu wenig Heap fuer TLS (%u KB frei, Block %u KB)\n",
                      (unsigned)(umFreeInternal() / 1024), (unsigned)(umLargestInternal() / 1024));
        return -301;
      }
      {
        WrSecureClient client;
        client.setInsecure();
        client.setHandshakeTimeout(12);
        code = doGet(client, host, 443, path, bodyLen);
      }                                                    // Client (inkl. TLS-Puffer) hier freigeben
      if (code > 0) break;
      Serial.printf("[Radar] %s -> %d (Versuch %d)\n", host, code, attempt + 1);
      vTaskDelay(pdMS_TO_TICKS(800));
    }
#else
    if (!umMemOk(false)) return -301;
    WiFiClient client;
    code = doGet(client, host, 80, path, bodyLen);
#endif
    return code;
  }

  // PNG laden und nach rgbaBuf (128x128 RGBA) dekodieren
  bool fetchPng(const char* host, const char* path, const char* stage) {
    size_t len = 0;
    int code = httpGet(host, path, len);
    char e[24];
    if (code == -301) { snprintf(e, sizeof(e), "%s: RAM knapp", stage); setErr(e); return false; }
    if (code != 200)  { snprintf(e, sizeof(e), "%s: HTTP %d", stage, code); setErr(e); return false; }
    int w = 0, h = 0;
    if (len < 33 || !wr::png::decodeRGBA(dlBuf, len, workBuf, WORK_CAP, rgbaBuf, wr::RAD_SRC, wr::RAD_SRC, &w, &h) ||
        w != wr::RAD_SRC || h != wr::RAD_SRC) {
      snprintf(e, sizeof(e), "%s: kein Bild", stage); setErr(e);
      return false;
    }
    return true;
  }

  // ------------------------------------------------------------ Abrufzyklus
  bool fetchFrame(const char* basePath, int64_t t, uint8_t* out) {
    char path[460], ts[24];
    if (t > 0) {
      time_t tt = (time_t)t; struct tm tmv; gmtime_r(&tt, &tmv);
      strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tmv);
      snprintf(path, sizeof(path), "%s&TIME=%s", basePath, ts);
    } else snprintf(path, sizeof(path), "%s", basePath);
    if (!fetchPng("maps.dwd.de", path, "Radar")) return false;
    wr::makeRadarFrame(rgbaBuf, out);
    return true;
  }

  bool fetchCycle() {
    if (!allocBufs()) { setErr(umHasPsram() ? "kein Speicher" : "kein PSRAM"); return false; }
    while (radarReady) vTaskDelay(pdMS_TO_TICKS(50));     // st* erst beschreiben, wenn die letzte Uebergabe abgeholt ist

    double bb[4];
    wr::mercatorBBox(latitude, longitude, wr::RAD_KM, bb);

    if (configDirty || !baseOk) {                          // Karte nur bei neuem Ort (oder nach Fehler) laden
      configDirty = false;
      char path[360];
      snprintf(path, sizeof(path),
        "/wms_topplus_open?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=web_light&STYLES="
        "&SRS=EPSG:3857&BBOX=%.1f,%.1f,%.1f,%.1f&WIDTH=%d&HEIGHT=%d&FORMAT=image/png",
        bb[0], bb[1], bb[2], bb[3], wr::RAD_SRC, wr::RAD_SRC);
      if (fetchPng("sgx.geodatenzentrum.de", path, "Karte")) {
        wr::makeBase(rgbaBuf, stBase); baseOk = true; snprintf(mapState, sizeof(mapState), "OK");
      } else {
        wr::makePlainBase(stBase); baseOk = false; snprintf(mapState, sizeof(mapState), "%s", lastErr);
      }
      vTaskDelay(pdMS_TO_TICKS(200));
    }

    char base[360];
    snprintf(base, sizeof(base),
      "/geoserver/dwd/wms?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=dwd:Niederschlagsradar&STYLES="
      "&SRS=EPSG:3857&BBOX=%.1f,%.1f,%.1f,%.1f&WIDTH=%d&HEIGHT=%d&FORMAT=image/png&TRANSPARENT=true",
      bb[0], bb[1], bb[2], bb[3], wr::RAD_SRC, wr::RAD_SRC);

    const int NOW = wr::RAD_NOW_IDX;
    uint16_t mask = 0;
    int64_t tn = 0;
    if (!haveTime()) {                                     // Uhrzeit noch unbekannt: ein Bild ohne TIME (liefert "Date")
      if (fetchFrame(base, 0, stFrames + NOW * FRAME_BYTES)) mask = 1u << NOW;
    }
    if (haveTime()) {
      int64_t t0 = (utcNow() / 300) * 300;                 // aktuelles 5-Minuten-Raster (DWD-Nowcast deckt es ab)
      fetchedSlot = t0;
      for (int k = 0; k < 3; k++) {                        // nur falls dieses Bild fehlt: 5/10 min zurueck
        if (fetchFrame(base, t0 - k * 300, stFrames + NOW * FRAME_BYTES)) { tn = t0 - k * 300; mask = 1u << NOW; break; }
        vTaskDelay(pdMS_TO_TICKS(200));
      }
      if (tn > 0) {
        for (int i = 0; i < wr::RAD_MAX_FRAMES; i++) {
          if (i == NOW) continue;
          vTaskDelay(pdMS_TO_TICKS(200));
          uint8_t* out = stFrames + i * FRAME_BYTES;
          if (fetchFrame(base, tn + (int64_t)wr::RAD_OFF_MIN[i] * 60, out)) mask |= 1u << i;
          else memset(out, 0, FRAME_BYTES);
        }
      }
    }
    if (!mask) return false;
    stMask = mask; stNowUtc = tn; radarReady = true;
    lastErr[0] = 0; lastOkMs = millis();
    return true;
  }

  static void taskTramp(void* arg) { static_cast<WeatherRadarUsermod*>(arg)->taskLoop(); }
  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe (Task pausiert, Stack im PSRAM)
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = wr::S_NO_WIFI; continue; }
      // Neu laden, sobald ein neues 5-Minuten-Intervall beginnt (dann gibt es ein neues "jetzt"-Bild).
      // Ohne bekannte Uhrzeit alle 5 Minuten; nach einem Fehler nach 1 Minute erneut.
      bool newSlot = ok && haveTime() && (utcNow() / 300) * 300 != fetchedSlot;
      uint32_t interval = ok ? 5UL * 60000UL : 60000UL;
      if (forceFetch || configDirty || lastTry == 0 || newSlot || millis() - lastTry >= interval) {
        forceFetch = false;
        lastTry = millis();
        ok = fetchCycle();
        if (!ok && !rdMask) netStatus = wr::S_ERROR;
      }
    }
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<wr::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_REFRESH:   forceFetch = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {                                    // Netzwerk erst starten, wenn der Effekt benutzt wird
      taskStarted = true;
      umStartTask(taskTramp, "wrFetch", 16384, this);
    }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (radarReady) {                                      // neue Daten aus dem Task uebernehmen
      memcpy(rdBase, stBase, (size_t)wr::RAD_PX * 3);
      memcpy(rdFrames, stFrames, (size_t)wr::RAD_MAX_FRAMES * FRAME_BYTES);
      rdMask = stMask;
      rend->nowUtc = stNowUtc;
      radarReady = false;
      rend->german = german;
      rend->mirror = mirror;
      rend->setData(rdBase, rdFrames, rdMask);
    }
    rend->liveUtc = haveTime() ? utcNow() : 0;                 // laufende Uhrzeit fuer "JETZT"
    rend->german  = german;
    rend->mirror = mirror;
    rend->stepSec = radarStepSeconds;
    if (!rend->hasData()) {
      rend->status = netStatus;
      snprintf(rend->errText, sizeof(rend->errText), "%s", lastErr);
    }
    rend->step(dt);

    const uint8_t* f = rend->frame();
    int w = SEGMENT.width();  if (w > wr::W) w = wr::W;
    int h = SEGMENT.height(); if (h > wr::H) h = wr::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * wr::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  static void mode_radar() { if (g_wr) g_wr->renderFrame(); }

 public:
  void setup() override {
    g_wr = this;
    strip.addEffect(255, &mode_radar, PSTR("Regenradar@;;;2"));
    umInitNetLock();
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray ra = user.createNestedArray(F("Regenradar"));
    if (rdMask) {
      char rb[40]; int c = 0; for (int i = 0; i < 16; i++) c += (rdMask >> i) & 1;
      snprintf(rb, sizeof(rb), "%d/%d Bilder%s%s", c, (int)wr::RAD_MAX_FRAMES, lastErr[0] ? ", " : "", lastErr);
      ra.add(rb);
    } else ra.add(lastErr[0] ? lastErr : (taskStarted ? "lade" : "inaktiv"));
    if (rend && rend->nowUtc > 0) {                         // Zeit des "jetzt"-Bildes (deutsche Ortszeit)
      int64_t lt = wr::germanLocal(rend->nowUtc); int sod = (int)(((lt % 86400) + 86400) % 86400);
      char tb[12]; snprintf(tb, sizeof(tb), "%02d:%02d", sod / 3600, (sod / 60) % 60);
      JsonArray za = user.createNestedArray(F("Radar Bildzeit")); za.add(tb);
    }
    if (mapState[0]) { JsonArray ma = user.createNestedArray(F("Radar Karte")); ma.add(mapState); }
    { JsonArray ta = user.createNestedArray(F("Radar TLS")); ta.add(WR_TLS_NAME); }
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]          = enabled;
    top[F("latitude")]         = latitude;
    top[F("longitude")]        = longitude;
    top[F("radarStepSeconds")] = radarStepSeconds;
    top[F("german")]           = german;
    top[F("mirror")] = mirror;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    float la = latitude, lo = longitude;
    ok &= getJsonValue(top[F("enabled")],          enabled,          true);
    ok &= getJsonValue(top[F("latitude")],         latitude,         50.7753f);
    ok &= getJsonValue(top[F("longitude")],        longitude,        6.0839f);
    ok &= getJsonValue(top[F("radarStepSeconds")], radarStepSeconds, (uint8_t)2);
    ok &= getJsonValue(top[F("german")],           german,           true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    if (radarStepSeconds < 1) radarStepSeconds = 1;
    if (radarStepSeconds > 10) radarStepSeconds = 10;
    if (la != latitude || lo != longitude) configDirty = true;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char WeatherRadarUsermod::_name[] PROGMEM = "WeatherRadar";

static WeatherRadarUsermod weatherRadarUsermod;
REGISTER_USERMOD(weatherRadarUsermod);
