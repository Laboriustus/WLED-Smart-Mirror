// ============================================================================
//  Usermod "Flugradar" fuer WLED (HUB75 64x64, ESP32-S3)
//  - Live-Flugzeuge im Umkreis (Standard 50 km) um den eingestellten Ort
//  - Daten: ADS-B-Empfaengernetz adsb.lol (frei, ohne API-Schluessel, HTTPS)
//  - Karte: BKG TopPlusOpen (dl-de/by-2-0), sehr dunkel, damit die Flugzeuge hervortreten
//  - Flugzeuge als Pixel-Sprites in 16 Richtungen, Farbe nach Hoehe, fluessige Bewegung,
//    bisherige Flugbahn als ausblendende Spur
//    (Position wird zwischen den Abrufen aus Kurs und Geschwindigkeit fortgeschrieben)
//  - Hubschrauber mit eigenem Symbol (drehender Rotor); besondere Flugzeuge (Notfall, Rettung, Polizei,
//    Militaer, seltene Typen) hervorgehoben und in der Fusszeile bevorzugt
//  - Fusszeile: Rufzeichen, Hoehe, Typ, Entfernung / Geschwindigkeit, Start>Ziel - Flugzeug fuer Flugzeug
//    (Routen aus vrs-standing-data.adsb.lol, je Rufzeichen zwischengespeichert)
//  - Eigener WLED-Effekt "Flugradar"
//
//  Abrufe laufen nur, solange der Effekt tatsaechlich angezeigt wird.
//  Netzwerk ueber um_fetch.h (eigener HTTP/1.0-GET, kein HTTPClient - siehe dort).
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#if defined(WX_NO_TLS)
  #define FR_TLS 0
#elif __has_include(<NetworkClientSecure.h>)
  #include <NetworkClientSecure.h>              // Arduino-ESP32 3.x
  typedef NetworkClientSecure FrSecureClient;
  #define FR_TLS 1
#elif __has_include(<WiFiClientSecure.h>)
  #include <WiFiClientSecure.h>                 // Arduino-ESP32 2.x
  typedef WiFiClientSecure FrSecureClient;
  #define FR_TLS 1
#else
  #define FR_TLS 0
