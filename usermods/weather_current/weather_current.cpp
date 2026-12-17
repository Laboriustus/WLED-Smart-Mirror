// ============================================================================
//  Usermod "Wetter aktuell" fuer WLED (HUB75, ESP32-S3)
//  - Wetterdaten: Open-Meteo (kostenlos, kein API-Key)
//  - Zeigt aktuelles Wetter + Prognose (+3h/+6h/+9h/+12h)
//  - Animierter Hintergrund (Sonne, Mond/Sterne, Wolken, Regen, Schnee,
//    Gewitter, Nebel)
//  - Wird als WLED-Effekt "Wetter aktuell" registriert (2D-Effekt)
//  - 7-Tage-Vorhersage und Regenradar sind eigene Usermods: weather_week, weather_radar
//  Quellen: Wetterdaten Open-Meteo.com; Messwerte (c) Deutscher Wetterdienst via Bright Sky
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#include "um_fetch.h"                           // eigener Block-Abruf statt HTTPClient (HTTPClient stuerzte ab)
// TLS-Backend (in dieser Reihenfolge): Arduino-Client -> eigener mbedTLS-Client -> nur HTTP
// mbedTLS und lwIP sind in jedem ESP32-Build enthalten, auch wenn die Arduino-TLS-Bibliotheken fehlen.
// Notausgang bei Linker-Fehlern: "-D WX_NO_TLS" in den build_flags (oder "#define WX_NO_TLS" vor diesem Block)
#if defined(WX_NO_TLS)
  #define WX_TLS_NAME "aus (WX_NO_TLS)"
#elif __has_include(<NetworkClientSecure.h>)
  #include <NetworkClientSecure.h>              // Arduino-ESP32 3.x
  typedef NetworkClientSecure WxSecureClient;
  #define WX_TLS_ARDUINO 1
  #define WX_TLS_NAME "Arduino"
#elif __has_include(<WiFiClientSecure.h>)
  #include <WiFiClientSecure.h>                 // Arduino-ESP32 2.x
  typedef WiFiClientSecure WxSecureClient;
  #define WX_TLS_ARDUINO 1
  #define WX_TLS_NAME "Arduino"
#elif __has_include(<mbedtls/ssl.h>) && __has_include(<lwip/sockets.h>)
  #include <mbedtls/ssl.h>
  #include <mbedtls/entropy.h>
  #include <mbedtls/ctr_drbg.h>
  #include <lwip/sockets.h>
  #include <lwip/netdb.h>
  #include <errno.h>
  // Das Framework kann ohne TLS gebaut sein (mbedtls_ssl_* fehlen dann). Schwache Symbole verhindern den
  // Linker-Fehler; zur Laufzeit wird geprueft, ob TLS wirklich vorhanden ist.
  #pragma weak mbedtls_ssl_init
  #pragma weak mbedtls_ssl_config_init
  #pragma weak mbedtls_ssl_config_defaults
  #pragma weak mbedtls_ssl_conf_authmode
  #pragma weak mbedtls_ssl_conf_rng
  #pragma weak mbedtls_ssl_setup
  #pragma weak mbedtls_ssl_set_hostname
  #pragma weak mbedtls_ssl_set_bio
  #pragma weak mbedtls_ssl_handshake
  #pragma weak mbedtls_ssl_write
  #pragma weak mbedtls_ssl_read
  #pragma weak mbedtls_ssl_free
  #pragma weak mbedtls_ssl_config_free
  #define WX_TLS_MBED 1
  #define WX_TLS_NAME "mbedTLS"
#else
  #define WX_TLS_NAME "keins (nur HTTP)"
#endif
#if defined(WX_TLS_ARDUINO) || defined(WX_TLS_MBED)
  #define WX_TLS_OK true
#else
  #define WX_TLS_OK false
#endif
#include <esp_heap_caps.h>
#include "wx_http.h"
#include "wx_render.h"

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

class WeatherCurrentUsermod;
static WeatherCurrentUsermod* g_wx = nullptr;

class WeatherCurrentUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods) ---
  bool     enabled       = true;
  float    latitude      = 50.7753f;   // Standard: Aachen
  float    longitude     = 6.0839f;
  uint16_t updateMinutes = 15;
  bool     fahrenheit    = false;
  bool     german        = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)
  String   weatherModel  = "auto";     // "auto", "best_match" oder Open-Meteo-Modellname (z.B. icon_seamless)
  bool     useObservation = true;      // Bewoelkung/Temperatur von DWD-Messstation (nur Deutschland)

  // --- Laufzeit ---
  wx::Renderer*    rend = nullptr;           // liegt im PSRAM (wird beim ersten Rendern angelegt)
  volatile bool    taskStarted = false;
  volatile uint32_t lastRenderMs = 0;           // Effekt zuletzt gezeichnet (Task laeuft nur, solange er angezeigt wird)
  uint32_t         lastAttempt = 0;             // ausserhalb des Tasks, damit ein Neustart nicht sofort neu abruft
  bool             lastOk = false;
  wx::Data         pending;
  volatile bool    newData      = false;
  volatile bool    forceRefresh = true;
  volatile uint8_t netStatus    = wx::S_LOADING;
  SemaphoreHandle_t mtx         = nullptr;
  uint32_t         lastMs       = 0;
  int16_t          infoTemp     = 0;
  bool             infoValid    = false;
  char             lastErr[32]  = "";
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  uint8_t *dlBuf = nullptr;
  size_t   dlLen = 0;
  bool             tlsMissing = false;     // mbedTLS-SSL ist im Framework nicht enthalten
  uint32_t         memFreeKb = 0;          // freier interner RAM bei der letzten Ablehnung (fuer die Info-Seite)
  char             modelUsed[40] = "";
  char             obsState[24] = "";
  static constexpr size_t DL_CAP = 96 * 1024;

  static uint8_t* palloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p && n <= 4096) p = malloc(n);               // grosse Puffer NIE aus dem knappen internen Heap
    return (uint8_t*)p;
  }

  // Schreibt HTTP-Antworten (auch chunked) direkt in einen Puffer
  class MemStream : public Stream {
   public:
    uint8_t* buf; size_t cap, len = 0; bool overflow = false;
    MemStream(uint8_t* b, size_t c) : buf(b), cap(c) {}
    size_t write(uint8_t b) override { if (len < cap) { buf[len++] = b; return 1; } overflow = true; return 1; }
    size_t write(const uint8_t* d, size_t n) override {
      size_t c = n; if (len + n > cap) { c = cap - len; overflow = true; }
      memcpy(buf + len, d, c); len += c; return n;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
  };

  // ------------------------------------------------------------ Netzwerk-Task
  static void taskTramp(void* arg) { static_cast<WeatherCurrentUsermod*>(arg)->taskLoop(); }

  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe (Task pausiert, Stack im PSRAM)
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = wx::S_NO_WIFI; continue; }
      uint32_t now = millis();
      uint32_t interval = lastOk ? (uint32_t)updateMinutes * 60000UL : 30000UL;
      if (forceRefresh || lastAttempt == 0 || now - lastAttempt >= interval) {
        forceRefresh = false;
        lastAttempt = now;
        lastOk = fetchWeather();
        if (!lastOk && !infoValid) netStatus = wx::S_ERROR;
      }
    }
  }

  // Wettermodell je Standort (Open-Meteo "models"). Leer = best_match (Open-Meteo waehlt selbst).
  static const char* pickModel(float lat, float lon) {
    if (lat >= 46 && lat <= 56 && lon >= 3 && lon <= 20)    return "icon_seamless";        // DWD ICON-D2/EU: Mitteleuropa
    if (lat >= 41 && lat <= 51.5f && lon >= -5.5f && lon <= 8) return "meteofrance_seamless"; // AROME: Frankreich
    if (lat >= 49.5f && lat <= 61 && lon >= -11 && lon <= 2) return "ukmo_seamless";         // UK Met Office
    if (lat >= 56 && lat <= 72 && lon >= 4 && lon <= 32)    return "metno_seamless";         // MET Norway: Nordeuropa
    if (lat >= 35 && lat <= 72 && lon >= -25 && lon <= 45)  return "icon_seamless";          // restliches Europa: ICON-EU
    if (lat >= 24 && lat <= 72 && lon >= -170 && lon <= -50) return "gfs_seamless";          // Nordamerika (HRRR/GFS)
    if (lat >= 24 && lat <= 46 && lon >= 122 && lon <= 146) return "jma_seamless";           // Japan
    if (lat >= -45 && lat <= -10 && lon >= 112 && lon <= 155) return "bom_access_global";    // Australien
    return "";
  }

  bool fetchWeather() {
    UmNetGuard netGuard;
    Serial.printf("[Wetter] Heap intern: %u KB frei, groesster Block %u KB\n", (unsigned)(umFreeInternal() / 1024), (unsigned)(umLargestInternal() / 1024));
    if (!umMemOk(false)) { setErr("wenig Speicher"); return false; }
    String cfg = weatherModel; cfg.trim();
    const char* mdl = (cfg.length() == 0 || cfg == "auto") ? pickModel(latitude, longitude)
                    : (cfg == "best_match" ? "" : cfg.c_str());
    if (!allocDl()) { setErr("kein Speicher"); return false; }
    char path[620];
    size_t len = 0; int code = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
      char mp[64] = "";
      if (attempt == 0 && mdl[0]) snprintf(mp, sizeof(mp), "&models=%s", mdl);
      snprintf(path, sizeof(path),
        "/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,weather_code,cloud_cover,is_day"
        "&hourly=temperature_2m,weather_code,cloud_cover,precipitation_probability,is_day"
        "&daily=temperature_2m_max,temperature_2m_min"
        "&forecast_hours=13&forecast_days=2&timezone=auto%s%s",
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
      Serial.printf("[Wetter] Abruf fehlgeschlagen: %s\n", lastErr);
      return false;
    }

    DynamicJsonDocument doc(8192);                         // const char* -> ArduinoJson kopiert die Texte (dlBuf wird danach wiederverwendet)
    if (deserializeJson(doc, (const char*)dlBuf, len)) { setErr("JSON"); return false; }

    wx::Data d;
    JsonObject cur = doc["current"];
    if (cur.isNull()) { setErr("Daten fehlen"); return false; }
    d.temp = (int16_t)lroundf(cur["temperature_2m"] | 0.0f);
    d.code = cur["weather_code"] | 0;
    d.cloud = cur["cloud_cover"] | 255;
    d.day  = (cur["is_day"] | 1) == 1;
    d.tmax = (int16_t)lroundf(doc["daily"]["temperature_2m_max"][0] | 0.0f);
    d.tmin = (int16_t)lroundf(doc["daily"]["temperature_2m_min"][0] | 0.0f);

    JsonObject h = doc["hourly"];
    JsonArray ht = h["time"];
    for (int i = 0; i < 4; i++) {
      int idx = (i + 1) * 3;                    // +3h, +6h, +9h, +12h
      if (idx >= (int)ht.size()) break;
      d.fc[i].temp = (int16_t)lroundf(h["temperature_2m"][idx] | 0.0f);
      d.fc[i].code = h["weather_code"][idx] | 0;
      d.fc[i].cloud = h["cloud_cover"][idx] | 255;
      d.fc[i].pop  = h["precipitation_probability"][idx] | 0;
      d.fc[i].day  = (h["is_day"][idx] | 1) == 1;
      const char* ts = ht[idx] | "";            // "2026-12-03T15:00"
      d.fc[i].hour = strlen(ts) >= 13 ? (uint8_t)atoi(ts + 11) : 0;
    }
    if (useObservation) applyObservation(d);
    else snprintf(obsState, sizeof(obsState), "aus");
    d.valid = true;

    xSemaphoreTake(mtx, portMAX_DELAY);
    pending = d; newData = true;
    xSemaphoreGive(mtx);
    netStatus = wx::S_OK;
    lastErr[0] = 0;
    return true;
  }

  bool allocDl() { if (!dlBuf) dlBuf = palloc(DL_CAP); return dlBuf != nullptr; }


  // --- einzelne Abrufvarianten: liefern HTTP-Code, <0 = Verbindungsfehler
  int getPlain(const char* url, MemStream& ms) {
    char host[96]; const char* path; bool tls;
    if (!umf::splitUrl(url, host, sizeof(host), &path, &tls)) return -100;
    WiFiClient client;
    size_t len = 0;
    int code = umf::get(client, host, 80, path, ms.buf, ms.cap, len);
    ms.len = len;
    return code;
  }

