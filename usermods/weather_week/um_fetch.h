#pragma once
// ============================================================================
//  um_fetch.h - schlanker, robuster HTTP(S)-GET fuer die Wetter-Usermods (Ersatz fuer HTTPClient)
//  (identische Kopie in weather_current, weather_week, flight_radar und air_quality)
//
//  Warum: HTTPClient::getString()/writeToStream() lesen chunked-Antworten byteweise
//  (readStringUntil -> ein lwIP-Socketaufruf pro Byte). Auf dem ESP32-S3 mit HUB75 hat das
//  den ESP reproduzierbar zum Absturz gebracht (Backtrace in lwip sys_arch_protect).
//  Hier: HTTP/1.0 (kein chunked), Lesen in 2-KB-Bloecken, nach jedem Block vTaskDelay.
// ============================================================================
#include <Arduino.h>
#include <Client.h>
#include <string.h>
#include <stdlib.h>

namespace umf {

static inline char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static inline bool ciStarts(const char* p, size_t n, const char* lit) {
  size_t l = strlen(lit);
  if (n < l) return false;
  for (size_t i = 0; i < l; i++) if (lc(p[i]) != lc(lit[i])) return false;
  return true;
}
static inline bool ciContains(const char* p, size_t n, const char* w) {
  size_t l = strlen(w);
  for (size_t i = 0; i + l <= n; i++) if (ciStarts(p + i, n - i, w)) return true;
  return false;
}

// Wert eines Headers aus der (Teil-)Antwort lesen
static inline bool findHeader(const uint8_t* buf, size_t len, const char* name, char* out, size_t cap) {
  const char* s = (const char*)buf;
  size_t hdrEnd = len;
  for (size_t i = 0; i + 3 < len; i++)
    if (s[i] == '\r' && s[i + 1] == '\n' && s[i + 2] == '\r' && s[i + 3] == '\n') { hdrEnd = i; break; }
  size_t nl = strlen(name), ls = 0;
  while (ls < hdrEnd) {
    size_t le = ls; while (le < hdrEnd && s[le] != '\r') le++;
    if (le - ls > nl && s[ls + nl] == ':' && ciStarts(s + ls, le - ls, name)) {
      size_t v = ls + nl + 1; while (v < le && (s[v] == ' ' || s[v] == '\t')) v++;
      size_t n = le - v; if (n >= cap) n = cap - 1;
      memcpy(out, s + v, n); out[n] = 0;
      return true;
    }
    ls = le + 2;
  }
  return false;
}

// Komplette Antwort auswerten: Statuscode zurueck, Body an den Pufferanfang (chunked wird zusammengesetzt)
static inline int parseResponse(uint8_t* buf, size_t len, size_t* bodyLen) {
  *bodyLen = 0;
  const char* s = (const char*)buf;
  size_t hdrEnd = 0; bool found = false;
  for (size_t i = 0; i + 3 < len; i++)
    if (s[i] == '\r' && s[i + 1] == '\n' && s[i + 2] == '\r' && s[i + 3] == '\n') { hdrEnd = i; found = true; break; }
  if (!found || len < 12 || !ciStarts(s, len, "http/")) return -1;
  size_t sp = 0; while (sp < hdrEnd && s[sp] != ' ') sp++;
  int code = 0, digits = 0;
  for (size_t i = sp + 1; i < hdrEnd && s[i] >= '0' && s[i] <= '9' && digits < 3; i++, digits++) code = code * 10 + (s[i] - '0');
  if (digits != 3) return -1;
  bool chunked = false;
  for (size_t ls = 0; ls < hdrEnd;) {
    size_t le = ls; while (le < hdrEnd && s[le] != '\r') le++;
    if (ciStarts(s + ls, le - ls, "transfer-encoding:") && ciContains(s + ls, le - ls, "chunked")) chunked = true;
    ls = le + 2;
  }
  size_t pos = hdrEnd + 4;
  if (!chunked) { size_t n = len - pos; memmove(buf, buf + pos, n); *bodyLen = n; return code; }
  size_t out = 0;
  while (pos < len) {
    size_t size = 0; bool any = false;
    while (pos < len) {
      char c = s[pos]; int v;
      if (c >= '0' && c <= '9') v = c - '0'; else if (c >= 'a' && c <= 'f') v = c - 'a' + 10; else if (c >= 'A' && c <= 'F') v = c - 'A' + 10; else break;
      size = size * 16 + v; any = true; pos++;
    }
    if (!any) return -1;
    while (pos + 1 < len && !(s[pos] == '\r' && s[pos + 1] == '\n')) pos++;
    pos += 2;
    if (size == 0) break;
    if (pos + size > len) size = len - pos;
    memmove(buf + out, buf + pos, size);
    out += size; pos += size + 2;
  }
  *bodyLen = out;
  return code;
}

// "http(s)://host/pfad" zerlegen
static inline bool splitUrl(const char* url, char* host, size_t hostCap, const char** path, bool* tls) {
  const char* p = url;
  *tls = false;
  if (!strncmp(p, "https://", 8)) { p += 8; *tls = true; }
  else if (!strncmp(p, "http://", 7)) p += 7;
  const char* slash = strchr(p, '/');
  size_t hl = slash ? (size_t)(slash - p) : strlen(p);
  if (hl == 0 || hl >= hostCap) return false;
  memcpy(host, p, hl); host[hl] = 0;
  *path = slash ? slash : "/";
  return true;
}

// GET ueber einen frischen Client (WiFiClient oder NetworkClientSecure). Antwort -> buf (cap Bytes),
// danach steht der Body am Pufferanfang (bodyLen). Rueckgabe: HTTP-Status oder <0 bei Fehler.
static inline int get(Client& c, const char* host, uint16_t port, const char* path,
                      uint8_t* buf, size_t cap, size_t& bodyLen, const char* userAgent = "WLED-Wetter",
                      bool http11 = false) {   // http11: fuer Server, die HTTP/1.0 ablehnen (426); Antwort evtl. chunked
  bodyLen = 0;
  if (!buf || cap < 64) return -9;
  if (!c.connect(host, port)) return -2;
  char req[900];
  int rl = snprintf(req, sizeof(req),
    "GET %s HTTP/1.%c\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
    path, http11 ? '1' : '0', host, userAgent);
  if (rl <= 0 || rl >= (int)sizeof(req)) { c.stop(); return -3; }
  if (c.write((const uint8_t*)req, rl) != (size_t)rl) { c.stop(); return -4; }

  size_t n = 0, scan = 0, hdrEnd = 0; long need = -1; bool hdr = false, overflow = false;
  uint32_t last = millis();
  while (millis() - last < 15000) {
    int a = c.available();
    if (a > 0) {
      size_t room = cap - n;
      if (room == 0) { overflow = true; break; }
      size_t want = (size_t)a < 2048 ? (size_t)a : 2048;
      if (want > room) want = room;
      int r = c.read(buf + n, want);
      if (r > 0) { n += r; last = millis(); }
      if (!hdr) {
        for (size_t i = scan; i + 3 < n; i++)
          if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hdr = true; hdrEnd = i + 4;
            char cl[16];
            if (findHeader(buf, n, "Content-Length", cl, sizeof(cl))) need = atol(cl);
            break;
          }
        scan = n > 3 ? n - 3 : 0;
      }
      if (hdr && need >= 0 && n >= hdrEnd + (size_t)need) break;
      vTaskDelay(1);
    } else {
      if (!c.connected()) break;
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
  c.stop();
  if (overflow) return -5;
  if (n == 0) return -6;
  size_t bl = 0;
  int st = parseResponse(buf, n, &bl);
  if (st < 0) return -7;
  bodyLen = bl;
  return st;
}

}  // namespace umf
