#include "sha256.h"

#include <cstring>

namespace hm {

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static inline uint32_t rotr(uint32_t x, int n) {
  return (x >> n) | (x << (32 - n));
}

static void compress(Sha256& s, const uint8_t* b) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) {
    w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 |
           (uint32_t)b[4 * i + 2] << 8 | (uint32_t)b[4 * i + 3];
  }
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = s.h[0], bb = s.h[1], c = s.h[2], d = s.h[3], e = s.h[4],
           f = s.h[5], g = s.h[6], h = s.h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K[i] + w[i];
    uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
    uint32_t t2 = S0 + mj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = bb;
    bb = a;
    a = t1 + t2;
  }
  s.h[0] += a;
  s.h[1] += bb;
  s.h[2] += c;
  s.h[3] += d;
  s.h[4] += e;
  s.h[5] += f;
  s.h[6] += g;
  s.h[7] += h;
}

void sha256_init(Sha256& s) {
  static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                 0xa54ff53a, 0x510e527f, 0x9b05688c,
                                 0x1f83d9ab, 0x5be0cd19};
  memcpy(s.h, H0, sizeof H0);
  s.len = 0;
  s.fill = 0;
}

void sha256_update(Sha256& s, const void* data, size_t n) {
  const uint8_t* p = (const uint8_t*)data;
  s.len += n;
  while (n) {
    size_t k = 64 - s.fill;
    if (k > n) {
      k = n;
    }
    memcpy(s.buf + s.fill, p, k);
    s.fill += k;
    p += k;
    n -= k;
    if (s.fill == 64) {
      compress(s, s.buf);
      s.fill = 0;
    }
  }
}

void sha256_final(Sha256& s, uint8_t out[32]) {
  uint64_t bits = s.len * 8;
  uint8_t pad = 0x80;
  sha256_update(s, &pad, 1);
  uint8_t z = 0;
  while (s.fill != 56) {
    sha256_update(s, &z, 1);
  }
  uint8_t lb[8];
  for (int i = 0; i < 8; i++) {
    lb[i] = (uint8_t)(bits >> (56 - 8 * i));
  }
  sha256_update(s, lb, 8);
  for (int i = 0; i < 8; i++) {
    out[4 * i] = (uint8_t)(s.h[i] >> 24);
    out[4 * i + 1] = (uint8_t)(s.h[i] >> 16);
    out[4 * i + 2] = (uint8_t)(s.h[i] >> 8);
    out[4 * i + 3] = (uint8_t)s.h[i];
  }
}

void sha256(const void* data, size_t n, uint8_t out[32]) {
  Sha256 s;
  sha256_init(s);
  sha256_update(s, data, n);
  sha256_final(s, out);
}

void hmac_sha256(const void* key, size_t klen, const void* msg, size_t mlen,
                 uint8_t out[32]) {
  uint8_t k0[64] = {0};
  if (klen > 64) {
    sha256(key, klen, k0);
  } else {
    memcpy(k0, key, klen);
  }
  uint8_t ipad[64], opad[64];
  for (int i = 0; i < 64; i++) {
    ipad[i] = k0[i] ^ 0x36;
    opad[i] = k0[i] ^ 0x5c;
  }
  uint8_t inner[32];
  Sha256 s;
  sha256_init(s);
  sha256_update(s, ipad, 64);
  sha256_update(s, msg, mlen);
  sha256_final(s, inner);
  sha256_init(s);
  sha256_update(s, opad, 64);
  sha256_update(s, inner, 32);
  sha256_final(s, out);
}

std::string hex_encode(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string r(2 * n, '0');
  for (size_t i = 0; i < n; i++) {
    r[2 * i] = d[p[i] >> 4];
    r[2 * i + 1] = d[p[i] & 15];
  }
  return r;
}

static int hexval(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool hex_decode(const std::string& s, std::string& out) {
  if (s.size() % 2) {
    return false;
  }
  out.assign(s.size() / 2, '\0');
  for (size_t i = 0; i < out.size(); i++) {
    int a = hexval(s[2 * i]), b = hexval(s[2 * i + 1]);
    if (a < 0 || b < 0) {
      return false;
    }
    out[i] = (char)(a << 4 | b);
  }
  return true;
}

}  // namespace hm