#if defined(WX_TLS_ARDUINO)
  int getTls(const char* url, MemStream& ms) {
    char host[96]; const char* path; bool tls;
    if (!umf::splitUrl(url, host, sizeof(host), &path, &tls)) return -100;
    WxSecureClient client;
    client.setInsecure();
    client.setHandshakeTimeout(12);
    size_t len = 0;
    int code = umf::get(client, host, 443, path, ms.buf, ms.cap, len);
    ms.len = len;
    return code;
  }
#elif defined(WX_TLS_MBED)
  // Eigener, schlanker HTTPS-Client: lwIP-Socket + mbedTLS (ohne Zertifikatspruefung, wie setInsecure()).
  // Liest die komplette Antwort bis Verbindungsende ("Connection: close") und wertet sie mit wx_http.h aus.
  static int mbSend(void* ctx, const unsigned char* buf, size_t len) {
    int r = lwip_send(*(int*)ctx, buf, len, 0);
    return r < 0 ? -1 : r;
  }
  static int mbRecv(void* ctx, unsigned char* buf, size_t len) {
    int r = lwip_recv(*(int*)ctx, buf, len, 0);
    if (r < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? MBEDTLS_ERR_SSL_TIMEOUT : -1;
    if (r == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
    return r;
  }
  int getTls(const char* url, MemStream& ms) {
    if ((void*)mbedtls_ssl_handshake == nullptr || (void*)mbedtls_ssl_init == nullptr ||
        (void*)mbedtls_ssl_read == nullptr || (void*)mbedtls_ssl_setup == nullptr) {
      tlsMissing = true;                                      // Framework ohne TLS gebaut
      return -300;
    }
    const char* p = url + 8;                                  // hinter "https://"
    const char* slash = strchr(p, '/');
    char host[96];
    size_t hl = slash ? (size_t)(slash - p) : strlen(p);
    if (hl == 0 || hl >= sizeof(host)) return -100;
    memcpy(host, p, hl); host[hl] = 0;
    const char* path = slash ? slash : "/";

    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (lwip_getaddrinfo(host, "443", &hints, &res) != 0 || !res) return -2;      // DNS
    int fd = lwip_socket(res->ai_family, SOCK_STREAM, 0);
    if (fd < 0) { lwip_freeaddrinfo(res); return -3; }
    struct timeval tv; tv.tv_sec = 15; tv.tv_usec = 0;
    lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (lwip_connect(fd, res->ai_addr, res->ai_addrlen) != 0) { lwip_close(fd); lwip_freeaddrinfo(res); return -4; }
    lwip_freeaddrinfo(res);

    mbedtls_ssl_context ssl; mbedtls_ssl_config conf; mbedtls_entropy_context ent; mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf); mbedtls_entropy_init(&ent); mbedtls_ctr_drbg_init(&drbg);

    int code = -5;
    bool ok = true;
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)"wxw", 3) != 0) { code = -10; ok = false; }
    if (ok && mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) { code = -11; ok = false; }
    if (ok) {
      mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
      mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
      if (mbedtls_ssl_setup(&ssl, &conf) != 0) { code = -12; ok = false; }
    }
    if (ok) {
      mbedtls_ssl_set_hostname(&ssl, host);                    // SNI
      mbedtls_ssl_set_bio(&ssl, &fd, mbSend, mbRecv, nullptr);
      int r;
      while ((r = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) { code = -20; ok = false; break; }
      }
    }
    if (ok) {
      char req[760];
      int rl = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: WLED-WeatherCurrent\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, host);
      if (rl <= 0 || rl >= (int)sizeof(req)) { code = -23; ok = false; }
      int off = 0;
      while (ok && off < rl) {
        int w = mbedtls_ssl_write(&ssl, (const unsigned char*)req + off, rl - off);
        if (w > 0) off += w;
        else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { code = -21; ok = false; }
      }
    }
    if (ok) {
      size_t n = 0;
      for (;;) {
        if (n >= ms.cap) { ms.overflow = true; break; }
        int rr = mbedtls_ssl_read(&ssl, ms.buf + n, ms.cap - n);
        if (rr > 0) { n += rr; continue; }
        if (rr == MBEDTLS_ERR_SSL_WANT_READ || rr == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        break;                                                  // Ende (EOF/close_notify) oder Fehler/Timeout
      }
      size_t bl = 0;
      int st = wx::http::parseResponse(ms.buf, n, &bl);
      if (st < 0) code = -22; else { ms.len = bl; code = st; }
    }
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&ent);
    lwip_close(fd);
    return code;
  }
