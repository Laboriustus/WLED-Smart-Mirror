// ============================================================================
//  Usermod "Raumklima" fuer WLED - 64x64 RGB-Matrix
//  Zeigt die Werte des BME/BMP280 (Usermod "BME280_v2") als eigenen WLED-Effekt:
//    Seite 1: Temperatur, Luftfeuchte mit Komfortleiste, Luftdruck mit Trend
//    Seite 2: 24-Stunden-Verlauf
//  Die Sensorwerte werden NICHT erneut vom I2C-Bus gelesen, sondern ueber die
//  WLED-Info-Schnittstelle vom BME280_v2-Usermod uebernommen.
//  Effekt: "Raumklima"  ->  in Playlists wie jeder andere Effekt verwendbar.
// ============================================================================
#include "wled.h"
#include "ic_render.h"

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
template <class T> static T* umNewInPsram() {          // grosse Objekte nicht in den knappen internen RAM legen
#ifdef UM_ENGINE_INTERNAL                              // Testschalter: -D UM_ENGINE_INTERNAL legt die Engine in den normalen Heap
  return new (std::nothrow) T();
#else
  void* p = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_malloc(sizeof(T), MALLOC_CAP_8BIT);
  return p ? new (p) T() : nullptr;
#endif
}

class IndoorClimateUsermod;
static IndoorClimateUsermod* g_ic = nullptr;

class IndoorClimateUsermod : public Usermod {
 private:
  // --- Konfiguration (Einstellungen > Usermods > IndoorClimate) ---
  bool     enabled        = true;
  String   keyTemp        = "Temperature";   // Suchbegriffe (Gross/Klein egal, Teilwort reicht) in den Info-Eintraegen
  String   keyHum         = "Humidity";
  String   keyPress       = "Pressure";
  uint8_t  valuesSeconds  = 10;              // Anzeigedauer Werte-Seite
  uint8_t  graphSeconds   = 8;               // Anzeigedauer Verlauf (0 = aus)
  uint16_t historyMinutes = 10;              // Abstand der Verlaufspunkte (144 Punkte)
  bool     german         = true;
  bool     mirror        = true;   // Spiegel-Modus (Smart Mirror)

  // --- Laufzeit ---
  ic::Renderer* rend = nullptr;               // liegt im PSRAM
  uint32_t lastPoll = 0, lastSample = 0, lastMs = 0, lastDump = 0;
  char     infoText[64] = "";
  static const char _name[];

  // --- Verlauf im Dateisystem sichern (uebersteht Neustart und Firmware-Update) ---
  static constexpr uint32_t HIST_MAGIC = 0x31484349;   // "ICH1"
  struct HistHdr { uint32_t magic; uint16_t minutes, n, head, rsv; uint32_t lastUtc; };
  bool     histLoaded    = false;
  uint32_t lastSampleUtc = 0;                  // UTC-Zeit des letzten Verlaufspunkts (0 = unbekannt)

  static uint32_t utcOrZero() { return toki.getTimeSource() > TOKI_TS_BAD ? (uint32_t)toki.second() : 0; }

  void saveHistory() {
    if (!rend) return;
    File f = WLED_FS.open("/ic_hist.bin", "w");
    if (!f) return;
    HistHdr h = {HIST_MAGIC, historyMinutes, (uint16_t)rend->historyCount(), (uint16_t)rend->historyHead(), 0, lastSampleUtc};
    f.write((const uint8_t*)&h, sizeof(h));
    f.write((const uint8_t*)rend->historyBuf(), sizeof(ic::Renderer::Sample) * ic::HIST);
    f.close();
  }

