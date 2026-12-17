// ============================================================================
//  Usermod "Kalender" fuer WLED (HUB75 64x64, ESP32-S3)
//  - bis zu 3 Kalender per ICS-Link: iCloud ("Oeffentlicher Kalender", webcal://...) oder
//    Google ("Privatadresse im iCal-Format", .../basic.ics), auch Outlook/Nextcloud o. ae.
//  - zeigt die Termine von heute (und optional der naechsten Tage) mit Uhrzeit, Farbe je Kalender,
//    laufender Termin mit Fortschrittsbalken, Countdown vor dem naechsten Termin
//  - Eigener WLED-Effekt "Kalender"
//
//  Die ICS-Datei wird im Durchlauf ausgewertet (cal_ics.h), nie komplett gespeichert -> auch grosse
//  Google-Kalender gehen. Abrufe laufen nur, solange der Effekt angezeigt wird.
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#if defined(WX_NO_TLS)
  #define CAL_TLS 0
#elif __has_include(<NetworkClientSecure.h>)
  #include <NetworkClientSecure.h>              // Arduino-ESP32 3.x
  typedef NetworkClientSecure CalSecureClient;
  #define CAL_TLS 1
#elif __has_include(<WiFiClientSecure.h>)
  #include <WiFiClientSecure.h>                 // Arduino-ESP32 2.x
  typedef WiFiClientSecure CalSecureClient;
  #define CAL_TLS 1
#else
  #define CAL_TLS 0
#endif
#include "um_fetch.h"
#include "cal_render.h"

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

namespace cal {

constexpr int URLCAP = 400;

// Einstellungen, wie der Netzwerk-Task sie sieht (Kopie unter Mutex)
struct Cfg {
  char    url[MAXCAL][URLCAP];
  uint8_t days = 2;
};

struct Shared {                       // grosse Puffer im PSRAM
  Parser parser;
  Ev     cur[MAXE];                    // zuletzt erfolgreich geladene Termine (fuer Fehlerfaelle)
  int    nCur = 0;
  Ev     pending[MAXE];               // fertig fuer den Renderer
  int    nPending = 0;
  uint8_t rb[2048];                   // Empfangspuffer
  char    hb[4096];                   // HTTP-Kopf
};

// Chunked-Transfer entpacken und an den Parser geben
struct Dechunk {
  uint8_t st = 0; size_t left = 0; bool done = false;
  void feed(const uint8_t* p, size_t n, Parser& P) {
    size_t i = 0;
    while (i < n && !done) {
      uint8_t c = p[i];
      switch (st) {
        case 0: {                                           // Groesse (hex)
          int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
          if (v >= 0) left = left * 16 + v;
          else if (c == '\n') { if (left == 0) done = true; else st = 2; }
          else if (c != '\r') st = 1;                       // Erweiterung bis Zeilenende
          i++; break;
        }
        case 1: if (c == '\n') { if (left == 0) done = true; else st = 2; } i++; break;
        case 2: { size_t k = left < n - i ? left : n - i; P.feed(p + i, k); i += k; left -= k; if (!left) st = 3; break; }
        default: if (c == '\n') { st = 0; left = 0; } i++; break;
      }
    }
  }
};

// Link vereinheitlichen: webcal:// -> https://, Google-Einbettungslink / Kalender-ID -> ICS-Adresse
static void normUrl(const char* in, char* out, size_t cap) {
  while (*in == ' ') in++;
  char tmp[URLCAP]; snprintf(tmp, sizeof tmp, "%s", in);
  size_t l = strlen(tmp); while (l && (tmp[l - 1] == ' ' || tmp[l - 1] == '\r' || tmp[l - 1] == '\n')) tmp[--l] = 0;
  auto googleIcs = [&](const char* id, size_t n) {
    size_t k = snprintf(out, cap, "https://calendar.google.com/calendar/ical/");
    for (size_t i = 0; i < n && k + 4 < cap; i++) {
      char c = id[i];
      if (c == '@') { memcpy(out + k, "%40", 3); k += 3; }
      else if (c == '#') { memcpy(out + k, "%23", 3); k += 3; }
      else out[k++] = c;
    }
    out[k] = 0;
    strncat(out, "/public/basic.ics", cap - strlen(out) - 1);
  };
  if (!strncasecmp(tmp, "webcal://", 9))  { snprintf(out, cap, "https://%s", tmp + 9); return; }
  if (!strncasecmp(tmp, "webcals://", 10)) { snprintf(out, cap, "https://%s", tmp + 10); return; }
  const char* src = strstr(tmp, "src=");
  if (strstr(tmp, "calendar.google.com") && strstr(tmp, "/embed") && src) {
    src += 4; size_t n = strcspn(src, "&"); googleIcs(src, n); return;
  }
  if (!strstr(tmp, "://") && strchr(tmp, '@') && !strchr(tmp, '/')) { googleIcs(tmp, strlen(tmp)); return; }
  snprintf(out, cap, "%s", tmp);
}

}  // namespace cal