#else
  int getTls(const char*, MemStream&) { return -200; }
#endif

  // HTTP(S)-Abruf nach "ms". hostPath ohne Schema ("host/pfad?..."). Gibt HTTP-Code zurueck (<0 = Verbindungsfehler).
  // Mit TLS wird IMMER https benutzt (DWD, BKG und Bright Sky verlangen es) und bei einem Verbindungsfehler einmal
  // wiederholt. Es wird NICHT dauerhaft auf http umgeschaltet: Klartext-Anfragen werden von diesen Servern nur auf
  // https umgeleitet (301/302) und wuerden die eigentliche Fehlerursache verdecken. Ohne TLS wird http benutzt.
  int httpFetch(const char* hostPath, MemStream& ms) {
    UmNetGuard netGuard;
    char url[560];
    int code = -1;
    if (WX_TLS_OK && !tlsMissing) {
      snprintf(url, sizeof(url), "https://%s", hostPath);
      for (int attempt = 0; attempt < 2; attempt++) {
        if (!umMemOk(true)) {
          memFreeKb = (uint32_t)(umFreeInternal() / 1024);
          Serial.printf("[Netz] zu wenig Heap fuer TLS (%u KB frei, Block %u KB)\n", (unsigned)memFreeKb, (unsigned)(umLargestInternal() / 1024));
          return -301;
        }
        ms.len = 0; ms.overflow = false;
        code = getTls(url, ms);
        if (code == 200) {
          return 200;
        }
        if (code == -300) { tlsMissing = true; break; }   // TLS im Framework nicht vorhanden
        Serial.printf("[Netz] https -> %d (Versuch %d, Heap frei %u KB)\n", code, attempt + 1, (unsigned)(umFreeInternal() / 1024));
        if (code > 0) return code;                       // Server hat geantwortet (z.B. 404): Wiederholen sinnlos
        vTaskDelay(pdMS_TO_TICKS(500));
      }
      if (!tlsMissing) return code;                      // echter TLS-Fehler wird gemeldet (nicht eine 301/302)
    }
    if (!umMemOk(false)) { memFreeKb = (uint32_t)(umFreeInternal() / 1024); return -301; }
    snprintf(url, sizeof(url), "http://%s", hostPath);
    ms.len = 0; ms.overflow = false;
    code = getPlain(url, ms);
    if (code == 200) {
    }
    return code;
  }

  // Laedt ein PNG nach dlBuf und dekodiert es nach rgbaBuf (128x128 RGBA)



  // Messwerte der naechsten DWD-Station (Bright Sky): echte Bewoelkung/Temperatur/Nebel/Niederschlag "jetzt".
  // Modelle liegen bei Hochnebel/Stratus im Winter oft daneben - die Messung korrigiert das.
  void applyObservation(wx::Data& d) {
    if (latitude < 46 || latitude > 56 || longitude < 3 || longitude > 20) { snprintf(obsState, sizeof(obsState), "n/a"); return; }
    if (!allocDl()) { snprintf(obsState, sizeof(obsState), "Speicher"); return; }
    char hp[140];
    snprintf(hp, sizeof(hp), "api.brightsky.dev/current_weather?lat=%.4f&lon=%.4f", latitude, longitude);
    MemStream ms(dlBuf, DL_CAP);
    int code = httpFetch(hp, ms);
    if (code == -301) { snprintf(obsState, sizeof(obsState), "nur %uKB frei", (unsigned)memFreeKb); return; }
    if (code != 200) { snprintf(obsState, sizeof(obsState), "HTTP %d", code); Serial.printf("[Messung] %s\n", obsState); return; }
    DynamicJsonDocument od(3072);
    if (deserializeJson(od, (const char*)dlBuf, ms.len)) { snprintf(obsState, sizeof(obsState), "JSON"); return; }
    JsonObject w = od["weather"];
    if (w.isNull()) { snprintf(obsState, sizeof(obsState), "leer"); return; }
    bool used = false;
    if (!w["cloud_cover"].isNull()) {
      int cc = (int)lroundf(w["cloud_cover"].as<float>());
      if (cc >= 0 && cc <= 100) { d.cloud = (uint8_t)cc; used = true; }
    }
    if (!w["temperature"].isNull()) {
      float t = w["temperature"].as<float>();
      if (fahrenheit) t = t * 1.8f + 32.f;
      d.temp = (int16_t)lroundf(t); used = true;
    }
    const char* cond = w["condition"] | "";
    bool noPrecip = d.code <= 3 || d.code == 45 || d.code == 48;
    if (!strcmp(cond, "fog")) { d.code = 45; used = true; }
    else if (noPrecip && !strcmp(cond, "rain")) { d.code = 63; used = true; }
    else if (noPrecip && !strcmp(cond, "sleet")) { d.code = 66; used = true; }
    else if (noPrecip && !strcmp(cond, "snow")) { d.code = 73; used = true; }
    else if (!strcmp(cond, "thunderstorm")) { d.code = 95; used = true; }
    else if (noPrecip && !strcmp(cond, "hail")) { d.code = 96; used = true; }
    snprintf(obsState, sizeof(obsState), used ? "OK (DWD)" : "keine Werte");
  }

  void setErr(const char* e) {
    snprintf(lastErr, sizeof(lastErr), "%s", e);
    Serial.printf("[Wetter] Fehler: %s\n", e);
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<wx::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_REFRESH:   forceRefresh = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {                            // Netzwerk-Task erst starten, wenn der Effekt wirklich benutzt wird
      taskStarted = true;
      umStartTask(taskTramp, "wxFetch", 16384, this);
    }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (newData && xSemaphoreTake(mtx, 0) == pdTRUE) {
      rend->setData(pending);
      infoTemp = pending.temp; infoValid = true;
      newData = false;
      xSemaphoreGive(mtx);
    }
    rend->german     = german;
    rend->mirror = mirror;
    rend->fahrenheit = fahrenheit;
    if (!infoValid) rend->status = netStatus;
    rend->step(dt);

    const uint8_t* f = rend->frame();
    int w = SEGMENT.width();  if (w > wx::W) w = wx::W;
    int h = SEGMENT.height(); if (h > wx::H) h = wx::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * wx::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  // Neuere WLED-Versionen: Effektfunktionen geben void zurueck
  static void mode_weather() {
    if (g_wx) g_wx->renderFrame();
  }

 public:
  void setup() override {
    mtx  = xSemaphoreCreateMutex();
    g_wx = this;
    strip.addEffect(255, &mode_weather, PSTR("Wetter aktuell@;;;2"));
    umInitNetLock();
    Serial.printf("[Wetter] PSRAM: %s, Heap intern frei: %u KB\n", umHasPsram() ? "ja" : "NEIN", (unsigned)(umFreeInternal() / 1024));
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Wetter"));
    { JsonArray ha = user.createNestedArray(F("Heap intern")); char hb[40]; snprintf(hb, sizeof(hb), "%u KB frei, Block %u KB", (unsigned)(umFreeInternal() / 1024), (unsigned)(umLargestInternal() / 1024)); ha.add(hb); }
    if (infoValid) { arr.add(infoTemp); arr.add(fahrenheit ? F("°F") : F("°C")); }
    else arr.add(lastErr[0] ? lastErr : "lade");
    { JsonArray ta = user.createNestedArray(F("TLS")); ta.add(tlsMissing ? "fehlt im Framework" : WX_TLS_NAME); }
    if (modelUsed[0]) { JsonArray ma = user.createNestedArray(F("Wettermodell")); ma.add(modelUsed); }
    if (obsState[0]) { JsonArray oa = user.createNestedArray(F("Messstation")); oa.add(obsState); }
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]        = enabled;
    top[F("latitude")]       = latitude;
    top[F("longitude")]      = longitude;
    top[F("updateMinutes")]  = updateMinutes;
    top[F("fahrenheit")]     = fahrenheit;
    top[F("german")]         = german;
    top[F("mirror")] = mirror;
    top[F("weatherModel")]   = weatherModel;
    top[F("useObservation")] = useObservation;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    float la = latitude, lo = longitude; String oldModel = weatherModel;
    ok &= getJsonValue(top[F("enabled")],       enabled,       true);
    ok &= getJsonValue(top[F("latitude")],      latitude,      50.7753f);
    ok &= getJsonValue(top[F("longitude")],     longitude,     6.0839f);
    ok &= getJsonValue(top[F("updateMinutes")], updateMinutes, (uint16_t)15);
    ok &= getJsonValue(top[F("fahrenheit")],    fahrenheit,    false);
    ok &= getJsonValue(top[F("german")],        german,        true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    ok &= getJsonValue(top[F("weatherModel")],  weatherModel,  String("auto"));
    ok &= getJsonValue(top[F("useObservation")], useObservation, true);
    bool mdlChanged = (oldModel != weatherModel);
    if (updateMinutes < 5) updateMinutes = 5;   // API schonen
    if (la != latitude || lo != longitude || mdlChanged) forceRefresh = true;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char WeatherCurrentUsermod::_name[] PROGMEM = "WeatherCurrent";

static WeatherCurrentUsermod weatherCurrentUsermod;
REGISTER_USERMOD(weatherCurrentUsermod);