  // Gesicherten Verlauf laden; die Zeit, in der der ESP aus war, wird als Luecke eingetragen.
  void loadHistory() {
    histLoaded = true;
    if (!rend) return;
    File f = WLED_FS.open("/ic_hist.bin", "r");
    if (!f) return;
    HistHdr h;
    const size_t body = sizeof(ic::Renderer::Sample) * ic::HIST;
    bool ok = f.size() == sizeof(h) + body && f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) &&
              h.magic == HIST_MAGIC && h.minutes == historyMinutes && h.n <= ic::HIST && h.head < ic::HIST &&
              f.read((uint8_t*)rend->historyBuf(), body) == body;
    f.close();
    if (!ok) { rend->setHistoryState(0, 0); return; }        // anderes Format/Intervall: neu beginnen
    rend->setHistoryState(h.n, h.head);
    lastSampleUtc = h.lastUtc;
    uint32_t now = utcOrZero(), iv = (uint32_t)historyMinutes * 60;
    if (h.lastUtc && now > h.lastUtc) {
      uint32_t elapsed = now - h.lastUtc, missed = elapsed / iv;
      if (missed >= (uint32_t)ic::HIST) { rend->setHistoryState(0, 0); lastSampleUtc = 0; return; }   // zu alt
      if (missed > 0) rend->addGap((int)missed);
      uint32_t untilNext = (missed + 1) * iv - elapsed;       // naechster Punkt im gewohnten Raster
      lastSample = millis() - (iv - untilNext) * 1000UL;
      if (!lastSample) lastSample = 1;
    }
  }

  static bool containsCI(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
      size_t i = 0;
      while (i < nl && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
      if (i == nl) return true;
    }
    return false;
  }

  // Sensorwerte aus der Info-Ausgabe aller Usermods lesen ("u": { "Temperature": [22.4, "°C"], ... })
  void poll() {
    if (!rend || umLargestInternal() < 12 * 1024) return;   // zu wenig freier interner RAM fuer das JSON-Dokument
    DynamicJsonDocument doc(4096);
    JsonObject root = doc.to<JsonObject>();
    UsermodManager::addToJsonInfo(root);
    JsonObject u = root["u"];

    ic::Reading r; bool gotT = false;
    if (!u.isNull()) {
      for (JsonPair kv : u) {
        const char* k = kv.key().c_str();
        JsonArray a = kv.value().as<JsonArray>();
        if (a.isNull() || a.size() == 0) continue;
        float v = a[0] | 0.0f;
        const char* unit = a.size() > 1 ? (a[1] | "") : "";
        if (!gotT && containsCI(k, keyTemp.c_str())) {
          r.temp = v; gotT = true;
          r.fahrenheit = strstr(unit, "F") != nullptr;
        } else if (r.hum < 0 && containsCI(k, keyHum.c_str())) {
          r.hum = v;
        } else if (r.press < 0 && containsCI(k, keyPress.c_str())) {
          r.press = strstr(unit, "inHg") ? v * 33.8639f : (strstr(unit, "Pa") && !strstr(unit, "hPa") ? v / 100.f : v);
        }
      }
    }
    if (gotT) {
      r.valid = true;
      rend->setReading(r);
      snprintf(infoText, sizeof(infoText), "%.1f%s", r.temp, r.fahrenheit ? "F" : "C");
      if (r.hum >= 0) { size_t l = strlen(infoText); snprintf(infoText + l, sizeof(infoText) - l, ", %d%%", (int)lroundf(r.hum)); }
      if (r.press >= 0) { size_t l = strlen(infoText); snprintf(infoText + l, sizeof(infoText) - l, ", %d hPa", (int)lroundf(r.press)); }
      uint32_t now = millis();
      if (histLoaded && (lastSample == 0 || now - lastSample >= (uint32_t)historyMinutes * 60000UL)) {
        rend->addSample(); lastSample = now ? now : 1;
        lastSampleUtc = utcOrZero();
        saveHistory();                                        // alle historyMinutes (Standard 10 min) ~900 Byte
      }
    } else {
      rend->statusText = "KEIN SENSOR";
      snprintf(infoText, sizeof(infoText), "keine Daten (Schluessel pruefen)");
      uint32_t now = millis();
      if (!lastDump || now - lastDump > 60000) {                    // Hilfe: vorhandene Info-Eintraege ausgeben
        lastDump = now ? now : 1;
        Serial.print("[Raumklima] Info-Eintraege:");
        if (!u.isNull()) for (JsonPair kv : u) { Serial.print(" '"); Serial.print(kv.key().c_str()); Serial.print("'"); }
        Serial.println();
      }
    }
  }

  void renderFrame() {
    if (!rend) return;
    uint32_t now = millis();
    float dt = (now - lastMs) * 0.001f;
    lastMs = now;
    if (dt <= 0 || dt > 0.25f) dt = 0.025f;
    rend->german    = german;
    rend->mirror = mirror;
    rend->valuesSec = valuesSeconds;
    rend->graphSec  = graphSeconds;
    rend->step(dt);

    const uint8_t* f = rend->frame();
    int w = SEGMENT.width();  if (w > ic::W) w = ic::W;
    int h = SEGMENT.height(); if (h > ic::H) h = ic::H;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* q = &f[(y * ic::W + x) * 3];
        SEGMENT.setPixelColorXY(x, y, RGBW32(q[0], q[1], q[2], 0));
      }
  }

  static void mode_indoor() { if (g_ic) g_ic->renderFrame(); }

 public:
  void setup() override {
    g_ic = this;
    rend = umNewInPsram<ic::Renderer>();
    strip.addEffect(255, &mode_indoor, PSTR("Raumklima@;;;2"));
  }

  uint32_t lastHeapLog = 0;
  void loop() override {
    uint32_t t = millis();
    if (t - lastHeapLog > 30000) {                 // alle 30 s: Speicherstand ins Log (zur Fehlersuche)
      lastHeapLog = t;
      Serial.printf("[Heap] intern frei %u KB (kleinster Stand %u KB), groesster Block %u KB, PSRAM frei %u KB\n",
                    (unsigned)(umFreeInternal() / 1024), (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
                    (unsigned)(umLargestInternal() / 1024), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }
    if (!enabled) return;
    uint32_t now = millis();
    // Verlauf laden, sobald die Uhrzeit bekannt ist (fuer die Luecke), spaetestens nach 2 Minuten
    if (!histLoaded && rend && (utcOrZero() || now > 120000)) loadHistory();
    if (lastPoll == 0 || now - lastPoll >= 5000) { lastPoll = now ? now : 1; poll(); }
  }

  void addToJsonInfo(JsonObject& root) override {
    JsonObject user = root["u"];
    if (user.isNull()) user = root.createNestedObject("u");
    JsonArray arr = user.createNestedArray(F("Raumklima"));
    arr.add(infoText[0] ? infoText : "lade");
    if (rend) {
      JsonArray va = user.createNestedArray(F("Raumklima Verlauf"));
      char vb[40]; snprintf(vb, sizeof(vb), "%d Punkte (Seite 2 ab 2)", rend->validCount());
      va.add(vb);
    }
  }

  void addToConfig(JsonObject& root) override {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[F("enabled")]        = enabled;
    top[F("keyTemp")]        = keyTemp;
    top[F("keyHum")]         = keyHum;
    top[F("keyPress")]       = keyPress;
    top[F("valuesSeconds")]  = valuesSeconds;
    top[F("graphSeconds")]   = graphSeconds;
    top[F("historyMinutes")] = historyMinutes;
    top[F("german")]         = german;
    top[F("mirror")] = mirror;
  }

  bool readFromConfig(JsonObject& root) override {
    JsonObject top = root[FPSTR(_name)];
    bool ok = !top.isNull();
    ok &= getJsonValue(top[F("enabled")],        enabled,        true);
    ok &= getJsonValue(top[F("keyTemp")],        keyTemp,        String("Temperature"));
    ok &= getJsonValue(top[F("keyHum")],         keyHum,         String("Humidity"));
    ok &= getJsonValue(top[F("keyPress")],       keyPress,       String("Pressure"));
    ok &= getJsonValue(top[F("valuesSeconds")],  valuesSeconds,  (uint8_t)10);
    ok &= getJsonValue(top[F("graphSeconds")],   graphSeconds,   (uint8_t)8);
    ok &= getJsonValue(top[F("historyMinutes")], historyMinutes, (uint16_t)10);
    ok &= getJsonValue(top[F("german")],         german,         true);
    ok &= getJsonValue(top[F("mirror")], mirror, true);
    if (valuesSeconds < 3) valuesSeconds = 3;
    if (historyMinutes < 1) historyMinutes = 1;
    if (historyMinutes > 60) historyMinutes = 60;
    return ok;
  }

  uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char IndoorClimateUsermod::_name[] PROGMEM = "IndoorClimate";

static IndoorClimateUsermod indoorClimateUsermod;
REGISTER_USERMOD(indoorClimateUsermod);
