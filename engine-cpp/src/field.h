// Arithmetic in F_p, p = 1e9+7, and in Z_(p-1) for exponents (Fermat).
#pragma once
#include <cstdint>

namespace hm {

constexpr uint64_t P = 1000000007ULL;
constexpr uint64_t Q = P - 1;

inline uint64_t fadd(uint64_t a, uint64_t b) {
  a += b;
  return a >= P ? a - P : a;
}

inline uint64_t fsub(uint64_t a, uint64_t b) {
  return a >= b ? a - b : a + P - b;
}

inline uint64_t fmul(uint64_t a, uint64_t b) {
  return a * b % P;
}

inline uint64_t fpow(uint64_t b, uint64_t e) {
  uint64_t r = 1;
  b %= P;
  while (e) {
    if (e & 1) {
      r = r * b % P;
    }
    b = b * b % P;
    e >>= 1;
  }
  return r;
}

inline uint64_t finv(uint64_t a) {
  return fpow(a, P - 2);
}

// Z_m with m < 2^32, so every product fits in 64 bits.
inline uint64_t madd(uint64_t a, uint64_t b, uint64_t m) {
  a += b;
  return a >= m ? a - m : a;
}

inline uint64_t msub(uint64_t a, uint64_t b, uint64_t m) {
  return a >= b ? a - b : a + m - b;
}

inline uint64_t mmul(uint64_t a, uint64_t b, uint64_t m) {
  return a * b % m;
}

inline uint64_t mpow(uint64_t b, uint64_t e, uint64_t m) {
  uint64_t r = 1 % m;
  b %= m;
  while (e) {
    if (e & 1) {
      r = r * b % m;
    }
    b = b * b % m;
    e >>= 1;
  }
  return r;
}

// Inverse in Z_m for prime m (a != 0 mod m).
inline uint64_t minv(uint64_t a, uint64_t m) {
  return mpow(a, m - 2, m);
}

// Second prime for proof checking: a step must hold modulo both P and P2, so
// inputs crafted to vanish modulo one prime (1000000007*x = 0) do not pass.
constexpr uint64_t P2 = 998244353ULL;

// Signed integer reduced into [0,m).
inline uint64_t mred(int64_t v, uint64_t m) {
  int64_t r = v % (int64_t)m;
  return r < 0 ? (uint64_t)(r + (int64_t)m) : (uint64_t)r;
}

}  // namespace hm
