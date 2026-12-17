// ============================================================================
//  Usermod "Abfahrten" fuer WLED (HUB75 64x64, ESP32-S3)
//  - Live-Abfahrten (mit Echtzeit, Verspaetung und Ausfaellen) fuer bis zu 4 Haltestellen,
//    je Haltestelle eine Seite; mit "+" lassen sich zwei Haltestellen auf einer Seite zusammenfassen
//    (z. B. "Aachen Hbf + Aachen Hauptbahnhof Bus" = Zuege und Busse am Hauptbahnhof)
//  - Linienfilter je Seite, z. B. "RE1, RE18, Bus 3A" oder Gruppen "Bus", "Zug", "S-Bahn", "Fern",
//    Platzhalter "RE*", Ausschluss "-RB20"; leer = alle Linien
//  - Fussweg in Minuten: Abfahrten, die man nicht mehr erreicht, werden ausgeblendet
//  - Eigener WLED-Effekt "Abfahrten"
//  Quelle: EFA-Fahrplanauskunft (efa.vrr.de, DELFI-Daten fuer ganz Deutschland), ohne API-Schluessel, HTTPS
//
//  Abrufe laufen nur, solange der Effekt tatsaechlich angezeigt wird.
//  Netzwerk ueber um_fetch.h (eigener HTTP-GET, kein HTTPClient - siehe dort).
// ============================================================================
#include "wled.h"
#include "um_gesture.h"
#if defined(WX_NO_TLS)
  #define DP_TLS 0
#elif __has_include(<NetworkClientSecure.h>)
  #include <NetworkClientSecure.h>              // Arduino-ESP32 3.x
  typedef NetworkClientSecure DpSecureClient;
  #define DP_TLS 1
#elif __has_include(<WiFiClientSecure.h>)
  #include <WiFiClientSecure.h>                 // Arduino-ESP32 2.x
  typedef WiFiClientSecure DpSecureClient;
  #define DP_TLS 1
#else
  #define DP_TLS 0
#endif
#include "um_fetch.h"
#include "dp_render.h"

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

namespace dp {

// ------------------------------------------------------------ Text fuer die Anzeige
// UTF-8 -> Grossbuchstaben ohne Umlaute (AE/OE/UE/SS), nur Zeichen, die der 3x5-Font kennt
static void toDisp(const char* s, char* out, size_t cap) {
  size_t k = 0;
  auto put = [&](char c) {
    if (k + 1 >= cap) return;
    if (c == ' ' && (k == 0 || out[k - 1] == ' ')) return;     // keine doppelten Leerzeichen
    out[k++] = c;
  };
  for (const uint8_t* p = (const uint8_t*)s; p && *p; p++) {
    uint8_t c = *p;
    if (c < 0x80) {
      if (c >= 'a' && c <= 'z') c -= 32;
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-.:%+/(),'&>", c)) put((char)c);
      else put(' ');
      continue;
    }
    if (c == 0xC3 && p[1]) {
      uint8_t d = *++p;
      switch (d) {
        case 0xA4: case 0x84: put('A'); put('E'); break;           // ae
        case 0xB6: case 0x96: put('O'); put('E'); break;           // oe
        case 0xBC: case 0x9C: put('U'); put('E'); break;           // ue
        case 0x9F: put('S'); put('S'); break;                      // ss
        case 0xA0: case 0xA1: case 0xA2: case 0x80: case 0x81: case 0x82: put('A'); break;
        case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0x88: case 0x89: case 0x8A: case 0x8B: put('E'); break;
        case 0xA7: case 0x87: put('C'); break;
        case 0xAE: case 0xAF: case 0x8E: case 0x8F: put('I'); break;
        case 0xB4: case 0xB3: case 0x94: case 0x93: put('O'); break;
        case 0xBB: case 0xB9: case 0x9B: case 0x99: put('U'); break;
        default: break;
      }
      continue;
    }
    while (p[1] && (p[1] & 0xC0) == 0x80) p++;                     // sonstige Mehrbyte-Zeichen auslassen
  }
  while (k && out[k - 1] == ' ') k--;
  out[k] = 0;
}

static void replaceAll(char* s, size_t cap, const char* from, const char* to) {
  size_t fl = strlen(from), tl = strlen(to);
  if (!fl) return;
  char* p = s;
  while ((p = strstr(p, from))) {
    size_t rest = strlen(p + fl);
    if ((size_t)(p - s) + tl + rest + 1 > cap) return;
    memmove(p + tl, p + fl, rest + 1);
    memcpy(p, to, tl);
    p += tl;
  }
}

// Haltestellen-/Zielname kuerzen: "AACHEN, HAUPTBAHNHOF (BUS)" -> "AACHEN HBF (BUS)"
static void shorten(char* s, size_t cap) {
  replaceAll(s, cap, "HAUPTBAHNHOF", "HBF");
  replaceAll(s, cap, "BAHNHOF", "BF");
  replaceAll(s, cap, ", ", " ");
  replaceAll(s, cap, ",", " ");
}

// Vergleichsform fuer Linien/Filter: Grossbuchstaben, ohne Leerzeichen, Bindestriche, Unterstriche
static void norm(const char* s, char* out, size_t cap) {
  char tmp[48];
  toDisp(s, tmp, sizeof tmp);
  size_t k = 0;
  for (char* p = tmp; *p && k + 1 < cap; p++) if (*p != ' ' && *p != '-' && *p != '_' && *p != '.') out[k++] = *p;
  out[k] = 0;
}

// ------------------------------------------------------------ Linienfilter
struct Filter {
  static constexpr int MAXT = 16;
  struct Tok { char t[16]; bool neg; bool prefix; };
  Tok  tok[MAXT];
  int  n = 0, npos = 0;

