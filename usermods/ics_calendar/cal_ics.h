#pragma once
// ============================================================================
//  cal_ics.h - iCalendar-Parser (RFC 5545) fuer den Usermod "Kalender", ohne WLED-Abhaengigkeiten
//
//  - arbeitet im Durchlauf (Streaming): die ICS-Datei wird nie komplett gespeichert, nur Zeile
//    fuer Zeile ausgewertet -> auch mehrere MB grosse Google-Kalender gehen
//  - behaelt nur Termine, die in das Zeitfenster [winS, winE) fallen (max. MAXE, die fruehesten)
//  - Zeiten: alle Ergebnisse in "L" = deutsche Ortszeit (MEZ/MESZ) als Sekunden seit 1970
//  - Zeitzonen: TZID wird ueber eine kleine Tabelle erkannt (Europa, USA, einige Asien);
//    unbekannte Zonen und Zeiten ohne Zone gelten als deutsche Ortszeit
//  - Wiederholungen (RRULE): DAILY/WEEKLY/MONTHLY/YEARLY mit INTERVAL, COUNT, UNTIL, BYDAY
//    (auch "2MO", "-1FR"), BYMONTHDAY, BYMONTH, BYSETPOS (ein Wert), WKST;
//    EXDATE (ausgelassene Termine) und RECURRENCE-ID (einzeln verschobene/geaenderte Termine)
//  - STATUS:CANCELLED wird ausgeblendet, Erinnerungen (VALARM) werden uebersprungen
// ============================================================================
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

namespace cal {

constexpr int MAXCAL = 3;      // Kalender-Links
constexpr int MAXE   = 64;     // gemerkte Termine im Zeitfenster

struct Ev {
  int64_t  s = 0, e = 0;       // Beginn/Ende (L); ganztaegig: Mitternacht .. Mitternacht
  uint32_t uid = 0;            // Hash der UID
  uint8_t  cal = 0;            // Index des Kalenders (Farbe)
  bool     allDay = false;
  bool     rule = false;       // aus einer Wiederholung erzeugt
  char     title[48] = "";     // fertig fuer die Anzeige (Grossbuchstaben, ohne Umlaute)
};

// ------------------------------------------------------------ Kalenderrechnung
inline int64_t floorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
inline int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
inline void civilFromDays(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)(yoe + era * 400 + (m <= 2));
}
inline int weekday(int64_t days) { return (int)(((days + 3) % 7 + 7) % 7); }        // 0 = Montag
inline int daysInMonth(int y, int m) {
  static const uint8_t D[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2) return ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : 28;
  return D[(m - 1) % 12];
}
// n-ter Wochentag (wd: 0 = Mo) im Monat, n < 0 von hinten; 0, wenn es ihn nicht gibt
inline int nthWeekday(int y, int m, int wd, int n) {
  int dim = daysInMonth(y, m);
  if (n > 0) {
    int first = weekday(daysFromCivil(y, m, 1));
    int d = 1 + (wd - first + 7) % 7 + (n - 1) * 7;
    return d <= dim ? d : 0;
  }
  int last = weekday(daysFromCivil(y, m, dim));
  int d = dim - (last - wd + 7) % 7 + (n + 1) * 7;
  return d >= 1 ? d : 0;
}
inline int64_t lastSunday(int y, int m) { int64_t d = daysFromCivil(y, m, daysInMonth(y, m)); return d - (weekday(d) + 1) % 7; }
inline bool euDst(int64_t utc) {
  int y, m, d; civilFromDays(floorDiv(utc, 86400), y, m, d);
  return utc >= lastSunday(y, 3) * 86400 + 3600 && utc < lastSunday(y, 10) * 86400 + 3600;
}
inline bool usDst(int64_t utc, int stdOffSec) {
  int64_t loc = utc + stdOffSec;
  int y, m, d; civilFromDays(floorDiv(loc, 86400), y, m, d);
  int64_t a = daysFromCivil(y, 3, nthWeekday(y, 3, 6, 2)) * 86400 + 7200;    // 2. So. im Maerz, 2:00
  int64_t b = daysFromCivil(y, 11, nthWeekday(y, 11, 6, 1)) * 86400 + 3600;  // 1. So. im Nov., 2:00 Sommerzeit
  return loc >= a && loc < b;
}
// UTC -> deutsche Ortszeit (MEZ/MESZ)
inline int64_t germanLocal(int64_t utc) { return utc + (euDst(utc) ? 7200 : 3600); }