#endif
#include "um_fetch.h"
#include "fr_png.h"
#include "fr_render.h"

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
static inline bool   umMemOk(bool tls)   { return tls ? (umFreeInternal() > 64 * 1024 && umLargestInternal() > 28 * 1024)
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
template <class T> static T* umNewInPsram() {
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
  return p ? new (p) T() : nullptr;
}

class FlightRadarUsermod;
static FlightRadarUsermod* g_fr = nullptr;

class FlightRadarUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > FlightRadar) ---
  bool     enabled        = true;
  float    latitude       = 50.7753f;     // Standard: Aachen
  float    longitude      = 6.0839f;
  uint8_t  radiusKm       = 50;           // Standort -> Kartenrand
  uint8_t  refreshSeconds = 10;           // Abrufintervall
  uint8_t  cycleSeconds   = 8;            // Anzeigedauer je Flugzeug in der Fusszeile
  bool     showGround     = false;        // Flugzeuge/Fahrzeuge am Boden anzeigen
  bool     aviationUnits  = false;        // Fuss/Knoten statt Meter/km/h
  bool     german         = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)
  uint8_t  trailMinutes   = 3;            // Laenge der Flugbahn (0 = aus)
  bool     showRoute      = true;         // Start-/Zielflughafen abrufen und anzeigen
  bool     highlight      = true;         // besondere Flugzeuge hervorheben (Notfall, Rettung, Militaer, selten)

  // --- Laufzeit ---
  static constexpr size_t DL_CAP = 128 * 1024, WORK_CAP = 68 * 1024;
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  fr::Renderer* rend = nullptr;
  fr::RouteCache* routes = nullptr;        // Start/Ziel je Rufzeichen (PSRAM)
  volatile bool taskStarted = false;
  uint32_t lastMs = 0;
  volatile uint32_t lastRenderMs = 0;      // Effekt zuletzt gezeichnet (Abrufe nur, solange er laeuft)

  uint8_t *dlBuf = nullptr, *stBase = nullptr, *rdBase = nullptr;
  fr::Aircraft *stAc = nullptr, *rdAc = nullptr;
  bool     bufsOk = false;

  volatile bool     dataReady = false;     // Task -> Render
  volatile int      stCount = 0;
  volatile uint32_t stMs = 0;
  float             stLat = 0, stLon = 0, stKm = 50;
  volatile bool     configDirty = true;    // Ort/Radius geaendert -> Karte neu laden
  bool              baseOk = false;
  uint32_t          lastMapTry = 0;
  volatile uint8_t  netStatus = fr::S_LOADING;
  uint32_t          rdMs = 0;              // Zeitpunkt der angezeigten Daten

  int64_t  utcBase = 0;                    // Uhrzeit aus dem Feld "now" der API
  uint32_t utcMs = 0;
  char     lastErr[24] = "";
  char     mapState[24] = "";
  int      lastCount = -1;
  int      lastSpecial = 0;                // davon besondere (Notfall, Rettung, Militaer ...)
  uint8_t* snap = nullptr;                 // Diagnose-Kopie eines fertigen Bildes
  volatile bool snapReq = false, snapDone = false;
  volatile uint32_t demoUntil = 0;         // Diagnose: Test-Flugzeuge einblenden (bis millis())
  volatile bool forceFetch = false;

  static uint8_t* palloc(size_t n) { return (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

  bool allocBufs() {
    if (bufsOk) return true;
    dlBuf  = palloc(DL_CAP);
    stBase = palloc((size_t)fr::PX * 3);
    rdBase = palloc((size_t)fr::PX * 3);
    stAc   = (fr::Aircraft*)palloc(sizeof(fr::Aircraft) * fr::MAX_AC);
    rdAc   = (fr::Aircraft*)palloc(sizeof(fr::Aircraft) * fr::MAX_AC);
    if (!dlBuf || !stBase || !rdBase || !stAc || !rdAc) {
      heap_caps_free(dlBuf); heap_caps_free(stBase); heap_caps_free(rdBase); heap_caps_free(stAc); heap_caps_free(rdAc);
      dlBuf = stBase = rdBase = nullptr; stAc = rdAc = nullptr;
      return false;
    }
    fr::makePlainBase(stBase);
    if (!routes) routes = umNewInPsram<fr::RouteCache>();
    bufsOk = true;
    return true;
  }

  void setErr(const char* e) { snprintf(lastErr, sizeof(lastErr), "%s", e); Serial.printf("[Flugradar] %s\n", e); }

  // Uhrzeit: bevorzugt die NTP-Zeit des ESP. Das Feld "now" der API nur als Notloesung, solange
  // noch keine NTP-Zeit da ist (eine verspaetete/zwischengespeicherte Antwort lies die Uhr sonst nachgehen).
  int64_t utcNow() const {
    if (toki.getTimeSource() > TOKI_TS_BAD) return (int64_t)toki.second();
    if (utcBase > 0) return utcBase + (int64_t)((millis() - utcMs) / 1000);
    return 0;
  }

  // ------------------------------------------------------------ Netzwerk
  int httpsGet(const char* host, const char* path, size_t& len) {
    UmNetGuard netGuard;                                   // nie gleichzeitig mit anderen Usermod-Abrufen
    int code = -1;
#if FR_TLS
    for (int attempt = 0; attempt < 2; attempt++) {
      if (!umMemOk(true)) return -301;
      {
        FrSecureClient client;
        client.setInsecure();
        client.setHandshakeTimeout(12);
        code = umf::get(client, host, 443, path, dlBuf, DL_CAP, len, "WLED-Flugradar", true);
      }                                                    // TLS-Puffer hier freigeben
      vTaskDelay(pdMS_TO_TICKS(300));                      // Heap kurz erholen lassen (WLED-Heapwaechter)
      if (code > 0) break;
      vTaskDelay(pdMS_TO_TICKS(800));
    }
#else
    if (!umMemOk(false)) return -301;
    WiFiClient client;
    code = umf::get(client, host, 80, path, dlBuf, DL_CAP, len, "WLED-Flugradar", true);
#endif
    return code;
  }

  void loadMap(float lat, float lon, float km) {
    lastMapTry = millis();
    uint8_t* work = palloc(WORK_CAP);
    uint8_t* rgba = palloc((size_t)fr::MAP_SRC * fr::MAP_SRC * 4);
    bool ok = false;
    if (work && rgba) {
      double bb[4];
      fr::mercatorBBox(lat, lon, km, bb);
      char path[360];
      snprintf(path, sizeof(path),
        "/wms_topplus_open?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=web_light&STYLES="
        "&SRS=EPSG:3857&BBOX=%.1f,%.1f,%.1f,%.1f&WIDTH=%d&HEIGHT=%d&FORMAT=image/png",
        bb[0], bb[1], bb[2], bb[3], fr::MAP_SRC, fr::MAP_SRC);
      size_t len = 0;
      int code = httpsGet("sgx.geodatenzentrum.de", path, len);
      int w = 0, h = 0;
      if (code != 200) snprintf(mapState, sizeof(mapState), "HTTP %d", code);
      else if (len < 33 || !fr::png::decodeRGBA(dlBuf, len, work, WORK_CAP, rgba, fr::MAP_SRC, fr::MAP_SRC, &w, &h) ||
               w != fr::MAP_SRC || h != fr::MAP_SRC) snprintf(mapState, sizeof(mapState), "kein Bild");
      else { fr::makeBase(rgba, stBase); ok = true; snprintf(mapState, sizeof(mapState), "OK"); }
    } else snprintf(mapState, sizeof(mapState), "kein Speicher");
    heap_caps_free(work); heap_caps_free(rgba);
    if (!ok) fr::makePlainBase(stBase);
    baseOk = ok;
  }

  // "8965b8" / "~1234ab" -> Zahl
  static uint32_t parseHex(const char* s) { if (!s) return 0; if (*s == '~') s++; return (uint32_t)strtoul(s, nullptr, 16); }
  static void copyTrim(char* dst, size_t cap, const char* s) {
    size_t k = 0;
    if (s) for (; *s && k + 1 < cap; s++) if (*s != ' ') dst[k++] = *s;
    dst[k] = 0;
  }

  bool fetchFlights(float lat, float lon, float km) {
    // Abfrage-Kreis deckt auch die Bildecken ab (Radius * Wurzel 2), in Seemeilen
    int nm = (int)ceilf(km * 1.415f / 1.852f);
    if (nm < 1) nm = 1; if (nm > 250) nm = 250;
    char path[96];
    snprintf(path, sizeof(path), "/v2/point/%.4f/%.4f/%d", lat, lon, nm);
    size_t len = 0;
    int code = httpsGet("api.adsb.lol", path, len);
    uint32_t tRecv = millis();
    char e[24];
    if (code == -301) { setErr("RAM knapp"); return false; }
    if (code == -5)   { setErr("zu viele Daten"); return false; }
    if (code != 200)  { snprintf(e, sizeof(e), "HTTP %d", code); setErr(e); return false; }

    StaticJsonDocument<384> filter;
    JsonObject f = filter["ac"].createNestedObject();
    f["hex"] = true; f["flight"] = true; f["r"] = true; f["t"] = true; f["alt_baro"] = true;
    f["gs"] = true; f["track"] = true; f["true_heading"] = true; f["lat"] = true; f["lon"] = true; f["seen_pos"] = true;
    f["category"] = true; f["dbFlags"] = true; f["squawk"] = true; f["emergency"] = true;
    filter["now"] = true;
    PSRAMDynamicJsonDocument doc(48 * 1024);
    DeserializationError de = deserializeJson(doc, (char*)dlBuf, len, DeserializationOption::Filter(filter));
    if (de) { snprintf(e, sizeof(e), "JSON %s", de.c_str()); setErr(e); return false; }

    double nowMsUtc = doc["now"] | 0.0;
    if (nowMsUtc > 1.6e12) { utcBase = (int64_t)(nowMsUtc / 1000.0); utcMs = tRecv; }

    int cnt = 0;
    for (JsonObject a : doc["ac"].as<JsonArray>()) {
      if (cnt >= fr::MAX_AC) break;
      if (a["lat"].isNull() || a["lon"].isNull()) continue;
      fr::Aircraft& o = stAc[cnt];
      JsonVariant alt = a["alt_baro"];
      if (alt.is<const char*>()) o.altFt = fr::ALT_GROUND;            // "ground"
      else if (alt.isNull())     o.altFt = fr::ALT_NONE;
      else                       o.altFt = alt.as<int32_t>();
      if (o.altFt == fr::ALT_GROUND && !showGround) continue;
      o.hex = parseHex(a["hex"] | "");
      copyTrim(o.cs, sizeof(o.cs), a["flight"] | "");
      if (!o.cs[0]) copyTrim(o.cs, sizeof(o.cs), a["r"] | "");
      if (!o.cs[0]) snprintf(o.cs, sizeof(o.cs), "%06X", (unsigned)o.hex);
      copyTrim(o.type, sizeof(o.type), a["t"] | "");
      o.lat = a["lat"].as<float>(); o.lon = a["lon"].as<float>();
      o.gs = a["gs"].isNull() ? -1.f : a["gs"].as<float>();
      o.track = !a["track"].isNull() ? a["track"].as<float>() : (!a["true_heading"].isNull() ? a["true_heading"].as<float>() : -1.f);
      float age = a["seen_pos"] | 0.f;
      if (age < 0) age = 0; if (age > 60) age = 60;
      o.t0Ms = tRecv - (uint32_t)(age * 1000.f);
      fr::classify(o, a["category"] | "", a["dbFlags"] | 0, a["squawk"] | "", a["emergency"] | "");
      cnt++;
    }
    if (demoUntil && (int32_t)(millis() - demoUntil) < 0) addDemo(cnt, lat, lon, km, tRecv);
    stCount = cnt; stMs = tRecv;
    lastErr[0] = 0;
    return true;
  }

  // Diagnose: Test-Flugzeuge rund um den Standort (Hubschrauber, Rettung, Polizei, Militaer, selten, Notfall)
  void addDemo(int& cnt, float lat, float lon, float km, uint32_t t) {
    struct D { const char* cs; const char* ty; float dx, dy; int32_t alt; float trk, gs; const char* cat; int db; const char* sq; };
    static const D demo[] = {
      {"HUMMEL2","EC45",-0.45f, 0.35f, 1500, 45, 90,"A7",0,"4426"}, {"CHX1","H145",0.45f,-0.40f,1000,200,110,"A7",0,"0020"},
      {"DEXYZ","R44",-0.15f,-0.10f,fr::ALT_GROUND,-1,0,"A7",0,""},   {"NATO01","E3TF",0.55f,0.10f,28000,270,350,"A5",1,"1000"},
      {"BAW9","B744",0.05f,0.55f,36000,120,480,"A5",0,"1000"},        {"EWG1","A320",-0.05f,-0.55f,8000,10,250,"A3",0,"7700"},
      {"DABCD","",0.30f,-0.05f,3000,90,10,"B2",0,""},
    };
    float dLat = km / 110.57f, dLon = km / (111.32f * cosf(lat * 0.0174533f));
    for (const D& d : demo) {
      if (cnt >= fr::MAX_AC) break;
      fr::Aircraft& o = stAc[cnt++];
      memset(&o, 0, sizeof o);
      o.hex = 0xFD0000 + (uint32_t)(&d - demo);
      snprintf(o.cs, sizeof o.cs, "%s", d.cs); snprintf(o.type, sizeof o.type, "%s", d.ty);
      o.lat = lat + d.dy * dLat; o.lon = lon + d.dx * dLon; o.altFt = d.alt; o.track = d.trk; o.gs = d.gs; o.t0Ms = t;
      fr::classify(o, d.cat, d.db, d.sq, "none");
    }
  }

  // ------------------------------------------------------------ Routen (Start/Ziel)
  // Rufzeichen einer Fluggesellschaft? (3 Buchstaben + Ziffer, z.B. DLH4AB) - nur dafuer gibt es Routen
  static bool airlineCallsign(const char* cs) {
    return strlen(cs) >= 4 && isupper(cs[0]) && isupper(cs[1]) && isupper(cs[2]) && isdigit(cs[3]);
  }
  // erster und letzter Flughafen aus "FRA-PMI" bzw. "EDDF-LEPA-EDDF"
  static bool endpoints(const char* codes, char* from, char* to, size_t cap) {
    if (!codes || !*codes) return false;
    const char* dash = strchr(codes, '-');
    const char* last = strrchr(codes, '-');
    if (!dash) return false;
    size_t l1 = dash - codes, l2 = strlen(last + 1);
    if (!l1 || !l2 || l1 >= cap || l2 >= cap) return false;
    memcpy(from, codes, l1); from[l1] = 0;
    memcpy(to, last + 1, l2); to[l2] = 0;
    return true;
  }
  // 0 = Route gespeichert, 1 = keine Route bekannt (gespeichert), -1 = Fehler (spaeter erneut)
  int fetchRoute(const char* cs) {
    char path[48];
    snprintf(path, sizeof(path), "/routes/%c%c/%s.json", cs[0], cs[1], cs);
    size_t len = 0;
    int code = httpsGet("vrs-standing-data.adsb.lol", path, len);
    if (code == 404) { routes->store(cs, nullptr, millis()); return 1; }
    if (code != 200) return -1;
    StaticJsonDocument<64> filter;
    filter["_airport_codes_iata"] = true; filter["airport_codes"] = true;
    StaticJsonDocument<384> doc;
    if (deserializeJson(doc, (char*)dlBuf, len, DeserializationOption::Filter(filter))) return -1;
    char a[8], b[8], r[12];
    // IATA-Codes (3 Buchstaben) bevorzugen, sonst ICAO
    if (!endpoints(doc["_airport_codes_iata"] | "", a, b, sizeof a) || strlen(a) != 3 || strlen(b) != 3 || strchr(a, '?') || strchr(b, '?'))
      if (!endpoints(doc["airport_codes"] | "", a, b, sizeof a)) { routes->store(cs, nullptr, millis()); return 1; }
    snprintf(r, sizeof r, "%s>%s", a, b);
    routes->store(cs, r, millis());
    return 0;
  }
  // je Abruf hoechstens ein paar neue Routen, die naechsten Flugzeuge zuerst
  void fetchRoutes(int cnt, float lat, float lon, float km) {
    if (!routes || !showRoute || cnt <= 0) return;
    char cs[fr::MAX_AC][9]; float d[fr::MAX_AC]; int ord[fr::MAX_AC], m = 0;
    float cl = cosf(lat * 0.0174533f);
    float kmPx = km / 32.f;                               // nur Flugzeuge im sichtbaren Kartenbereich
    for (int i = 0; i < cnt; i++) {
      if (!airlineCallsign(stAc[i].cs)) continue;
      float xKm = (stAc[i].lon - lon) * 111.32f * cl, yKm = (stAc[i].lat - lat) * 110.57f;
      if (fabsf(xKm) > km || yKm > (31.5f - fr::MAP_Y0) * kmPx || yKm < (31.5f - fr::MAP_Y1) * kmPx) continue;
      memcpy(cs[m], stAc[i].cs, 9);
      float dx = (stAc[i].lon - lon) * cl, dy = stAc[i].lat - lat;
      d[m] = dx * dx + dy * dy; ord[m] = m; m++;
    }
    for (int i = 1; i < m; i++) { int v = ord[i], j = i; while (j > 0 && d[ord[j - 1]] > d[v]) { ord[j] = ord[j - 1]; j--; } ord[j] = v; }
    int done = 0;
    for (int k = 0; k < m && done < 2; k++) {
      const char* c = cs[ord[k]];
      if (routes->known(c, millis())) continue;
      if (umLargestInternal() < 40 * 1024) break;        // RAM knapp: Routen spaeter nachladen
      done++;
      if (fetchRoute(c) < 0) break;                       // Netzwerkfehler: naechstes Mal weiter
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }

  bool fetchCycle() {
    if (!allocBufs()) { setErr(umHasPsram() ? "kein Speicher" : "kein PSRAM"); return false; }
    while (dataReady) vTaskDelay(pdMS_TO_TICKS(20));      // letzte Uebergabe erst abholen lassen
    float lat = latitude, lon = longitude, km = radiusKm;
    if (configDirty || (!baseOk && millis() - lastMapTry > 5UL * 60000UL)) {   // Karte nur bei neuem Ort/Radius
      configDirty = false;
      loadMap(lat, lon, km);
      vTaskDelay(pdMS_TO_TICKS(200));
    }
    bool ok = fetchFlights(lat, lon, km);
    if (ok) {
      stLat = lat; stLon = lon; stKm = km; dataReady = true;   // Karte + Flugzeuge immer gemeinsam
      fetchRoutes(stCount, lat, lon, km);                    // danach Start/Ziel nachladen (liest stAc nur)
    }
    return ok;
  }

  static void taskTramp(void* arg) { static_cast<FlightRadarUsermod*>(arg)->taskLoop(); }
  void taskLoop() {
    uint32_t lastTry = 0; bool ok = false;
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(250));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe (Task pausiert, Stack im PSRAM)
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = fr::S_NO_WIFI; continue; }
      uint32_t interval = ok ? (uint32_t)refreshSeconds * 1000UL : 20000UL;
      if (configDirty || forceFetch || lastTry == 0 || millis() - lastTry >= interval) {
        forceFetch = false;
        lastTry = millis();
        ok = fetchCycle();
        netStatus = ok ? fr::S_OK : fr::S_ERROR;
      }
    }
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<fr::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_PAGE_NEXT: rend->jump(1, millis(), UM_PAGE_HOLD_S); break;
      case UMC_PAGE_PREV: rend->jump(-1, millis(), UM_PAGE_HOLD_S); break;
      case UMC_REFRESH:   forceFetch = true; break;
      default: break;
    }
    // AI: end
    uint32_t now = millis();
    lastRenderMs = now;
    if (!taskStarted) {
      taskStarted = true;
      umStartTask(taskTramp, "frFetch", 12288, this);
    }
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (dataReady) {                                       // neue Daten aus dem Task uebernehmen
      int n = stCount;
      memcpy(rdBase, stBase, (size_t)fr::PX * 3);
      memcpy(rdAc, stAc, sizeof(fr::Aircraft) * n);
      rdMs = stMs;
      lastCount = n;
      lastSpecial = 0;
      for (int i = 0; i < n; i++) if (rdAc[i].special) lastSpecial++;
      rend->setData(rdBase, rdAc, n, stLat, stLon, stKm, now);
      dataReady = false;
    }
    rend->german   = german;
    rend->mirror = mirror;
    rend->aviation = aviationUnits;
    rend->cycleSec = cycleSeconds;
    rend->trailSec = (uint16_t)trailMinutes * 60;
    rend->routes   = showRoute ? routes : nullptr;
    rend->highlight = highlight;
    rend->liveUtc  = utcNow();
    rend->stale    = rdMs && (now - rdMs > 120000);        // seit 2 Minuten keine neuen Daten
    rend->status = netStatus;
    snprintf(rend->errText, sizeof(rend->errText), "%s", lastErr);
    rend->step(dt, now);

    const uint8_t* fb = rend->frame();
    if (snapReq && snap) { memcpy(snap, fb, (size_t)fr::PX * 3); snapReq = false; snapDone = true; }
    int w = SEGMENT.width();  if (w > fr::W) w = fr::W;
    int h = SEGMENT.height(); if (h > fr::H) h = fr::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &fb[(y * fr::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  static void mode_flightradar() { if (g_fr) g_fr->renderFrame(); }

 public:
  void setup() override {
    g_fr = this;
    strip.addEffect(255, &mode_flightradar, PSTR("Flugradar@;;;2"));
    umInitNetLock();
    // Diagnose: aktuelles Bild als rohe RGB-Daten (64x64x3); ?demo=1 blendet 2 Minuten lang Test-Flugzeuge ein
    server.on(F("/flugradar.rgb"), HTTP_GET, [](AsyncWebServerRequest* r) {
      FlightRadarUsermod* u = g_fr;
      if (!u || !u->rend) { r->send(404, F("text/plain"), F("Effekt noch nicht aktiv")); return; }
      if (r->hasParam(F("demo"))) {
        u->demoUntil = r->getParam(F("demo"))->value().toInt() ? (millis() + 120000UL) | 1 : 0;
        u->forceFetch = true;
        r->send(200, F("text/plain"), u->demoUntil ? F("Demo an (2 min)") : F("Demo aus"));
        return;
      }
      if (!u->snap) u->snap = (uint8_t*)heap_caps_malloc((size_t)fr::PX * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!u->snap) { r->send(500); return; }
      u->snapDone = false; u->snapReq = true;
      for (int i = 0; i < 40 && !u->snapDone; i++) delay(5);
      if (!u->snapDone) { u->snapReq = false; r->send(503, F("text/plain"), F("Effekt nicht sichtbar")); return; }
      r->send_P(200, F("application/octet-stream"), u->snap, (size_t)fr::PX * 3);
    });
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray fa = user.createNestedArray(F("Flugradar"));
    char b[80];
    if (lastCount >= 0) {
      snprintf(b, sizeof(b), "%d sichtbar / %d gesamt, %d besondere%s%s", rend ? rend->visibleCount : 0, lastCount, lastSpecial, lastErr[0] ? ", " : "", lastErr);
      fa.add(b);
    } else fa.add(lastErr[0] ? lastErr : (taskStarted ? "lade" : "inaktiv"));
    if (mapState[0]) { JsonArray ma = user.createNestedArray(F("Flugradar Karte")); ma.add(mapState); }
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]        = enabled;
    top[F("latitude")]       = latitude;
    top[F("longitude")]      = longitude;
    top[F("radiusKm")]       = radiusKm;
    top[F("refreshSeconds")] = refreshSeconds;
    top[F("cycleSeconds")]   = cycleSeconds;
    top[F("showGround")]     = showGround;
    top[F("aviationUnits")]  = aviationUnits;
    top[F("german")]         = german;
    top[F("mirror")] = mirror;
    top[F("trailMinutes")]   = trailMinutes;
    top[F("showRoute")]      = showRoute;
    top[F("highlight")]      = highlight;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    float la = latitude, lo = longitude; uint8_t rk = radiusKm;
    ok &= getJsonValue(top[F("enabled")],        enabled,        true);
    ok &= getJsonValue(top[F("latitude")],       latitude,       50.7753f);
    ok &= getJsonValue(top[F("longitude")],      longitude,      6.0839f);
    ok &= getJsonValue(top[F("radiusKm")],       radiusKm,       (uint8_t)50);
    ok &= getJsonValue(top[F("refreshSeconds")], refreshSeconds, (uint8_t)10);
    ok &= getJsonValue(top[F("cycleSeconds")],   cycleSeconds,   (uint8_t)4);
    ok &= getJsonValue(top[F("showGround")],     showGround,     false);
    ok &= getJsonValue(top[F("aviationUnits")],  aviationUnits,  false);
    ok &= getJsonValue(top[F("german")],         german,         true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    ok &= getJsonValue(top[F("trailMinutes")],   trailMinutes,   (uint8_t)3);
    ok &= getJsonValue(top[F("showRoute")],      showRoute,      true);
    ok &= getJsonValue(top[F("highlight")],      highlight,      true);
    radiusKm       = constrain(radiusKm, 10, 200);
    refreshSeconds = constrain(refreshSeconds, 5, 120);
    cycleSeconds   = constrain(cycleSeconds, 2, 20);
    trailMinutes   = constrain(trailMinutes, 0, 8);
    if (la != latitude || lo != longitude || rk != radiusKm) configDirty = true;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char FlightRadarUsermod::_name[] PROGMEM = "FlightRadar";

static FlightRadarUsermod flightRadarUsermod;
REGISTER_USERMOD(flightRadarUsermod);