  void parse(const char* s) {
    n = npos = 0;
    char cur[48]; size_t k = 0;
    for (const char* p = s;; p++) {
      if (*p == ',' || *p == ';' || *p == 0) {
        cur[k] = 0; k = 0;
        const char* q = cur; while (*q == ' ') q++;
        bool neg = (*q == '-' || *q == '!');
        if (neg) q++;
        Tok t;
        t.prefix = strchr(q, '*') != nullptr;               // "RE*" = alle Linien, die mit RE beginnen
        norm(q, t.t, sizeof t.t);                           // entfernt den Stern
        t.neg = neg;
        if ((t.t[0] || t.prefix) && n < MAXT) { tok[n++] = t; if (!neg) npos++; }
        if (*p == 0) break;
      } else if (k + 1 < sizeof cur) cur[k++] = *p;
    }
  }

  static bool isTrain(uint8_t c) { return c == C_LONG || c == C_REG || c == C_SBAHN; }
  static bool kw(const char* t, uint8_t cat) {
    if (!strcmp(t, "BUS") || !strcmp(t, "BUSSE"))                                   return cat == C_BUS;
    if (!strcmp(t, "ZUG") || !strcmp(t, "ZUEGE") || !strcmp(t, "BAHN") || !strcmp(t, "TRAIN")) return isTrain(cat);
    if (!strcmp(t, "SBAHN"))                                                        return cat == C_SBAHN;
    if (!strcmp(t, "REGIO") || !strcmp(t, "REGIONAL") || !strcmp(t, "NAHVERKEHR"))  return cat == C_REG;
    if (!strcmp(t, "FERN") || !strcmp(t, "FERNVERKEHR") || !strcmp(t, "FERNZUG"))   return cat == C_LONG;
    if (!strcmp(t, "TRAM") || !strcmp(t, "STRAB") || !strcmp(t, "STRASSENBAHN") || !strcmp(t, "UBAHN")) return cat == C_TRAM;
    if (!strcmp(t, "SEV"))                                                          return cat == C_SEV;
    return false;
  }
  static bool one(const Tok& k, const char* L, uint8_t cat) {
    const char* t = k.t;
    if (k.prefix) {
      if (!strncmp(L, t, strlen(t))) return true;
      if (cat == C_BUS && !strncmp(t, "BUS", 3) && t[3] && !strncmp(L, t + 3, strlen(t + 3))) return true;
      return false;
    }
    if (!strcmp(L, t)) return true;
    if (cat == C_BUS && !strncmp(t, "BUS", 3) && t[3] && !strcmp(L, t + 3)) return true;   // "Bus 3A"
    return kw(t, cat);
  }
  bool accept(const char* line, uint8_t cat) const {
    if (n == 0) return true;
    char L[16]; norm(line, L, sizeof L);
    bool inc = npos == 0;
    for (int i = 0; i < n && !inc; i++) if (!tok[i].neg && one(tok[i], L, cat)) inc = true;
    if (!inc) return false;
    for (int i = 0; i < n; i++) if (tok[i].neg && one(tok[i], L, cat)) return false;
    return true;
  }
};

// Einstellungen, wie der Netzwerk-Task sie sieht (Kopie unter Mutex)
struct Cfg {
  uint8_t n = 0;                     // eingerichtete Seiten
  char    stop[MAXP][80];
  char    lines[MAXP][120];
};

// Gefundene Haltestellen merken (Suche nur, wenn sich die Eingabe aendert)
struct StopCache {
  char query[64] = "";
  char id[40]    = "";
  char name[48]  = "";
  bool ok = false;
};

struct Shared {                       // grosse Puffer im PSRAM
  Page      pending[MAXP];
  StopCache cache[MAXP][2];
  Dep       raw[2 * MAXD + 8];
};

}  // namespace dp

