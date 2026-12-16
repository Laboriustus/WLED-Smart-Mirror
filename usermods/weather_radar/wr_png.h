#pragma once
// ============================================================================
//  wr_png.h - kleiner PNG-Decoder ohne Abhaengigkeiten (inflate + Filter)
//  Unterstuetzt: nicht interlaced, Farbtypen 0/2/3/4/6, Tiefe 8
//  (Palette auch 1/2/4 Bit), tRNS bei Palette.  Ausgabe: RGBA8.
// ============================================================================
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace wr {
namespace png {

struct Tree { uint16_t table[16]; uint16_t trans[288]; };

struct Inf {
  const uint8_t* src; size_t n, pos;
  uint32_t tag; int bitcount;
  uint8_t* dst; size_t cap, len;
  bool err;

  int getBit() {
    if (!bitcount--) {
      if (pos >= n) { err = true; return 0; }
      tag = src[pos++]; bitcount = 7;
    }
    int b = tag & 1; tag >>= 1; return b;
  }
  uint32_t bits(int num, uint32_t base) {
    uint32_t v = 0;
    for (int i = 0; i < num; i++) v |= (uint32_t)getBit() << i;
    return v + base;
  }
  static void build(Tree& t, const uint8_t* lengths, int num) {
    uint16_t offs[16], sum = 0;
    for (int i = 0; i < 16; i++) t.table[i] = 0;
    for (int i = 0; i < num; i++) t.table[lengths[i] & 15]++;
    t.table[0] = 0;
    for (int i = 0; i < 16; i++) { offs[i] = sum; sum += t.table[i]; }
    for (int i = 0; i < num; i++) if (lengths[i]) t.trans[offs[lengths[i] & 15]++] = (uint16_t)i;
  }
  int decode(const Tree& t) {
    int sum = 0, cur = 0, l = 0;
    do {
      cur = 2 * cur + getBit(); ++l;
      if (l > 15 || err) { err = true; return 0; }
      sum += t.table[l]; cur -= t.table[l];
    } while (cur >= 0);
    if (sum + cur < 0 || sum + cur >= 288) { err = true; return 0; }
    return t.trans[sum + cur];
  }
  void block(const Tree& lt, const Tree& dt) {
    static const uint16_t lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const uint8_t  lext[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t  dext[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    for (;;) {
      int sym = decode(lt); if (err) return;
      if (sym < 256) { if (len >= cap) { err = true; return; } dst[len++] = (uint8_t)sym; }
      else if (sym == 256) return;
      else {
        sym -= 257; if (sym >= 29) { err = true; return; }
        int length = (int)bits(lext[sym], lbase[sym]);
        int ds = decode(dt); if (err || ds >= 30) { err = true; return; }
        int dist = (int)bits(dext[ds], dbase[ds]);
        if ((size_t)dist > len || len + length > cap) { err = true; return; }
        for (int i = 0; i < length; i++) { dst[len] = dst[len - dist]; len++; }
      }
    }
  }
  bool run() {
    if (n < 2) return false;
    pos = 2; bitcount = 0; len = 0; err = false;      // zlib-Header ueberspringen
    int fin;
    do {
      fin = getBit(); int type = (int)bits(2, 0);
      if (err) return false;
      if (type == 0) {
        bitcount = 0;
        if (pos + 4 > n) return false;
        size_t l = src[pos] | (src[pos + 1] << 8); pos += 4;
        if (pos + l > n || len + l > cap) return false;
        memcpy(dst + len, src + pos, l); len += l; pos += l;
      } else if (type == 1) {
        uint8_t l[288]; Tree lt, dt;
        for (int i = 0; i < 144; i++) l[i] = 8;
        for (int i = 144; i < 256; i++) l[i] = 9;
        for (int i = 256; i < 280; i++) l[i] = 7;
        for (int i = 280; i < 288; i++) l[i] = 8;
        build(lt, l, 288);
        for (int i = 0; i < 30; i++) l[i] = 5;
        build(dt, l, 30);
        block(lt, dt);
      } else if (type == 2) {
        static const uint8_t clc[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        uint8_t lens[320]; memset(lens, 0, sizeof lens);
        int hlit = (int)bits(5, 257), hdist = (int)bits(5, 1), hclen = (int)bits(4, 4);
        if (hlit > 288 || hdist > 32) return false;
        for (int i = 0; i < hclen; i++) lens[clc[i]] = (uint8_t)bits(3, 0);
        Tree code; build(code, lens, 19);
        int num = 0;
        while (num < hlit + hdist) {
          int sym = decode(code); if (err) return false;
          int prev, length;
          switch (sym) {
            case 16: if (num == 0) return false; prev = lens[num - 1]; length = 3 + (int)bits(2, 0); break;
            case 17: prev = 0; length = 3 + (int)bits(3, 0); break;
            case 18: prev = 0; length = 11 + (int)bits(7, 0); break;
            default: prev = sym; length = 1;
          }
          if (num + length > hlit + hdist) return false;
          while (length--) lens[num++] = (uint8_t)prev;
        }
        Tree lt, dt; build(lt, lens, hlit); build(dt, lens + hlit, hdist);
        block(lt, dt);
      } else return false;
    } while (!fin && !err);
    return !err;
  }
};

static inline uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

// data wird veraendert (IDAT-Chunks werden zusammengezogen).
// work: Zwischenspeicher >= h*(1+rowBytes);  rgba: Ausgabe w*h*4
inline bool decodeRGBA(uint8_t* data, size_t len, uint8_t* work, size_t workCap,
                       uint8_t* rgba, int maxW, int maxH, int* ow, int* oh) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  if (len < 33 || memcmp(data, sig, 8)) return false;
  size_t pos = 8, idat = 0;
  int w = 0, h = 0, depth = 0, ctype = -1, interlace = 0, comp = 0;
  uint8_t pal[768]; uint8_t trns[256]; memset(pal, 0, sizeof pal); memset(trns, 255, sizeof trns);
  while (pos + 12 <= len) {
    uint32_t cl = be32(data + pos);
    const uint8_t* ty = data + pos + 4; const uint8_t* cd = data + pos + 8;
    if ((size_t)cl > len - pos - 12) break;
    if (!memcmp(ty, "IHDR", 4) && cl >= 13) {
      w = (int)be32(cd); h = (int)be32(cd + 4); depth = cd[8]; ctype = cd[9]; comp = cd[10]; interlace = cd[12];
    } else if (!memcmp(ty, "PLTE", 4)) { memcpy(pal, cd, cl > 768 ? 768 : cl); }
    else if (!memcmp(ty, "tRNS", 4) && ctype == 3) { memcpy(trns, cd, cl > 256 ? 256 : cl); }
    else if (!memcmp(ty, "IDAT", 4)) { memmove(data + idat, cd, cl); idat += cl; }
    else if (!memcmp(ty, "IEND", 4)) break;
    pos += 12 + cl;
  }
  if (w <= 0 || h <= 0 || w > maxW || h > maxH || interlace != 0 || comp != 0 || idat == 0) return false;
  int ch;
  switch (ctype) { case 0: ch = 1; break; case 2: ch = 3; break; case 3: ch = 1; break; case 4: ch = 2; break; case 6: ch = 4; break; default: return false; }
  if (ctype == 3) { if (depth != 1 && depth != 2 && depth != 4 && depth != 8) return false; }
  else if (depth != 8) return false;
  int bppBits = ch * depth, bpp = (bppBits + 7) / 8;
  size_t rowBytes = ((size_t)w * bppBits + 7) / 8, need = (rowBytes + 1) * h;
  if (need > workCap) return false;

  Inf inf; inf.src = data; inf.n = idat; inf.pos = 0; inf.tag = 0; inf.bitcount = 0;
  inf.dst = work; inf.cap = need; inf.len = 0; inf.err = false;
  if (!inf.run() || inf.len < need) return false;

  for (int y = 0; y < h; y++) {
    uint8_t* row = work + y * (rowBytes + 1);
    int ft = row[0]; uint8_t* px = row + 1;
    const uint8_t* up = y ? work + (y - 1) * (rowBytes + 1) + 1 : nullptr;
    switch (ft) {
      case 0: break;
      case 1: for (size_t i = bpp; i < rowBytes; i++) px[i] += px[i - bpp]; break;
      case 2: if (up) for (size_t i = 0; i < rowBytes; i++) px[i] += up[i]; break;
      case 3: for (size_t i = 0; i < rowBytes; i++) {
                int a = i >= (size_t)bpp ? px[i - bpp] : 0, b = up ? up[i] : 0; px[i] += (uint8_t)((a + b) >> 1); } break;
      case 4: for (size_t i = 0; i < rowBytes; i++) {
                int a = i >= (size_t)bpp ? px[i - bpp] : 0, b = up ? up[i] : 0, c = (up && i >= (size_t)bpp) ? up[i - bpp] : 0;
                int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
                px[i] += (uint8_t)((pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c)); } break;
      default: return false;
    }
    uint8_t* o = rgba + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, o += 4) {
      switch (ctype) {
        case 6: o[0] = px[x*4]; o[1] = px[x*4+1]; o[2] = px[x*4+2]; o[3] = px[x*4+3]; break;
        case 2: o[0] = px[x*3]; o[1] = px[x*3+1]; o[2] = px[x*3+2]; o[3] = 255; break;
        case 0: o[0] = o[1] = o[2] = px[x]; o[3] = 255; break;
        case 4: o[0] = o[1] = o[2] = px[x*2]; o[3] = px[x*2+1]; break;
        case 3: {
          int idx;
          if (depth == 8) idx = px[x];
          else { int bitpos = x * depth; idx = (px[bitpos >> 3] >> (8 - depth - (bitpos & 7))) & ((1 << depth) - 1); }
          o[0] = pal[idx*3]; o[1] = pal[idx*3+1]; o[2] = pal[idx*3+2]; o[3] = trns[idx];
        } break;
      }
    }
  }
  *ow = w; *oh = h;
  return true;
}

}  // namespace png
}  // namespace wr