// ------------------------------------------------------------ Zeitzonen
enum : uint8_t { Z_LOCAL, Z_UTC, Z_EU, Z_FIXED, Z_US };
struct Zone { uint8_t kind = Z_LOCAL; int16_t off = 0; };    // off: Standardversatz in Minuten

inline Zone zoneFor(const char* tz) {
  Zone z;
  if (!tz || !*tz) return z;
  struct M { const char* k; uint8_t kind; int16_t off; };
  static const M T[] = {
    {"London", Z_EU, 0}, {"Dublin", Z_EU, 0}, {"Lisbon", Z_EU, 0}, {"Canary", Z_EU, 0}, {"Faroe", Z_EU, 0},
    {"Madeira", Z_EU, 0}, {"GMT Standard", Z_EU, 0},
    {"Athens", Z_EU, 120}, {"Bucharest", Z_EU, 120}, {"Helsinki", Z_EU, 120}, {"Kiev", Z_EU, 120}, {"Kyiv", Z_EU, 120},
    {"Riga", Z_EU, 120}, {"Sofia", Z_EU, 120}, {"Tallinn", Z_EU, 120}, {"Vilnius", Z_EU, 120}, {"Nicosia", Z_EU, 120},
    {"Chisinau", Z_EU, 120}, {"FLE Standard", Z_EU, 120}, {"GTB Standard", Z_EU, 120},
    {"Moscow", Z_FIXED, 180}, {"Istanbul", Z_FIXED, 180}, {"Minsk", Z_FIXED, 180}, {"Dubai", Z_FIXED, 240},
    {"Kolkata", Z_FIXED, 330}, {"Calcutta", Z_FIXED, 330}, {"Bangkok", Z_FIXED, 420}, {"Shanghai", Z_FIXED, 480},
    {"Hong_Kong", Z_FIXED, 480}, {"Singapore", Z_FIXED, 480}, {"Taipei", Z_FIXED, 480}, {"Tokyo", Z_FIXED, 540},
    {"Seoul", Z_FIXED, 540}, {"Phoenix", Z_FIXED, -420}, {"Honolulu", Z_FIXED, -600},
    {"New_York", Z_US, -300}, {"Toronto", Z_US, -300}, {"Detroit", Z_US, -300}, {"Eastern", Z_US, -300},
    {"Chicago", Z_US, -360}, {"Central Standard", Z_US, -360}, {"Denver", Z_US, -420}, {"Mountain", Z_US, -420},
    {"Los_Angeles", Z_US, -480}, {"Vancouver", Z_US, -480}, {"Pacific", Z_US, -480}, {"Anchorage", Z_US, -540},
    {"UTC", Z_UTC, 0}, {"GMT", Z_UTC, 0}, {"Zulu", Z_UTC, 0}, {"Universal", Z_UTC, 0},
  };
  for (const M& m : T) if (strstr(tz, m.k)) { z.kind = m.kind; z.off = m.off; return z; }
  return z;                                                  // Berlin, Paris, Wien, ... und Unbekanntes
}
// Wanduhrzeit (Sekunden) in Zone z -> L
inline int64_t civilToL(int64_t c, Zone z) {
  int64_t utc;
  switch (z.kind) {
    case Z_LOCAL: return c;
    case Z_UTC:   utc = c; break;
    case Z_EU:    utc = c - z.off * 60; if (euDst(utc - 3600)) utc -= 3600; break;
    case Z_US:    utc = c - z.off * 60; if (usDst(utc - 3600, z.off * 60)) utc -= 3600; break;
    default:      utc = c - z.off * 60; break;
  }
  return germanLocal(utc);
}