class DeparturesUsermod;
static DeparturesUsermod* g_dp = nullptr;

class DeparturesUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > Departures) ---
  bool     enabled       = true;
  String   stop[dp::MAXP]  = {"Aachen Hbf", "Aachen Hauptbahnhof Bus", "", ""};
  String   lines[dp::MAXP] = {"", "", "", ""};
  uint16_t updateSeconds = 60;
  uint8_t  pageSeconds   = 12;
  uint8_t  walkMinutes   = 0;
  bool     german        = true;
  bool     mirror        = true;      // Spiegel-Modus (Smart Mirror)

  // --- Laufzeit ---
  dp::Renderer*     rend = nullptr;
  dp::Shared*       sh   = nullptr;
  dp::Cfg*          cfg  = nullptr;   // vom Task gelesen (unter mtx kopiert)
  volatile uint32_t cfgGen = 1;
  volatile bool     taskStarted = false;
  volatile uint32_t lastRenderMs = 0;
  uint32_t          lastAttempt = 0;
  bool              lastOk = false;
  volatile uint8_t  newMask = 0;      // Seiten mit neuen Daten
  volatile bool     forceRefresh = true;
  volatile uint8_t  netStatus = dp::S_LOADING;
  SemaphoreHandle_t mtx = nullptr;
  uint32_t          lastMs = 0;
  char              lastErr[24] = "";
  char              info[dp::MAXP][40];
  uint8_t*          dlBuf = nullptr;
  uint8_t*          snap = nullptr;           // Diagnose-Kopie eines fertigen Bildes
  volatile bool     snapReq = false, snapDone = false;
  static constexpr size_t DL_CAP = 96 * 1024;    // 40 Abfahrten ca. 60 KB
  static const char _name[];
  UmCmdReader cmdIn;                 // Befehle von mirror_control (um_gesture.h)

  // ------------------------------------------------------------ Netzwerk-Task
  static void taskTramp(void* arg) { static_cast<DeparturesUsermod*>(arg)->taskLoop(); }
  void taskLoop() {
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      if (millis() - lastRenderMs > 5000) continue;      // Effekt nicht sichtbar: keine Abrufe
      if (!enabled) continue;
      if (!WLED_CONNECTED) { netStatus = dp::S_NO_WIFI; continue; }
      uint32_t now = millis();
      uint32_t interval = lastOk ? (uint32_t)updateSeconds * 1000UL : 30000UL;
      if (forceRefresh || lastAttempt == 0 || now - lastAttempt >= interval) {
        forceRefresh = false;
        lastAttempt = now;
        lastOk = fetchAll();
        if (!lastOk && netStatus != dp::S_OK) netStatus = dp::S_ERROR;
      }
    }
  }

  void setErr(const char* e) { snprintf(lastErr, sizeof(lastErr), "%s", e); Serial.printf("[Abfahrten] %s\n", e); }

  int httpsGet(const char* path, size_t& len) {
    UmNetGuard netGuard;                                   // nie gleichzeitig mit anderen Usermod-Abrufen
    int code = -1;
#if DP_TLS
    for (int attempt = 0; attempt < 2; attempt++) {
      if (!umMemOk(true)) return -301;
      {
        DpSecureClient client;
        client.setInsecure();
        client.setHandshakeTimeout(12);
        code = umf::get(client, "efa.vrr.de", 443, path, dlBuf, DL_CAP, len, "WLED-Abfahrten", true);
      }                                                    // TLS-Puffer hier freigeben
      vTaskDelay(pdMS_TO_TICKS(300));                      // Heap kurz erholen lassen (WLED-Heapwaechter)
      if (code > 0) break;
      vTaskDelay(pdMS_TO_TICKS(800));
    }
#else
    code = -300;                                           // efa.vrr.de nur per HTTPS
#endif
    return code;
  }

  static void urlEnc(const char* s, char* out, size_t cap) {
    static const char* hex = "0123456789ABCDEF";
    size_t k = 0;
    for (const uint8_t* p = (const uint8_t*)s; *p && k + 4 < cap; p++) {
      uint8_t c = *p;
      if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == ':') out[k++] = c;
      else { out[k++] = '%'; out[k++] = hex[c >> 4]; out[k++] = hex[c & 15]; }
    }
    out[k] = 0;
  }

  // Eingabe -> Haltestellen-ID (EFA "de:05334:1008"). IDs koennen auch direkt eingetragen werden.
  bool resolve(const char* q, dp::StopCache& c, bool& notFound) {
    notFound = false;
    if (c.ok && !strcmp(c.query, q)) return true;
    c.ok = false;
    snprintf(c.query, sizeof c.query, "%s", q);
    char enc[200], path[320];
    urlEnc(q, enc, sizeof enc);
    snprintf(path, sizeof path, "/standard/XML_STOPFINDER_REQUEST?outputFormat=rapidJSON&type_sf=any&anyObjFilter_sf=2&name_sf=%s", enc);
    size_t len = 0;
    int code = httpsGet(path, len);
    if (code != 200) { char e[24]; snprintf(e, sizeof e, "SUCHE HTTP %d", code); setErr(e); return false; }
    StaticJsonDocument<256> filter;
    JsonObject fl = filter["locations"].createNestedObject();
    fl["id"] = true; fl["name"] = true; fl["isBest"] = true; fl["matchQuality"] = true; fl["type"] = true;
    PSRAMDynamicJsonDocument doc(8 * 1024);
    if (deserializeJson(doc, (const char*)dlBuf, len, DeserializationOption::Filter(filter))) { setErr("JSON SUCHE"); return false; }
    JsonArray locs = doc["locations"];
    JsonObject best; int bq = -1;
    for (JsonObject l : locs) {
      const char* ty = l["type"] | "";
      if (strcmp(ty, "stop")) continue;
      int qv = l["matchQuality"] | 0;
      if (l["isBest"] | false) qv += 100000;
      if (qv > bq) { bq = qv; best = l; }
    }
    if (best.isNull()) { notFound = true; return false; }
    snprintf(c.id, sizeof c.id, "%s", (const char*)(best["id"] | ""));
    snprintf(c.name, sizeof c.name, "%s", (const char*)(best["name"] | ""));
    c.ok = c.id[0] != 0;
    notFound = !c.ok;
    return c.ok;
  }

  // Abfahrten einer Haltestelle holen, filtern und an raw[] anhaengen
  bool fetchStop(const char* id, const dp::Filter& flt, const char* locality, int& nRaw) {
    char enc[64], path[320];
    urlEnc(id, enc, sizeof enc);
    int limit = flt.n ? 40 : 24;                          // mit Filter mehr holen, damit genug uebrig bleibt
    snprintf(path, sizeof path,
      "/standard/XML_DM_REQUEST?outputFormat=rapidJSON&type_dm=stop&name_dm=%s&mode=direct&useRealtime=1&limit=%d", enc, limit);
    size_t len = 0;
    int code = httpsGet(path, len);
    if (code != 200) { char e[24]; snprintf(e, sizeof e, "HTTP %d", code); setErr(e); return false; }

    StaticJsonDocument<512> filter;
    JsonObject fe = filter["stopEvents"].createNestedObject();
    fe["departureTimePlanned"] = true; fe["departureTimeEstimated"] = true;
    fe["isCancelled"] = true; fe["realtimeStatus"] = true;
    JsonObject ft = fe.createNestedObject("transportation");
    ft["number"] = true; ft["disassembledName"] = true;
    ft["product"]["class"] = true; ft["properties"]["trainType"] = true;
    ft["destination"]["name"] = true;
    PSRAMDynamicJsonDocument doc(32 * 1024);
    if (deserializeJson(doc, (const char*)dlBuf, len, DeserializationOption::Filter(filter))) { setErr("JSON"); return false; }

    const int cap = (int)(sizeof(sh->raw) / sizeof(sh->raw[0]));
    for (JsonObject e : doc["stopEvents"].as<JsonArray>()) {
      if (nRaw >= cap) break;
      JsonObject t = e["transportation"];
      dp::Dep d;
      int cls = t["product"]["class"] | 11;
      d.cat = dp::catOf(cls);
      const char* line;
      if (d.cat == dp::C_LONG) line = t["properties"]["trainType"] | (t["number"] | "ZUG");
      else {
        line = t["disassembledName"] | "";
        if (!line[0]) line = t["number"] | "?";
      }
      char ln[24]; dp::norm(line, ln, sizeof ln);           // "RE 18" -> "RE18"
      if (!flt.accept(ln, d.cat)) continue;
      snprintf(d.line, sizeof d.line, "%s", ln);

      dp::toDisp(t["destination"]["name"] | "", d.dest, sizeof d.dest);
      // Ortsname der Haltestelle vorne weglassen ("AACHEN, WALDFRIEDHOF" / "AACHEN WALDFRIEDHOF" -> "WALDFRIEDHOF")
      size_t ll = strlen(locality);
      if (ll && !strncmp(d.dest, locality, ll) && (d.dest[ll] == ',' || d.dest[ll] == ' ')) {
        const char* r = d.dest + ll; while (*r == ',' || *r == ' ') r++;
        if (strlen(r) >= 3) memmove(d.dest, r, strlen(r) + 1);
      }
      dp::shorten(d.dest, sizeof d.dest);
      size_t dl = strlen(d.dest);                          // "... BF" am Ende weglassen (HBF bleibt)
      if (dl > 5 && !strcmp(d.dest + dl - 3, " BF")) d.dest[dl - 3] = 0;

      d.tPlan = dp::parseIsoUtc(e["departureTimePlanned"] | "");
      d.tEst  = dp::parseIsoUtc(e["departureTimeEstimated"] | "");
      if (!d.tPlan) d.tPlan = d.tEst;
      if (!d.tPlan) continue;
      d.cancelled = e["isCancelled"] | false;
      for (JsonVariant s : e["realtimeStatus"].as<JsonArray>()) { const char* v = s | ""; if (strstr(v, "CANCEL")) d.cancelled = true; }

      bool dup = false;                                    // Doppelte (Fluegelzuege, zwei Steige) zusammenfassen
      for (int i = 0; i < nRaw && !dup; i++)
        dup = sh->raw[i].tPlan == d.tPlan && !strcmp(sh->raw[i].line, d.line) && !strcmp(sh->raw[i].dest, d.dest);
      if (!dup) sh->raw[nRaw++] = d;
    }
    return true;
  }

  bool fetchAll() {
    if (!dlBuf) {
      dlBuf = (uint8_t*)heap_caps_malloc(DL_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!dlBuf) { setErr("kein Speicher"); return false; }
    }
    dp::Cfg c;
    uint32_t gen;
    xSemaphoreTake(mtx, portMAX_DELAY);
    c = *cfg; gen = cfgGen;
    xSemaphoreGive(mtx);

    bool allOk = true, anyOk = false;
    for (int pi = 0; pi < c.n; pi++) {
      dp::Page pg;
      dp::Filter flt; flt.parse(c.lines[pi]);
      // bis zu 2 Haltestellen je Seite, getrennt durch "+"
      char parts[2][80] = {"", ""}; int np = 0;
      {
        const char* s = c.stop[pi];
        while (*s && np < 2) {
          const char* e = strchr(s, '+'); size_t l = e ? (size_t)(e - s) : strlen(s);
          while (l && (*s == ' ')) { s++; l--; }
          while (l && s[l - 1] == ' ') l--;
          if (l) { if (l >= sizeof parts[0]) l = sizeof parts[0] - 1; memcpy(parts[np], s, l); parts[np][l] = 0; np++; }
          if (!e) break;
          s = e + 1;
        }
      }
      int nRaw = 0; bool ok = np > 0, nf = false;
      for (int k = 0; k < np && ok; k++) {
        dp::StopCache& sc = sh->cache[pi][k];
        bool notFound = false;
        if (!resolve(parts[k], sc, notFound)) { ok = false; nf = notFound; break; }
        if (k == 0) { char t[48]; dp::toDisp(sc.name, t, sizeof t); dp::shorten(t, sizeof t); snprintf(pg.title, sizeof pg.title, "%s", t); }
        char locRaw[32] = ""; { const char* cm = strchr(sc.name, ','); size_t l = cm ? (size_t)(cm - sc.name) : 0; if (l >= sizeof locRaw) l = 0; memcpy(locRaw, sc.name, l); locRaw[l] = 0; }
        char loc[32]; dp::toDisp(locRaw, loc, sizeof loc);
        if (!fetchStop(sc.id, flt, loc, nRaw)) ok = false;
        vTaskDelay(pdMS_TO_TICKS(150));
      }
      if (!ok) {
        pg.status = nf ? dp::S_NOT_FOUND : dp::S_ERROR;
        snprintf(pg.err, sizeof pg.err, "%s", nf ? "" : lastErr);
        if (!pg.title[0]) { char t[48]; dp::toDisp(parts[0], t, sizeof t); snprintf(pg.title, sizeof pg.title, "%s", t); }
        allOk = false;
      } else {
        // nach Abfahrtszeit sortieren (Echtzeit, wenn vorhanden)
        for (int i = 1; i < nRaw; i++) {
          dp::Dep x = sh->raw[i]; int64_t tx = x.tEst ? x.tEst : x.tPlan; int j = i - 1;
          while (j >= 0 && (sh->raw[j].tEst ? sh->raw[j].tEst : sh->raw[j].tPlan) > tx) { sh->raw[j + 1] = sh->raw[j]; j--; }
          sh->raw[j + 1] = x;
        }
        pg.n = nRaw < dp::MAXD ? nRaw : dp::MAXD;
        for (int i = 0; i < pg.n; i++) pg.d[i] = sh->raw[i];
        pg.status = dp::S_OK;
        anyOk = true;
      }
      xSemaphoreTake(mtx, portMAX_DELAY);
      if (gen == cfgGen) {
        sh->pending[pi] = pg; newMask |= (1 << pi);
        if (pg.status == dp::S_OK) snprintf(info[pi], sizeof info[pi], "%s: %d", pg.title, pg.n);
        else snprintf(info[pi], sizeof info[pi], "%s: %s", pg.title, pg.status == dp::S_NOT_FOUND ? "nicht gefunden" : lastErr);
      }
      xSemaphoreGive(mtx);
      if (gen != cfgGen) return false;                     // Einstellungen geaendert: neu beginnen
    }
    if (anyOk) netStatus = dp::S_OK;
    if (allOk) lastErr[0] = 0;
    return allOk;
  }

  // ------------------------------------------------------------ Effekt-Frame
  int64_t utcNow() const { return toki.getTimeSource() > TOKI_TS_BAD ? (int64_t)toki.second() : 0; }

  void renderFrame() {
    if (!rend) { rend = umNewInPsram<dp::Renderer>(); if (!rend) return; }
    // AI: below section was generated by an AI
    switch (cmdIn.poll()) {                                // Gesten vom Usermod mirror_control
      case UMC_PAGE_NEXT: rend->jump(1, UM_PAGE_HOLD_S); break;
      case UMC_PAGE_PREV: rend->jump(-1, UM_PAGE_HOLD_S); break;
      case UMC_REFRESH:   forceRefresh = true; break;
      default: break;
    }
    // AI: end
    lastRenderMs = millis();
    if (!taskStarted) {                                    // Abrufe erst, wenn der Effekt benutzt wird
      taskStarted = true;
      umStartTask(taskTramp, "dpFetch", 16384, this);
    }
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;

    if (newMask && xSemaphoreTake(mtx, 0) == pdTRUE) {
      for (int i = 0; i < dp::MAXP; i++) if (newMask & (1 << i)) rend->setPage(i, sh->pending[i]);
      newMask = 0;
      xSemaphoreGive(mtx);
    }
    rend->german   = german;
    rend->mirror   = mirror;
    rend->pageSec  = pageSeconds;
    rend->walkMin  = walkMinutes;
    rend->numPages = cfg ? (cfg->n ? cfg->n : 1) : 1;
    rend->status   = netStatus;
    rend->utcNow   = utcNow();
    snprintf(rend->errText, sizeof(rend->errText), "%s", lastErr);
    rend->step(dt);

    const uint8_t* f = rend->frame();
    if (snapReq && snap) { memcpy(snap, f, dp::W * dp::H * 3); snapReq = false; snapDone = true; }
    int w = SEGMENT.width();  if (w > dp::W) w = dp::W;
    int h = SEGMENT.height(); if (h > dp::H) h = dp::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * dp::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  static void mode_departures() { if (g_dp) g_dp->renderFrame(); }

  // Einstellungen fuer den Task uebernehmen (nur eingerichtete Seiten, lueckenlos)
  void applyCfg() {
    if (!mtx || !cfg || !sh) return;
    xSemaphoreTake(mtx, portMAX_DELAY);
    cfg->n = 0;
    for (int i = 0; i < dp::MAXP; i++) {
      String s = stop[i]; s.trim();
      if (!s.length()) continue;
      int k = cfg->n++;
      snprintf(cfg->stop[k], sizeof cfg->stop[k], "%s", s.c_str());
      snprintf(cfg->lines[k], sizeof cfg->lines[k], "%s", lines[i].c_str());
    }
    for (int i = 0; i < dp::MAXP; i++) {                   // Anzeige zuruecksetzen
      sh->pending[i] = dp::Page();
      info[i][0] = 0;
    }
    newMask = (1 << dp::MAXP) - 1;
    cfgGen = cfgGen + 1;
    forceRefresh = true;
    xSemaphoreGive(mtx);
  }

 public:
  void setup() override {
    mtx  = xSemaphoreCreateMutex();
    sh   = umNewInPsram<dp::Shared>();
    cfg  = umNewInPsram<dp::Cfg>();
    for (int i = 0; i < dp::MAXP; i++) info[i][0] = 0;
    g_dp = this;
    applyCfg();
    strip.addEffect(255, &mode_departures, PSTR("Abfahrten@;;;2"));
    umInitNetLock();
    // Diagnose: aktuelles Bild als rohe RGB-Daten (64x64x3), z. B. fuer eine Vorschau am PC
    server.on(F("/abfahrten.rgb"), HTTP_GET, [](AsyncWebServerRequest* r) {
      DeparturesUsermod* u = g_dp;
      if (!u || !u->rend) { r->send(404, F("text/plain"), F("Effekt noch nicht aktiv")); return; }
      if (!u->snap) u->snap = (uint8_t*)heap_caps_malloc(dp::W * dp::H * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!u->snap) { r->send(500); return; }
      u->snapDone = false; u->snapReq = true;              // naechstes fertiges Bild abwarten
      for (int i = 0; i < 40 && !u->snapDone; i++) delay(5);
      if (!u->snapDone) { u->snapReq = false; r->send(503, F("text/plain"), F("Effekt nicht sichtbar")); return; }
      r->send_P(200, F("application/octet-stream"), u->snap, dp::W * dp::H * 3);
    });
  }

  void loop() override {}

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Abfahrten"));
    if (!taskStarted) { arr.add(F("inaktiv")); return; }
    String s;
    for (int i = 0; i < dp::MAXP; i++) if (info[i][0]) { if (s.length()) s += F(" | "); s += info[i]; }
    if (!s.length()) s = lastErr[0] ? lastErr : "lade...";
    arr.add(s);
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")] = enabled;
    char k[10];
    for (int i = 0; i < dp::MAXP; i++) {
      snprintf(k, sizeof k, "stop%d", i + 1);  top[k] = stop[i];
      snprintf(k, sizeof k, "lines%d", i + 1); top[k] = lines[i];
    }
    top[F("walkMinutes")]   = walkMinutes;
    top[F("updateSeconds")] = updateSeconds;
    top[F("pageSeconds")]   = pageSeconds;
    top[F("german")]        = german;
    top[F("mirror")]        = mirror;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    static const char* const DEF_STOP[dp::MAXP] = {"Aachen Hbf", "Aachen Hauptbahnhof Bus", "", ""};
    ok &= getJsonValue(top[F("enabled")], enabled, true);
    char k[10];
    for (int i = 0; i < dp::MAXP; i++) {
      snprintf(k, sizeof k, "stop%d", i + 1);
      if (top[k].is<const char*>()) stop[i] = top[k].as<const char*>(); else { stop[i] = DEF_STOP[i]; ok = false; }
      snprintf(k, sizeof k, "lines%d", i + 1);
      if (top[k].is<const char*>()) lines[i] = top[k].as<const char*>(); else { lines[i] = ""; ok = false; }
    }
    ok &= getJsonValue(top[F("walkMinutes")],   walkMinutes,   (uint8_t)0);
    ok &= getJsonValue(top[F("updateSeconds")], updateSeconds, (uint16_t)60);
    ok &= getJsonValue(top[F("pageSeconds")],   pageSeconds,   (uint8_t)12);
    ok &= getJsonValue(top[F("german")],        german,        true);
    ok &= getJsonValue(top[F("mirror")],        mirror,        true);
    if (updateSeconds < 30) updateSeconds = 30;
    pageSeconds = constrain(pageSeconds, 3, 120);
    if (walkMinutes > 60) walkMinutes = 60;
    applyCfg();
    return ok;
  }

  void appendConfigData(Print& s) override {
    s.print(F("addInfo('Departures:stop1',1,'Haltestelle, z.B. Aachen Hbf. Zwei mit + verbinden: Aachen Hbf + Aachen Hauptbahnhof Bus');"));
    s.print(F("addInfo('Departures:lines1',1,'leer = alle. z.B. RE1, RE18, Bus 3A &bull; Gruppen: Bus, Zug, S-Bahn, Regio, Fern &bull; RE* = alle RE &bull; -RB20 = ohne RB20');"));
    for (int i = 2; i <= dp::MAXP; i++) {
      s.printf("addInfo('Departures:stop%d',1,'Seite %d (leer = aus)');", i, i);
      s.printf("addInfo('Departures:lines%d',1,'Linien fuer Seite %d');", i, i);
    }
    s.print(F("addInfo('Departures:walkMinutes',1,'min: kuerzere Abfahrten ausblenden (Fussweg)');"));
    s.print(F("addInfo('Departures:updateSeconds',1,'s (min. 30)');"));
    s.print(F("addInfo('Departures:pageSeconds',1,'s je Haltestelle');"));
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char DeparturesUsermod::_name[] PROGMEM = "Departures";

static DeparturesUsermod departuresUsermod;
REGISTER_USERMOD(departuresUsermod);
