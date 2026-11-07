// Exact rationals with 64-bit parts. Every operation reports overflow
// instead of wrapping, so callers can give up cleanly.
#pragma once
#include <cstdint>
#include <numeric>
#include <string>

namespace hm {

__extension__ typedef __int128 i128;

struct Rat {
  int64_t n = 0;
  int64_t d = 1;
};

const i128 kRatLimit = (i128)1 << 62;

inline i128 gcd128(i128 a, i128 b) {
  if (a < 0) {
    a = -a;
  }
  if (b < 0) {
    b = -b;
  }
  const i128 small = (i128)1 << 63;
  if (a < small && b < small) {
    return std::gcd((uint64_t)a, (uint64_t)b);
  }
  while (b != 0) {
    i128 t = a % b;
    a = b;
    b = t;
  }
  return a;
}

inline bool rat_make(i128 n, i128 d, Rat& out) {
  if (d == 0) {
    return false;
  }
  if (d < 0) {
    n = -n;
    d = -d;
  }
  i128 g = gcd128(n, d);
  if (g > 1) {
    n /= g;
    d /= g;
  }
  if (n >= kRatLimit || n <= -kRatLimit || d >= kRatLimit) {
    return false;
  }
  out.n = (int64_t)n;
  out.d = (int64_t)d;
  return true;
}

inline bool rat_add(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.d + (i128)b.n * a.d, (i128)a.d * b.d, o);
}

inline bool rat_sub(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.d - (i128)b.n * a.d, (i128)a.d * b.d, o);
}

inline bool rat_mul(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.n, (i128)a.d * b.d, o);
}

inline bool rat_div(Rat a, Rat b, Rat& o) {
  return b.n != 0 && rat_make((i128)a.n * b.d, (i128)a.d * b.n, o);
}

inline int rat_cmp(Rat a, Rat b) {
  i128 x = (i128)a.n * b.d, y = (i128)b.n * a.d;
  return x < y ? -1 : (x > y ? 1 : 0);
}

inline int rat_sign(Rat a) {
  return a.n < 0 ? -1 : (a.n > 0 ? 1 : 0);
}

inline std::string rat_text(Rat a) {
  std::string s = std::to_string(a.n);
  if (a.d != 1) {
    s += "/" + std::to_string(a.d);
  }
  return s;
}

}  // namespace hm