// "20261213", "20261213T093000", "20261213T093000Z"
struct DT { int64_t civ = 0; bool date = false, utc = false, ok = false; };
inline int num(const char* p, int n) { int v = 0; for (int i = 0; i < n; i++) { if (p[i] < '0' || p[i] > '9') return -1; v = v * 10 + (p[i] - '0'); } return v; }
inline DT parseDT(const char* v) {
  DT r;
  if (strlen(v) < 8) return r;
  int y = num(v, 4), m = num(v + 4, 2), d = num(v + 6, 2);
  if (y < 0) return r;
  if (m < 1 || m > 12 || d < 1 || d > 31) return r;
  int64_t days = daysFromCivil(y, m, d);
  if (v[8] != 'T') { r.date = true; r.civ = days * 86400; r.ok = true; return r; }
  int hh = num(v + 9, 2), mm = num(v + 11, 2), ss = num(v + 13, 2);
  if (hh < 0 || mm < 0 || ss < 0) return r;
  r.civ = days * 86400 + hh * 3600 + mm * 60 + ss;
  r.utc = v[15] == 'Z';
  r.ok = true;
  return r;
}
// "P1D", "PT1H30M", "-PT15M", "P2W"
inline int64_t parseDuration(const char* s) {
  int sign = 1; if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
  if (*s++ != 'P') return 0;
  int64_t t = 0, n = 0;
  for (; *s; s++) {
    if (*s >= '0' && *s <= '9') { n = n * 10 + (*s - '0'); continue; }
    switch (*s) { case 'W': t += n * 604800; break; case 'D': t += n * 86400; break; case 'H': t += n * 3600; break;
                  case 'M': t += n * 60; break; case 'S': t += n; break; default: break; }
    n = 0;
  }
  return sign * t;
}

// ------------------------------------------------------------ Text fuer die Anzeige
// UTF-8 -> Grossbuchstaben ohne Umlaute (AE/OE/UE/SS), nur Zeichen, die der 3x5-Font kennt
inline void toDisp(const char* s, char* out, size_t cap) {
  size_t k = 0;
  auto put = [&](char c) {
    if (k + 1 >= cap) return;
    if (c == ' ' && (k == 0 || out[k - 1] == ' ')) return;
    out[k++] = c;
  };
  for (const uint8_t* p = (const uint8_t*)s; p && *p; p++) {
    uint8_t c = *p;
    if (c < 0x80) {
      if (c >= 'a' && c <= 'z') c -= 32;
      if (c == '"') c = '\'';
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-.:%+/(),'&>!?#*=", c)) put((char)c);
      else put(' ');
      continue;
    }
    if (c == 0xC3 && p[1]) {
      uint8_t d = *++p;
      switch (d) {
        case 0xA4: case 0x84: put('A'); put('E'); break;
        case 0xB6: case 0x96: put('O'); put('E'); break;
        case 0xBC: case 0x9C: put('U'); put('E'); break;
        case 0x9F: put('S'); put('S'); break;
        case 0xA0: case 0xA1: case 0xA2: case 0x80: case 0x81: case 0x82: put('A'); break;
        case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0x88: case 0x89: case 0x8A: case 0x8B: put('E'); break;
        case 0xA7: case 0x87: put('C'); break;
        case 0xAE: case 0xAF: case 0x8E: case 0x8F: put('I'); break;
        case 0xB4: case 0xB3: case 0x94: case 0x93: put('O'); break;
        case 0xBB: case 0xB9: case 0x9B: case 0x99: put('U'); break;
        case 0xB1: case 0x91: put('N'); break;
        default: break;
      }
      continue;
    }
    if (c == 0xE2 && p[1] == 0x80 && (p[2] == 0x93 || p[2] == 0x94)) { put('-'); p += 2; continue; }   // Gedankenstrich
    while (p[1] && (p[1] & 0xC0) == 0x80) p++;                     // sonstige Zeichen (Emoji ...) auslassen
  }
  while (k && out[k - 1] == ' ') k--;
  out[k] = 0;
}

