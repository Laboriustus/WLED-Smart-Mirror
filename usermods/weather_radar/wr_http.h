#pragma once
// ============================================================================
//  wr_http.h - HTTP-Antwort auswerten (Status, Header, chunked-Body) ohne Abhaengigkeiten
//  Wird vom eigenen mbedTLS-Client benutzt, der die komplette Antwort bis zum
//  Verbindungsende in einen Puffer liest ("Connection: close").
// ============================================================================
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace wr {
namespace http {

static inline char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

// Beginnt p (Laenge n) case-insensitiv mit lit?
static inline bool ciStarts(const char* p, size_t n, const char* lit) {
  size_t l = strlen(lit);
  if (n < l) return false;
  for (size_t i = 0; i < l; i++) if (lc(p[i]) != lc(lit[i])) return false;
  return true;
}

// Enthaelt p (Laenge n) case-insensitiv das Wort w?
static inline bool ciContains(const char* p, size_t n, const char* w) {
  size_t l = strlen(w);
  for (size_t i = 0; i + l <= n; i++) if (ciStarts(p + i, n - i, w)) return true;
  return false;
}

// Liest den Wert eines Headers (z.B. "Date") aus der kompletten Antwort. false, wenn nicht vorhanden.
// Muss VOR parseResponse() aufgerufen werden (dieses verschiebt den Body ueber die Header).
inline bool findHeader(const uint8_t* buf, size_t len, const char* name, char* out, size_t cap) {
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

// buf: komplette Antwort (len Bytes). Rueckgabe: HTTP-Statuscode oder -1 bei Formatfehler.
// Der Body wird an den Anfang von buf verschoben (chunked wird dabei zusammengesetzt), *bodyLen = Laenge.
inline int parseResponse(uint8_t* buf, size_t len, size_t* bodyLen) {
  *bodyLen = 0;
  const char* s = (const char*)buf;
  size_t hdrEnd = 0; bool found = false;
  for (size_t i = 0; i + 3 < len; i++)
    if (s[i] == '\r' && s[i + 1] == '\n' && s[i + 2] == '\r' && s[i + 3] == '\n') { hdrEnd = i; found = true; break; }
  if (!found || len < 12 || !ciStarts(s, len, "http/")) return -1;

  // Statuszeile: "HTTP/1.1 200 OK"
  size_t sp = 0; while (sp < hdrEnd && s[sp] != ' ') sp++;
  int code = 0, digits = 0;
  for (size_t i = sp + 1; i < hdrEnd && s[i] >= '0' && s[i] <= '9' && digits < 3; i++, digits++) code = code * 10 + (s[i] - '0');
  if (digits != 3) return -1;

  // Header-Zeilen durchsuchen
  bool chunked = false;
  size_t ls = 0;
  while (ls < hdrEnd) {
    size_t le = ls; while (le < hdrEnd && s[le] != '\r') le++;
    if (ciStarts(s + ls, le - ls, "transfer-encoding:") && ciContains(s + ls, le - ls, "chunked")) chunked = true;
    ls = le + 2;
  }

  size_t pos = hdrEnd + 4;
  if (!chunked) {
    size_t n = len - pos;
    memmove(buf, buf + pos, n);
    *bodyLen = n;
    return code;
  }
  // chunked: <hex-groesse>[;ext]\r\n<daten>\r\n ... 0\r\n\r\n   (Daten wandern in-place nach vorne)
  size_t out = 0;
  while (pos < len) {
    size_t size = 0; bool any = false;
    while (pos < len) {
      char c = s[pos]; int v;
      if (c >= '0' && c <= '9') v = c - '0'; else if (c >= 'a' && c <= 'f') v = c - 'a' + 10; else if (c >= 'A' && c <= 'F') v = c - 'A' + 10; else break;
      size = size * 16 + v; any = true; pos++;
    }
    if (!any) return -1;
    while (pos + 1 < len && !(s[pos] == '\r' && s[pos + 1] == '\n')) pos++;   // Chunk-Erweiterung ueberspringen
    pos += 2;
    if (size == 0) break;
    if (pos + size > len) size = len - pos;                                    // abgeschnitten: Rest uebernehmen
    memmove(buf + out, buf + pos, size);
    out += size; pos += size + 2;
  }
  *bodyLen = out;
  return code;
}

}  // namespace http
}  // namespace wr