class CalendarUsermod;
static CalendarUsermod* g_cal = nullptr;

class CalendarUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > Calendar) ---
  bool     enabled       = true;
  String   url[cal::MAXCAL];
  String   color[cal::MAXCAL] = {"3C8CFF", "FF9F0A", "BF5AF2"};
  uint8_t  days          = 2;
  uint8_t  updateMinutes = 15;
  uint8_t  remindMinutes = 15;
  bool     hidePast      = false;
  uint8_t  pageSeconds   = 10;
  bool     german        = true;
  bool     mirror        = true;

  // --- Laufzeit ---
  cal::Renderer*    rend = nullptr;
  cal::Shared*      sh   = nullptr;
  cal::Cfg*         cfg  = nullptr;
  volatile uint32_t cfgGen = 1;
  volatile bool     taskStarted = false;
  volatile uint32_t lastRenderMs = 0;
  uint32_t          lastAttempt = 0;
  int64_t           fetchedDay = -1;
  bool              lastOk = false;
  volatile bool     newData = false;
  volatile bool     forceRefresh = true;
  volatile uint8_t  netStatus = cal::S_LOADING;
  SemaphoreHandle_t mtx = nullptr;
  uint32_t          lastMs = 0;
  char              lastErr[24] = "";
  char              info[cal::MAXCAL][48];
  uint8_t*          snap = nullptr;
  volatile bool     snapReq = false, snapDone = false;
  volatile int64_t  testUtc = 0;              // Diagnose: Uhrzeit vorgeben (0 = echte Zeit)
  volatile uint32_t lastTestMs = 0;
  volatile uint8_t  fileReq = 0;              // file:-Link: 1 = laden, 2 = geladen, 3 = Fehler
  char              filePath[64] = "";
  uint8_t*          fileBuf = nullptr;
  size_t            fileLen = 0;           // Diagnose: Abrufe auch ohne sichtbaren Effekt erlauben
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  int64_t utcNow() const {
    if (testUtc) return testUtc;
    return toki.getTimeSource() > TOKI_TS_BAD ? (int64_t)toki.second() : 0;
  }
  void setErr(const char* e) { snprintf(lastErr, sizeof(lastErr), "%s", e); Serial.printf("[Kalender] %s\n", e); }

  // ------------------------------------------------------------ Netzwerk-Task
  static void taskTramp(void* arg) { static_cast<CalendarUsermod*>(arg)->taskLoop(); }
  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000 && millis() - lastTestMs > 120000) continue;   // Effekt nicht sichtbar: keine Abrufe
      if (!enabled) continue;
      bool any = false;
      xSemaphoreTake(mtx, portMAX_DELAY);
      for (int i = 0; i < cal::MAXCAL; i++) if (cfg->url[i][0]) any = true;
      xSemaphoreGive(mtx);
      if (!any) { netStatus = cal::S_NO_URL; continue; }
      if (!WLED_CONNECTED) { netStatus = cal::S_NO_WIFI; continue; }
      int64_t utc = utcNow();
      if (!utc) continue;                                     // ohne Uhrzeit kein Zeitfenster
      int64_t day = cal::floorDiv(cal::germanLocal(utc), 86400);
      uint32_t now = millis();
      uint32_t interval = lastOk ? (uint32_t)updateMinutes * 60000UL : 60000UL;
      if (forceRefresh || lastAttempt == 0 || now - lastAttempt >= interval || day != fetchedDay) {
        forceRefresh = false;
        lastAttempt = now;
        lastOk = fetchAll(utc);
        if (lastOk) fetchedDay = day;
      }
    }
  }

  // Einen HTTP(S)-Abruf durchfuehren, Body direkt in den Parser. Rueckgabe: Status oder <0
  int doGet(Client& c, const char* host, uint16_t port, const char* path, char* loc, size_t locCap) {
    loc[0] = 0;
    if (!c.connect(host, port)) return -2;
    char req[cal::URLCAP + 256];
    int rl = snprintf(req, sizeof req,
      "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: WLED-Kalender/1.0\r\nAccept: text/calendar, */*\r\n"
      "Accept-Encoding: identity\r\nConnection: close\r\n\r\n", path, host);
    if (rl <= 0 || rl >= (int)sizeof req) { c.stop(); return -3; }
    if (c.write((const uint8_t*)req, rl) != (size_t)rl) { c.stop(); return -4; }

    cal::Parser& P = sh->parser;
    cal::Dechunk dc;
    size_t hn = 0; bool hdr = false, chunked = false, done = false;
    long need = -1, got = 0; int code = -6;
    uint32_t t0 = millis(), last = millis();
    auto body = [&](const uint8_t* p, size_t n) {
      if (!n || done) return;
      if (chunked) { dc.feed(p, n, P); done = dc.done; }
      else { P.feed(p, n); got += n; if (need >= 0 && got >= need) done = true; }
    };
    while (!done && millis() - last < 15000 && millis() - t0 < 120000) {
      int a = c.available();
      if (a <= 0) { if (!c.connected()) break; vTaskDelay(pdMS_TO_TICKS(10)); continue; }
      int r = c.read(sh->rb, (size_t)a < sizeof sh->rb ? (size_t)a : sizeof sh->rb);
      if (r <= 0) { vTaskDelay(1); continue; }
      last = millis();
      if (!hdr) {
        size_t room = sizeof sh->hb - 1 - hn, k = (size_t)r < room ? (size_t)r : room;
        memcpy(sh->hb + hn, sh->rb, k); hn += k; sh->hb[hn] = 0;
        char* e = strstr(sh->hb, "\r\n\r\n");
        if (!e) { if (hn >= sizeof sh->hb - 1) { c.stop(); return -7; } vTaskDelay(1); continue; }
        hdr = true;
        size_t hl = (size_t)(e + 4 - sh->hb);
        const char* sp = strchr(sh->hb, ' ');
        code = sp ? atoi(sp + 1) : -7;
        char v[24];
        if (umf::findHeader((const uint8_t*)sh->hb, hl, "Transfer-Encoding", v, sizeof v) && umf::ciContains(v, strlen(v), "chunked")) chunked = true;
        if (umf::findHeader((const uint8_t*)sh->hb, hl, "Content-Length", v, sizeof v)) need = atol(v);
        if (code != 200) {
          umf::findHeader((const uint8_t*)sh->hb, hl, "Location", loc, locCap);
          c.stop();
          return code;
        }
        body((const uint8_t*)sh->hb + hl, hn - hl);
        body(sh->rb + k, (size_t)r - k);
      } else body(sh->rb, (size_t)r);
      vTaskDelay(1);
    }
    c.stop();
    if (!hdr) return -6;
    if ((need >= 0 && got < need) || (chunked && !dc.done)) return -8;   // unvollstaendig
    return code;
  }

  // Abruf mit Weiterleitungen (iCloud leitet oft auf einen anderen Server um)
  int fetchUrl(const char* url0) {
    if (!strncmp(url0, "file:", 5)) {                          // ICS-Datei aus dem WLED-Dateisystem
      // Der Task (Stack im PSRAM) darf den Flash nicht lesen -> loop() laedt die Datei in den PSRAM
      const char* fn = url0 + 5; while (*fn == '/' && fn[1] == '/') fn++;
      snprintf(filePath, sizeof filePath, "%s%s", *fn == '/' ? "" : "/", fn);
      fileReq = 1;
      for (int i = 0; i < 100 && fileReq == 1; i++) vTaskDelay(pdMS_TO_TICKS(50));
      if (fileReq != 2) { fileReq = 0; return 404; }
      for (size_t o = 0; o < fileLen; o += 2048) { sh->parser.feed(fileBuf + o, fileLen - o < 2048 ? fileLen - o : 2048); vTaskDelay(1); }
      heap_caps_free(fileBuf); fileBuf = nullptr; fileReq = 0;
      return 200;
    }
    UmNetGuard netGuard;                                      // nie gleichzeitig mit anderen Usermod-Abrufen
    static char url[cal::URLCAP], loc[cal::URLCAP];
    snprintf(url, sizeof url, "%s", url0);
    for (int hop = 0; hop < 5; hop++) {
      char host[96]; const char* path; bool tls;
      if (!umf::splitUrl(url, host, sizeof host, &path, &tls)) return -10;
      uint16_t port = tls ? 443 : 80;
      char* colon = strchr(host, ':'); if (colon) { port = (uint16_t)atoi(colon + 1); *colon = 0; }
      int code;
      if (tls) {
#if CAL_TLS
        if (!umMemOk(true)) return -301;
        {
          CalSecureClient client;
          client.setInsecure();
          client.setHandshakeTimeout(12);
          code = doGet(client, host, port, path, loc, sizeof loc);
        }                                                     // TLS-Puffer hier freigeben
        vTaskDelay(pdMS_TO_TICKS(300));
#else
        return -300;
#endif
      } else {
        if (!umMemOk(false)) return -301;
        WiFiClient client;
        code = doGet(client, host, port, path, loc, sizeof loc);
      }
      if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) && loc[0]) {
        if (loc[0] == '/') {                                  // relative Weiterleitung
          char tmp[cal::URLCAP];
          snprintf(tmp, sizeof tmp, "%s://%s%s", tls ? "https" : "http", host, loc);
          snprintf(url, sizeof url, "%s", tmp);
        } else {
          if (!strncasecmp(loc, "webcal://", 9)) { char tmp[cal::URLCAP]; snprintf(tmp, sizeof tmp, "https://%s", loc + 9); snprintf(loc, sizeof loc, "%s", tmp); }
          snprintf(url, sizeof url, "%s", loc);
        }
        continue;
      }
      return code;
    }
    return -11;
  }

  bool fetchAll(int64_t utc) {
    cal::Cfg c;
    uint32_t gen;
    xSemaphoreTake(mtx, portMAX_DELAY);
    c = *cfg; gen = cfgGen;
    xSemaphoreGive(mtx);

    int64_t today = cal::floorDiv(cal::germanLocal(utc), 86400);
    cal::Parser& P = sh->parser;
    P.reset(today * 86400, (today + c.days + 1) * 86400);    // ein Tag Reserve fuer nach Mitternacht
    bool allOk = true, anyOk = false;
    char inf[cal::MAXCAL][48];
    for (int i = 0; i < cal::MAXCAL; i++) {
      inf[i][0] = 0;
      if (!c.url[i][0]) continue;
      P.beginCal(i);
      int code = fetchUrl(c.url[i]);
      P.endCal();
      char e[24] = "";
      if (code == 200 && !P.sawCal[i]) snprintf(e, sizeof e, "KEIN ICS-LINK");
      else if (code == 404 || code == 403 || code == 401) snprintf(e, sizeof e, "LINK UNGUELTIG %d", code);
      else if (code != 200) snprintf(e, sizeof e, "HTTP %d", code);
      if (e[0]) {
        setErr(e);
        allOk = false;
        P.dropCal(i);                                         // Teildaten verwerfen, alte Termine behalten
        for (int k = 0; k < sh->nCur; k++) if (sh->cur[k].cal == i) P.add(sh->cur[k]);
        snprintf(inf[i], sizeof inf[i], "%d: %s", i + 1, e);
      } else {
        anyOk = true;
        int n = 0;
        for (int k = 0; k < P.nOcc; k++) if (P.occ[k].cal == i && P.occ[k].s < (today + 1) * 86400 && P.occ[k].e > today * 86400) n++;
        snprintf(inf[i], sizeof inf[i], "%s: %d heute", P.calName[i][0] ? P.calName[i] : (String("Kalender ") + (i + 1)).c_str(), n);
      }
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    xSemaphoreTake(mtx, portMAX_DELAY);
    if (gen == cfgGen) {
      memcpy(sh->pending, P.occ, (size_t)P.nOcc * sizeof(cal::Ev));
      sh->nPending = P.nOcc;
      memcpy(sh->cur, P.occ, (size_t)P.nOcc * sizeof(cal::Ev));
      sh->nCur = P.nOcc;
      for (int i = 0; i < cal::MAXCAL; i++) snprintf(info[i], sizeof info[i], "%s", inf[i]);
      if (anyOk || sh->nCur) newData = true;
      netStatus = allOk ? cal::S_OK : cal::S_ERROR;
    }
    xSemaphoreGive(mtx);
    if (allOk) lastErr[0] = 0;
    return allOk;
  }

  // ------------------------------------------------------------ Effekt-Frame
  void renderFrame() {
    if (!rend) { rend = umNewInPsram<cal::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_PAGE_NEXT: rend->jump(1, UM_PAGE_HOLD_S); break;
      case UMC_PAGE_PREV: rend->jump(-1, UM_PAGE_HOLD_S); break;
      case UMC_REFRESH:   forceRefresh = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {
      taskStarted = true;
      umStartTask(taskTramp, "calFetch", 16384, this);
    }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (newData && xSemaphoreTake(mtx, 0) == pdTRUE) {
      rend->setEvents(sh->pending, sh->nPending);
      newData = false;
      xSemaphoreGive(mtx);
    }
    rend->german    = german;
    rend->mirror    = mirror;
    rend->hidePast  = hidePast;
    rend->pageSec   = pageSeconds;
    rend->days      = days;
    rend->remindMin = remindMinutes;
    rend->status    = netStatus;
    rend->utcNow    = utcNow();
    for (int i = 0; i < cal::MAXCAL; i++) parseColor(color[i], i, rend->col[i]);
    snprintf(rend->errText, sizeof(rend->errText), "%s", lastErr);
    rend->step(dt);

    const uint8_t* f = rend->frame();
    if (snapReq && snap) { memcpy(snap, f, cal::W * cal::H * 3); snapReq = false; snapDone = true; }
    int w = SEGMENT.width();  if (w > cal::W) w = cal::W;
    int h = SEGMENT.height(); if (h > cal::H) h = cal::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * cal::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }
  static void mode_calendar() { if (g_cal && g_cal->enabled) g_cal->renderFrame(); else SEGMENT.fill(BLACK); }

  static void parseColor(const String& s, int i, uint8_t* out) {
    static const uint8_t DEF[cal::MAXCAL][3] = {{60, 140, 255}, {255, 159, 10}, {191, 90, 242}};
    const char* p = s.c_str(); while (*p == ' ' || *p == '#') p++;
    char* end = nullptr;
    unsigned long v = strtoul(p, &end, 16);
    if (strlen(p) >= 6 && end && end - p == 6) { out[0] = v >> 16; out[1] = v >> 8; out[2] = v; }
    else memcpy(out, DEF[i], 3);
  }

  void applyCfg() {
    if (!mtx || !cfg || !sh) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    for (int i = 0; i < cal::MAXCAL; i++) cal::normUrl(url[i].c_str(), cfg->url[i], sizeof cfg->url[i]);
    cfg->days = days;
    sh->nCur = 0;                                             // Links koennen sich geaendert haben
    for (int i = 0; i < cal::MAXCAL; i++) info[i][0] = 0;
    cfgGen = cfgGen + 1;
    forceRefresh = true;
    netStatus = cal::S_LOADING;
    xSemaphoreGive(mtx);
    if (rend) rend->clearEvents();
  }

 public:
  void setup() override {
    mtx = xSemaphoreCreateMutex();
    sh  = umNewInPsram<cal::Shared>();
    cfg = umNewInPsram<cal::Cfg>();
    for (int i = 0; i < cal::MAXCAL; i++) info[i][0] = 0;
    g_cal = this;
    applyCfg();
    strip.addEffect(255, &mode_calendar, PSTR("Kalender@;;;2"));
    umInitNetLock();
    // Diagnose: aktuelles Bild als rohe RGB-Daten (64x64x3)
    //   ?utc=<Unix-Zeit> gibt die Uhrzeit vor (0 = echt), ?refresh=1 laedt die Kalender sofort neu
    server.on(F("/kalender.rgb"), HTTP_GET, [](AsyncWebServerRequest* r) {
      CalendarUsermod* u = g_cal;
      if (!u || !u->sh) { r->send(404); return; }
      bool set = false;
      u->lastTestMs = millis();
      if (!u->taskStarted) { u->taskStarted = true; umStartTask(taskTramp, "calFetch", 16384, u); }
      if (r->hasParam(F("utc")))     { u->testUtc = atoll(r->getParam(F("utc"))->value().c_str()); u->forceRefresh = true; set = true; }
      if (r->hasParam(F("refresh"))) { u->forceRefresh = true; set = true; }
      if (r->hasParam(F("test"))) {                          // Link nur im RAM setzen (leer = Einstellungen)
        String t = r->getParam(F("test"))->value();
        if (!t.length()) u->applyCfg();
        else {
          xSemaphoreTake(u->mtx, portMAX_DELAY);
          for (int i = 0; i < cal::MAXCAL; i++) u->cfg->url[i][0] = 0;
          cal::normUrl(t.c_str(), u->cfg->url[0], sizeof u->cfg->url[0]);
          u->cfgGen = u->cfgGen + 1; u->forceRefresh = true; u->sh->nCur = 0;
          xSemaphoreGive(u->mtx);
        }
        set = true;
      }
      if (set) { r->send(200, F("text/plain"), F("ok")); return; }
      if (!u->rend) { r->send(404, F("text/plain"), F("Effekt noch nicht aktiv")); return; }
      if (!u->snap) u->snap = (uint8_t*)heap_caps_malloc(cal::W * cal::H * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!u->snap) { r->send(500); return; }
      u->snapDone = false; u->snapReq = true;
      for (int i = 0; i < 40 && !u->snapDone; i++) delay(5);
      if (!u->snapDone) { u->snapReq = false; r->send(503, F("text/plain"), F("Effekt nicht sichtbar")); return; }
      r->send_P(200, F("application/octet-stream"), u->snap, cal::W * cal::H * 3);
    });
    // Diagnose: geladene Termine (Ortszeit) als Text
    server.on(F("/kalender.txt"), HTTP_GET, [](AsyncWebServerRequest* r) {
      CalendarUsermod* u = g_cal;
      if (!u || !u->sh) { r->send(404); return; }
      String s;
      xSemaphoreTake(u->mtx, portMAX_DELAY);
      for (int i = 0; i < cal::MAXCAL; i++) if (u->cfg->url[i][0]) { s += "URL"; s += i + 1; s += ": "; s += u->cfg->url[i]; s += '\n'; }
      for (int i = 0; i < cal::MAXCAL; i++) if (u->info[i][0]) { s += u->info[i]; s += '\n'; }
      if (u->lastErr[0]) { s += "Fehler: "; s += u->lastErr; s += '\n'; }
      for (int i = 0; i < u->sh->nPending; i++) {
        const cal::Ev& e = u->sh->pending[i];
        char b[128]; int y, m, d, y2, m2, d2;
        cal::civilFromDays(cal::floorDiv(e.s, 86400), y, m, d);
        cal::civilFromDays(cal::floorDiv(e.e, 86400), y2, m2, d2);
        int ss = (int)(((e.s % 86400) + 86400) % 86400), se = (int)(((e.e % 86400) + 86400) % 86400);
        snprintf(b, sizeof b, "%d  %04d-%02d-%02d %02d:%02d  ->  %04d-%02d-%02d %02d:%02d  %s%s%s\n", e.cal + 1, y, m, d, ss / 3600, ss / 60 % 60,
                 y2, m2, d2, se / 3600, se / 60 % 60, e.allDay ? "[ganztags] " : "", e.rule ? "[serie] " : "", e.title);
        s += b;
      }
      xSemaphoreGive(u->mtx);
      r->send(200, F("text/plain"), s);
    });
  }

  void loop() override {
    if (fileReq != 1) return;                                // ICS-Datei fuer den Task laden
    File f = WLED_FS.open(filePath, "r");
    size_t n = f ? f.size() : 0;
    if (f && n && n <= 512 * 1024 && (fileBuf = (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) {
      fileLen = f.read(fileBuf, n);
      fileReq = 2;
    } else fileReq = 3;
    if (f) f.close();
  }

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Kalender"));
    if (!taskStarted) { arr.add(F("inaktiv")); return; }
    String s;
    for (int i = 0; i < cal::MAXCAL; i++) if (info[i][0]) { if (s.length()) s += F(" | "); s += info[i]; }
    if (!s.length()) s = netStatus == cal::S_NO_URL ? "kein Link eingetragen" : (lastErr[0] ? lastErr : "lade...");
    arr.add(s);
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")] = enabled;
    char k[10];
    for (int i = 0; i < cal::MAXCAL; i++) {
      snprintf(k, sizeof k, "url%d", i + 1);   top[k] = url[i];
      snprintf(k, sizeof k, "color%d", i + 1); top[k] = color[i];
    }
    top[F("days")]          = days;
    top[F("hidePast")]      = hidePast;
    top[F("remindMinutes")] = remindMinutes;
    top[F("updateMinutes")] = updateMinutes;
    top[F("pageSeconds")]   = pageSeconds;
    top[F("german")]        = german;
    top[F("mirror")]        = mirror;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    static const char* const DEF_COL[cal::MAXCAL] = {"3C8CFF", "FF9F0A", "BF5AF2"};
    ok &= getJsonValue(top[F("enabled")], enabled, true);
    char k[10];
    for (int i = 0; i < cal::MAXCAL; i++) {
      snprintf(k, sizeof k, "url%d", i + 1);
      if (top[k].is<const char*>()) url[i] = top[k].as<const char*>(); else { url[i] = ""; ok = false; }
      snprintf(k, sizeof k, "color%d", i + 1);
      if (top[k].is<const char*>()) color[i] = top[k].as<const char*>(); else { color[i] = DEF_COL[i]; ok = false; }
    }
    ok &= getJsonValue(top[F("days")],          days,          (uint8_t)2);
    ok &= getJsonValue(top[F("hidePast")],      hidePast,      false);
    ok &= getJsonValue(top[F("remindMinutes")], remindMinutes, (uint8_t)15);
    ok &= getJsonValue(top[F("updateMinutes")], updateMinutes, (uint8_t)15);
    ok &= getJsonValue(top[F("pageSeconds")],   pageSeconds,   (uint8_t)10);
    ok &= getJsonValue(top[F("german")],        german,        true);
    ok &= getJsonValue(top[F("mirror")],        mirror,        true);
    days          = constrain(days, 1, 7);
    updateMinutes = constrain(updateMinutes, 5, 240);
    pageSeconds   = constrain(pageSeconds, 3, 120);
    if (remindMinutes > 120) remindMinutes = 120;
    applyCfg();
    return ok;
  }

  void appendConfigData(Print& s) override {
    s.print(F("addInfo('Calendar:url1',1,'<br>iCloud: Kalender-App &rarr; Kalender teilen &rarr; <i>&Ouml;ffentlicher Kalender</i> &rarr; Link kopieren (webcal://...)"
              "<br>Google: calendar.google.com &rarr; Einstellungen &rarr; Kalender &rarr; <i>Privatadresse im iCal-Format</i> (.../basic.ics)');"));
    s.print(F("addInfo('Calendar:url2',1,'weiterer Kalender (leer = aus)');"));
    s.print(F("addInfo('Calendar:url3',1,'weiterer Kalender (leer = aus)');"));
    for (int i = 1; i <= cal::MAXCAL; i++) s.printf("addInfo('Calendar:color%d',1,'Farbe als Hex, z.B. 3C8CFF');", i);
    s.print(F("addInfo('Calendar:days',1,'Tage (1 = nur heute, max. 7)');"));
    s.print(F("addInfo('Calendar:hidePast',1,'vorbei = ausblenden statt abdunkeln');"));
    s.print(F("addInfo('Calendar:remindMinutes',1,'min: Countdown vor dem n&auml;chsten Termin (0 = aus)');"));
    s.print(F("addInfo('Calendar:updateMinutes',1,'min (min. 5)');"));
    s.print(F("addInfo('Calendar:pageSeconds',1,'s je Seite');"));
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char CalendarUsermod::_name[] PROGMEM = "Calendar";

static CalendarUsermod calendarUsermod;
REGISTER_USERMOD(calendarUsermod);