// ICS-Textwert entschluesseln: \n \, \; \\ (in place)
inline void unescape(char* s) {
  char* o = s;
  for (char* p = s; *p; p++) {
    if (*p == '\\' && p[1]) { p++; *o++ = (*p == 'n' || *p == 'N') ? ' ' : *p; }
    else *o++ = *p;
  }
  *o = 0;
}

inline uint32_t fnv(const char* s) { uint32_t h = 2166136261u; for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; } return h; }

// ============================================================================
class Parser {
 public:
  Ev      occ[MAXE];
  int     nOcc = 0;
  char    calName[MAXCAL][32];
  bool    sawCal[MAXCAL];       // "BEGIN:VCALENDAR" gesehen (sonst war es keine ICS-Datei)
  int64_t winS = 0, winE = 0;

  void reset(int64_t s, int64_t e) {
    winS = s; winE = e; nOcc = 0;
    for (int i = 0; i < MAXCAL; i++) { calName[i][0] = 0; sawCal[i] = false; }
  }
  void beginCal(uint8_t c) {
    cal = c; len = 0; nl = false; inEv = inAlarm = false; nOvr = 0;
    calName[c][0] = 0; sawCal[c] = false;
  }
  void feed(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
      char c = (char)p[i];
      if (c == '\r') continue;
      if (nl) {
        nl = false;
        if (c == ' ' || c == '\t') continue;                 // gefaltete Zeile geht weiter
        processLine(); len = 0;
      }
      if (c == '\n') { nl = true; continue; }
      if (len < LCAP - 1) line[len++] = c;
    }
  }
  void endCal() {
    if (len) { processLine(); len = 0; }
    nl = false;
    // einzeln geaenderte Termine ersetzen den urspruenglichen Termin der Serie
    for (int k = 0; k < nOvr; k++)
      for (int i = 0; i < nOcc;) {
        if (occ[i].rule && occ[i].cal == cal && occ[i].uid == ovr[k].uid && occ[i].s == ovr[k].l) removeAt(i);
        else i++;
      }
    nOvr = 0;
  }
  void dropCal(uint8_t c) { for (int i = 0; i < nOcc;) if (occ[i].cal == c) removeAt(i); else i++; }

  void add(const Ev& e) {
    for (int i = 0; i < nOcc; i++)                           // doppelte Eintraege
      if (occ[i].uid == e.uid && occ[i].s == e.s && occ[i].cal == e.cal && occ[i].rule == e.rule) return;
    int pos = nOcc;
    while (pos > 0 && occ[pos - 1].s > e.s) pos--;
    if (nOcc == MAXE) { if (pos >= MAXE) return; nOcc--; }   // voll: spaetesten Termin verwerfen
    memmove(&occ[pos + 1], &occ[pos], (size_t)(nOcc - pos) * sizeof(Ev));
    occ[pos] = e; nOcc++;
  }

 private:
  static constexpr int LCAP = 1024, MAXEX = 32, MAXO = 48;
  char    line[LCAP];
  int     len = 0;
  bool    nl = false, inEv = false, inAlarm = false;
  uint8_t cal = 0;

  struct Cur {
    DT start, end; Zone sz, ez; bool hasEnd = false, hasDur = false, cancelled = false, hasRec = false;
    int64_t dur = 0, recL = 0; uint32_t uid = 0;
    char summary[48]; char rrule[200];
    int64_t ex[MAXEX]; int nEx = 0;
  } cur;
  struct Ovr { uint32_t uid; int64_t l; } ovr[MAXO];
  int nOvr = 0;

  struct RR {
    uint8_t freq = 0; int interval = 1; long count = -1; bool hasUntil = false; int64_t untilL = 0;
    int nBd = 0; int8_t bdWd[14], bdOrd[14]; int nMd = 0; int8_t md[10]; uint16_t months = 0; int wkst = 0; int setpos = 0;
  };

  void removeAt(int i) { memmove(&occ[i], &occ[i + 1], (size_t)(nOcc - i - 1) * sizeof(Ev)); nOcc--; }
  static bool ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) return false; }
    return *a == *b;
  }
  // Parameter (z. B. TZID) aus "TZID=Europe/Berlin;VALUE=DATE" holen
  static bool param(const char* ps, const char* name, char* out, size_t cap) {
    out[0] = 0;
    if (!ps) return false;
    size_t nl = strlen(name);
    const char* p = ps;
    while (*p) {
      if (!strncasecmp(p, name, nl) && p[nl] == '=') {
        p += nl + 1;
        bool q = *p == '"'; if (q) p++;
        size_t k = 0;
        while (*p && (q ? *p != '"' : *p != ';') && k + 1 < cap) out[k++] = *p++;
        out[k] = 0;
        return true;
      }
      bool q = false;                                        // zum naechsten Parameter
      while (*p && (q || *p != ';')) { if (*p == '"') q = !q; p++; }
      if (*p == ';') p++;
    }
    return false;
  }
  static DT dtWithParams(const char* ps, const char* v, Zone& z) {
    char tz[64]; param(ps, "TZID", tz, sizeof tz);
    char vt[12]; param(ps, "VALUE", vt, sizeof vt);
    DT d = parseDT(v);
    if (vt[0] && ieq(vt, "DATE") && d.ok && !d.date) { d.date = true; d.civ -= d.civ % 86400; }
    z = d.utc ? Zone{Z_UTC, 0} : zoneFor(tz);
    return d;
  }
  static int64_t toL(const DT& d, Zone z) { return d.date ? d.civ : civilToL(d.civ, z); }

  void processLine() {
    line[len] = 0;
    char* v = nullptr; bool q = false;
    for (char* p = line; *p; p++) { if (*p == '"') q = !q; else if (*p == ':' && !q) { *p = 0; v = p + 1; break; } }
    if (!v) return;
    char* ps = strchr(line, ';');
    if (ps) *ps++ = 0;
    for (char* p = line; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    const char* n = line;

    if (!strcmp(n, "BEGIN")) {
      if (ieq(v, "VCALENDAR")) sawCal[cal] = true;
      else if (ieq(v, "VEVENT")) { cur = Cur(); cur.summary[0] = 0; cur.rrule[0] = 0; inEv = true; inAlarm = false; }
      else if (inEv) inAlarm = true;                          // VALARM o. ae. im Termin
      return;
    }
    if (!strcmp(n, "END")) {
      if (ieq(v, "VEVENT")) { if (inEv) finishEv(); inEv = inAlarm = false; }
      else if (inEv) inAlarm = false;
      return;
    }
    if (!inEv) {
      if (!strcmp(n, "X-WR-CALNAME") && !calName[cal][0]) { unescape(v); toDisp(v, calName[cal], sizeof calName[cal]); }
      return;
    }
    if (inAlarm) return;

    if (!strcmp(n, "DTSTART"))      cur.start = dtWithParams(ps, v, cur.sz);
    else if (!strcmp(n, "DTEND"))   { cur.end = dtWithParams(ps, v, cur.ez); cur.hasEnd = cur.end.ok; }
    else if (!strcmp(n, "DURATION")) { cur.dur = parseDuration(v); cur.hasDur = true; }
    else if (!strcmp(n, "SUMMARY")) { unescape(v); toDisp(v, cur.summary, sizeof cur.summary); }
    else if (!strcmp(n, "UID"))     cur.uid = fnv(v);
    else if (!strcmp(n, "STATUS"))  cur.cancelled = ieq(v, "CANCELLED");
    else if (!strcmp(n, "RRULE"))   snprintf(cur.rrule, sizeof cur.rrule, "%s", v);
    else if (!strcmp(n, "RECURRENCE-ID")) {
      Zone z; DT d = dtWithParams(ps, v, z);
      if (d.ok) { cur.hasRec = true; cur.recL = toL(d, z); }
    } else if (!strcmp(n, "EXDATE")) {
      char* s = v;
      while (s && *s && cur.nEx < MAXEX) {
        char* c = strchr(s, ','); if (c) *c = 0;
        Zone z; DT d = dtWithParams(ps, s, z);
        if (d.ok) cur.ex[cur.nEx++] = toL(d, z);
        s = c ? c + 1 : nullptr;
      }
    }
  }

  bool inWin(const Ev& e) const { return e.s < winE && (e.e > winS || (e.e == e.s && e.s >= winS)); }

  void finishEv() {
    if (!cur.start.ok) return;
    bool allDay = cur.start.date;
    int64_t sL = toL(cur.start, cur.sz), dur;
    if (cur.hasEnd)      dur = toL(cur.end, cur.ez) - sL;
    else if (cur.hasDur) dur = cur.dur;
    else                 dur = allDay ? 86400 : 0;
    if (dur < 0) dur = 0;
    if (cur.hasRec && nOvr < MAXO) ovr[nOvr++] = {cur.uid, cur.recL};
    if (cur.cancelled) return;
    Ev e;
    e.uid = cur.uid; e.cal = cal; e.allDay = allDay;
    snprintf(e.title, sizeof e.title, "%s", cur.summary);
    if (cur.rrule[0] && !cur.hasRec) { expand(e, dur, allDay); return; }
    e.s = sL; e.e = sL + dur;
    if (inWin(e)) add(e);
  }

  static int wdCode(const char* p) {
    static const char* const W[7] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    for (int i = 0; i < 7; i++) if (p[0] == W[i][0] && p[1] == W[i][1]) return i;
    return -1;
  }
  bool parseRule(RR& r) {
    char buf[200]; snprintf(buf, sizeof buf, "%s", cur.rrule);
    for (char* p = buf; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    char* save = nullptr;
    for (char* t = strtok_r(buf, ";", &save); t; t = strtok_r(nullptr, ";", &save)) {
      char* v = strchr(t, '='); if (!v) continue; *v++ = 0;
      if (!strcmp(t, "FREQ")) r.freq = !strcmp(v, "DAILY") ? 1 : !strcmp(v, "WEEKLY") ? 2 : !strcmp(v, "MONTHLY") ? 3 : !strcmp(v, "YEARLY") ? 4 : 0;
      else if (!strcmp(t, "INTERVAL")) { r.interval = atoi(v); if (r.interval < 1) r.interval = 1; }
      else if (!strcmp(t, "COUNT")) r.count = atol(v);
      else if (!strcmp(t, "UNTIL")) {
        DT d = parseDT(v);
        if (d.ok) { r.hasUntil = true; r.untilL = d.date ? d.civ + 86399 : (d.utc ? germanLocal(d.civ) : civilToL(d.civ, cur.sz)); }
      } else if (!strcmp(t, "WKST")) { int w = wdCode(v); if (w >= 0) r.wkst = w; }
      else if (!strcmp(t, "BYSETPOS")) r.setpos = atoi(v);
      else if (!strcmp(t, "BYMONTH")) { for (char* s = v; s && *s; ) { int m = atoi(s); if (m >= 1 && m <= 12) r.months |= 1 << m; s = strchr(s, ','); if (s) s++; } }
      else if (!strcmp(t, "BYMONTHDAY")) { for (char* s = v; s && *s && r.nMd < 10; ) { int d = atoi(s); if (d) r.md[r.nMd++] = (int8_t)d; s = strchr(s, ','); if (s) s++; } }
      else if (!strcmp(t, "BYDAY")) {
        for (char* s = v; s && *s && r.nBd < 14; ) {
          char* e = strchr(s, ',');
          int o = 0, sign = 1; char* p = s;
          if (*p == '+') p++; else if (*p == '-') { sign = -1; p++; }
          while (*p >= '0' && *p <= '9') o = o * 10 + (*p++ - '0');
          int w = wdCode(p);
          if (w >= 0) { r.bdWd[r.nBd] = (int8_t)w; r.bdOrd[r.nBd] = (int8_t)(sign * o); r.nBd++; }
          s = e ? e + 1 : nullptr;
        }
      }
    }
    return r.freq != 0;
  }

  static bool hasWd(const RR& r, int wd) { for (int i = 0; i < r.nBd; i++) if (r.bdWd[i] == wd) return true; return false; }
  static void sortU(int* a, int& n) {
    for (int i = 1; i < n; i++) { int x = a[i], j = i - 1; while (j >= 0 && a[j] > x) { a[j + 1] = a[j]; j--; } a[j + 1] = x; }
    int k = 0; for (int i = 0; i < n; i++) if (!k || a[k - 1] != a[i]) a[k++] = a[i];
    n = k;
  }
  // Tage eines Monats, die zur Regel passen (sortiert)
  static int monthCands(int y, int m, const RR& r, int dDef, int* out) {
    int dim = daysInMonth(y, m), n = 0;
    if (r.nMd) {
      for (int i = 0; i < r.nMd; i++) {
        int d = r.md[i] > 0 ? r.md[i] : dim + r.md[i] + 1;
        if (d >= 1 && d <= dim && (!r.nBd || hasWd(r, weekday(daysFromCivil(y, m, d))))) out[n++] = d;
      }
    } else if (r.nBd) {
      for (int i = 0; i < r.nBd; i++) {
        if (r.bdOrd[i] == 0) {
          int first = nthWeekday(y, m, r.bdWd[i], 1);
          for (int d = first; d >= 1 && d <= dim && n < 40; d += 7) out[n++] = d;
        } else { int d = nthWeekday(y, m, r.bdWd[i], r.bdOrd[i]); if (d && n < 40) out[n++] = d; }
      }
    } else if (dDef <= dim) out[n++] = dDef;
    sortU(out, n);
    if (r.setpos && n) {
      int i = r.setpos > 0 ? r.setpos - 1 : n + r.setpos;
      if (i >= 0 && i < n) { out[0] = out[i]; n = 1; } else n = 0;
    }
    return n;
  }

  void expand(Ev e, int64_t dur, bool allDay) {
    RR r;
    if (!parseRule(r)) { e.s = toL(cur.start, cur.sz); e.e = e.s + dur; if (inWin(e)) add(e); return; }
    const Zone z = cur.sz;
    const int64_t sCiv = cur.start.civ;
    const int64_t day0 = floorDiv(sCiv, 86400), tod = sCiv - day0 * 86400;
    int y0, m0, d0; civilFromDays(day0, y0, m0, d0);
    const int64_t endDay = floorDiv(winE - 1, 86400);
    const int64_t fromDay = floorDiv(winS, 86400) - dur / 86400 - 2;   // ab hier koennen Termine ins Fenster reichen
    const bool skip = r.count < 0;                                     // ohne COUNT darf vorgespult werden
    long produced = 0; bool stop = false;

    auto emit = [&](int64_t day) {
      if (stop || day < day0) return;
      int64_t civ = day * 86400 + tod;
      int64_t L = allDay ? civ : civilToL(civ, z);
      if (r.hasUntil && L > r.untilL) { stop = true; return; }
      if (r.count >= 0 && produced >= r.count) { stop = true; return; }
      produced++;
      if (L >= winE) { stop = true; return; }
      for (int i = 0; i < cur.nEx; i++) if (cur.ex[i] == L) return;
      e.s = L; e.e = L + dur; e.rule = true;
      if (inWin(e)) add(e);
    };
    auto monthOk = [&](int64_t day) { if (!r.months) return true; int y, m, d; civilFromDays(day, y, m, d); return (r.months >> m & 1) != 0; };

    if (r.freq == 1) {                                                 // taeglich
      int64_t k = (skip && fromDay > day0) ? (fromDay - day0) / r.interval : 0;
      for (int it = 0; !stop && it < 20000; it++, k++) {
        int64_t day = day0 + k * r.interval;
        if (day > endDay) break;
        if (!monthOk(day) || (r.nBd && !hasWd(r, weekday(day)))) continue;
        if (r.nMd) { int y, m, d; civilFromDays(day, y, m, d); int dim = daysInMonth(y, m); bool ok = false;
                     for (int i = 0; i < r.nMd; i++) if ((r.md[i] > 0 ? r.md[i] : dim + r.md[i] + 1) == d) ok = true;
                     if (!ok) continue; }
        emit(day);
      }
    } else if (r.freq == 2) {                                          // woechentlich
      int64_t ws0 = day0 - (weekday(day0) - r.wkst + 7) % 7;
      int offs[7], no = 0;
      for (int o = 0; o < 7; o++) {
        int wd = (r.wkst + o) % 7;
        if (r.nBd ? hasWd(r, wd) : wd == weekday(day0)) offs[no++] = o;
      }
      int64_t step = 7LL * r.interval;
      int64_t k = (skip && fromDay > ws0) ? (fromDay - ws0) / step : 0;
      for (int it = 0; !stop && it < 10000; it++, k++) {
        int64_t ws = ws0 + k * step;
        if (ws > endDay) break;
        for (int i = 0; i < no && !stop; i++) { int64_t day = ws + offs[i]; if (monthOk(day)) emit(day); }
      }
    } else if (r.freq == 3) {                                          // monatlich
      int64_t mi0 = (int64_t)y0 * 12 + (m0 - 1), k = 0;
      if (skip) { int fy, fm, fd; civilFromDays(fromDay, fy, fm, fd); int64_t fmi = (int64_t)fy * 12 + fm - 1; if (fmi > mi0) k = (fmi - mi0) / r.interval; }
      int cand[40];
      for (int it = 0; !stop && it < 3000; it++, k++) {
        int64_t mi = mi0 + k * r.interval; int y = (int)(mi / 12), m = (int)(mi % 12) + 1;
        if (daysFromCivil(y, m, 1) > endDay) break;
        if (r.months && !(r.months >> m & 1)) continue;
        int nc = monthCands(y, m, r, d0, cand);
        for (int i = 0; i < nc && !stop; i++) emit(daysFromCivil(y, m, cand[i]));
      }
    } else {                                                           // jaehrlich
      int64_t k = 0;
      if (skip) { int fy, fm, fd; civilFromDays(fromDay, fy, fm, fd); if (fy > y0) k = (fy - y0) / r.interval; }
      int cand[40];
      for (int it = 0; !stop && it < 1000; it++, k++) {
        int y = (int)(y0 + k * r.interval);
        if (daysFromCivil(y, 1, 1) > endDay) break;
        for (int m = 1; m <= 12 && !stop; m++) {
          if (r.months ? !(r.months >> m & 1) : m != m0) continue;
          int nc = monthCands(y, m, r, d0, cand);
          for (int i = 0; i < nc && !stop; i++) emit(daysFromCivil(y, m, cand[i]));
        }
      }
    }
  }
};

}  // namespace cal
