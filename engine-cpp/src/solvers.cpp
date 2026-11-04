#include "solvers.h"

#include <cstring>

#include "params.h"

namespace hm {

__extension__ typedef unsigned __int128 u128;
__extension__ typedef __int128 i128;

static SolveOut bad(const std::string& m) {
  return {false, "", m};
}

static SolveOut good(int64_t v) {
  return {true, std::to_string(v), ""};
}

static bool need(const JVal& p, const char* k, int64_t lo, int64_t hi,
                 int64_t& out, std::string& err) {
  const JVal* v = json_get(p, k);
  if (!v || !json_int(*v, out)) {
    err = std::string("missing integer parameter '") + k + "'";
    return false;
  }
  if (out < lo || out > hi) {
    err = std::string("parameter '") + k + "' out of range [" +
          std::to_string(lo) + ", " + std::to_string(hi) + "]";
    return false;
  }
  return true;
}

static uint64_t mulmod(uint64_t a, uint64_t b, uint64_t m) {
  return (uint64_t)((u128)a * b % m);
}

static uint64_t powmod(uint64_t b, uint64_t e, uint64_t m) {
  uint64_t r = 1 % m;
  b %= m;
  while (e) {
    if (e & 1) {
      r = mulmod(r, b, m);
    }
    b = mulmod(b, b, m);
    e >>= 1;
  }
  return r;
}

// A. a^b mod p.
static SolveOut s_modular_tower(const JVal& p) {
  int64_t a, b, m;
  std::string e;
  if (!need(p, "a", -PARAM_ABS_MAX, PARAM_ABS_MAX, a, e) ||
      !need(p, "b", 0, PARAM_ABS_MAX, b, e) ||
      !need(p, "p", 2, PARAM_ABS_MAX, m, e)) {
    return bad(e);
  }
  uint64_t base = (uint64_t)(a % m < 0 ? a % m + m : a % m);
  return good((int64_t)powmod(base, (uint64_t)b, (uint64_t)m));
}

// C(n,k) mod prime p for n < p, multiplicative formula.
static uint64_t binom_small(uint64_t n, uint64_t k, uint64_t p) {
  if (k > n) {
    return 0;
  }
  if (k > n - k) {
    k = n - k;
  }
  uint64_t num = 1, den = 1;
  for (uint64_t i = 0; i < k; i++) {
    num = mulmod(num, (n - i) % p, p);
    den = mulmod(den, (i + 1) % p, p);
  }
  return mulmod(num, powmod(den, p - 2, p), p);
}

// B. Monotone lattice paths from (0,0) to (a,b): C(a+b, a) mod p (Lucas).
static SolveOut s_lattice_paths(const JVal& p) {
  int64_t a, b, m;
  std::string e;
  if (!need(p, "a", 0, 5000000, a, e) || !need(p, "b", 0, 5000000, b, e) ||
      !need(p, "p", 2, 4000000000LL, m, e)) {
    return bad(e);
  }
  if (!is_prime_u64((uint64_t)m)) {
    return bad("parameter 'p' must be prime");
  }
  uint64_t n = (uint64_t)(a + b), k = (uint64_t)a, pp = (uint64_t)m, r = 1;
  while (n || k) {
    r = mulmod(r, binom_small(n % pp, k % pp, pp), pp);
    if (!r) {
      break;
    }
    n /= pp;
    k /= pp;
  }
  return good((int64_t)r);
}

// C. Least x >= 0 with a*x = b (mod m), or -1 when no solution exists.
static SolveOut s_linear_congruence(const JVal& p) {
  int64_t a, b, m;
  std::string e;
  if (!need(p, "a", -PARAM_ABS_MAX, PARAM_ABS_MAX, a, e) ||
      !need(p, "b", -PARAM_ABS_MAX, PARAM_ABS_MAX, b, e) ||
      !need(p, "m", 1, PARAM_ABS_MAX, m, e)) {
    return bad(e);
  }
  i128 A = ((i128)a % m + m) % m, B = ((i128)b % m + m) % m, M = m;
  // Extended Euclid: g = gcd(A, M) = A*x0 + M*y0.
  i128 r0 = A, r1 = M, x0 = 1, x1 = 0;
  while (r1) {
    i128 q = r0 / r1, t = r0 - q * r1;
    r0 = r1;
    r1 = t;
    t = x0 - q * x1;
    x0 = x1;
    x1 = t;
  }
  i128 g = r0;  // A == 0 gives g = M: solvable iff B == 0, then x = 0
  if (B % g) {
    return good(-1);
  }
  i128 mg = M / g;
  i128 x = A == 0 ? 0 : ((x0 % mg + mg) % mg) * ((B / g) % mg) % mg;
  return good((int64_t)x);
}

static const SolverDef TABLE[] = {
    {"modular_tower", "a^b mod p", s_modular_tower},
    {"lattice_paths", "C(a+b, a) mod prime p", s_lattice_paths},
    {"linear_congruence", "least x >= 0 with a*x = b (mod m), else -1",
     s_linear_congruence},
};

const SolverDef* solver_find(const std::string& key) {
  for (auto& d : TABLE) {
    if (key == d.key) {
      return &d;
    }
  }
  return nullptr;
}

const SolverDef* solver_table(int& count) {
  count = (int)(sizeof TABLE / sizeof TABLE[0]);
  return TABLE;
}

static std::string u128_str(u128 v) {
  if (!v) {
    return "0";
  }
  char b[48];
  int i = 47;
  b[i] = 0;
  while (v) {
    b[--i] = (char)('0' + (int)(v % 10));
    v /= 10;
  }
  return std::string(b + i);
}

static bool u128_parse(const std::string& s, u128& v) {
  if (s.size() > 38) {
    return false;
  }
  v = 0;
  for (char c : s) {
    v = v * 10 + (u128)(c - '0');
  }
  return true;
}

static std::string strip_zeros(const std::string& d) {
  size_t i = 0;
  while (i + 1 < d.size() && d[i] == '0') {
    i++;
  }
  return d.substr(i);
}

bool normalize_answer(const std::string& in, std::string& out,
                      std::string& err) {
  size_t b = 0, e = in.size();
  while (b < e && strchr(" \t\r\n", in[b])) {
    b++;
  }
  while (e > b && strchr(" \t\r\n", in[e - 1])) {
    e--;
  }
  std::string s = in.substr(b, e - b);
  if (s.empty()) {
    err = "empty answer";
    return false;
  }
  if (s.size() > 200) {
    err = "answer is too long";
    return false;
  }
  bool neg = false;
  size_t i = 0;
  if (s[0] == '+' || s[0] == '-') {
    neg = s[0] == '-';
    i = 1;
  }
  size_t slash = s.find('/');
  std::string num =
      s.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
  std::string den = slash == std::string::npos ? "" : s.substr(slash + 1);
  auto digits = [](const std::string& x) {
    if (x.empty()) {
      return false;
    }
    for (char c : x) {
      if (c < '0' || c > '9') {
        return false;
      }
    }
    return true;
  };
  if (!digits(num) || (slash != std::string::npos && !digits(den))) {
    err = "answer must be an integer or a fraction like -7/3";
    return false;
  }
  num = strip_zeros(num);
  if (slash == std::string::npos) {
    out = (neg && num != "0" ? "-" : "") + num;
    return true;
  }
  den = strip_zeros(den);
  u128 n, d;
  if (!u128_parse(num, n) || !u128_parse(den, d)) {
    err = "fraction parts must be below 10^38";
    return false;
  }
  if (d == 0) {
    err = "division by zero";
    return false;
  }
  u128 x = n, y = d;
  while (y) {
    u128 t = x % y;
    x = y;
    y = t;
  }
  n /= x;
  d /= x;
  if (n == 0) {
    out = "0";
    return true;
  }
  out = (neg ? "-" : "") + u128_str(n);
  if (d != 1) {
    out += "/" + u128_str(d);
  }
  return true;
}

}  // namespace hm
