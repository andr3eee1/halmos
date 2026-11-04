#include "params.h"

#include <algorithm>
#include <map>
#include <vector>

#include "sha256.h"

namespace hm {

__extension__ typedef unsigned __int128 u128;

static uint64_t mulmod64(uint64_t a, uint64_t b, uint64_t m) {
  return (uint64_t)((u128)a * b % m);
}

static uint64_t powmod64(uint64_t b, uint64_t e, uint64_t m) {
  uint64_t r = 1 % m;
  b %= m;
  while (e) {
    if (e & 1) {
      r = mulmod64(r, b, m);
    }
    b = mulmod64(b, b, m);
    e >>= 1;
  }
  return r;
}

// Deterministic Miller-Rabin; these bases are exact for all n < 2^64.
bool is_prime_u64(uint64_t n) {
  if (n < 2) {
    return false;
  }
  static const uint64_t sp[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
  for (uint64_t p : sp) {
    if (n % p == 0) {
      return n == p;
    }
  }
  uint64_t d = n - 1;
  int s = 0;
  while (!(d & 1)) {
    d >>= 1;
    s++;
  }
  for (uint64_t a : sp) {
    uint64_t x = powmod64(a, d, n);
    if (x == 1 || x == n - 1) {
      continue;
    }
    bool comp = true;
    for (int r = 1; r < s; r++) {
      x = mulmod64(x, x, n);
      if (x == n - 1) {
        comp = false;
        break;
      }
    }
    if (comp) {
      return false;
    }
  }
  return true;
}

uint64_t gcd_u64(uint64_t a, uint64_t b) {
  while (b) {
    uint64_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

static uint64_t draw(const std::string& seed, const std::string& name,
                     uint64_t k) {
  std::string msg = name + ":" + std::to_string(k);
  uint8_t h[32];
  hmac_sha256(seed.data(), seed.size(), msg.data(), msg.size(), h);
  uint64_t u = 0;
  for (int i = 0; i < 8; i++) {
    u = u << 8 | h[i];
  }
  return u;
}

struct PSpec {
  std::string name;
  bool prime;
  int64_t lo, hi;
  std::string coprime;
};

static const uint64_t MAX_DRAWS = 100000;

static bool gen(const std::string& seed, const PSpec& s,
                const std::map<std::string, int64_t>& done, int64_t& out,
                std::string& err) {
  uint64_t span = (uint64_t)(s.hi - s.lo) + 1;  // <= 2e18+1, never 0
  uint64_t limit = span ? (uint64_t)0 - ((uint64_t)0 - span) % span
                        : 0;  // 2^64 - (2^64 mod span); 0 means "all values"
  int64_t other = 0;
  if (!s.coprime.empty()) {
    other = done.at(s.coprime);
  }
  for (uint64_t k = 0; k < MAX_DRAWS; k++) {
    uint64_t u = draw(seed, s.name, k);
    if (limit && u >= limit) {
      continue;
    }
    int64_t v = s.lo + (int64_t)(u % span);
    if (s.prime && (v < 2 || !is_prime_u64((uint64_t)v))) {
      continue;
    }
    if (!s.coprime.empty()) {
      uint64_t a = (uint64_t)(v < 0 ? -v : v),
               b = (uint64_t)(other < 0 ? -other : other);
      if (gcd_u64(a, b) != 1) {
        continue;
      }
    }
    out = v;
    return true;
  }
  err = "parameter '" + s.name + "': no admissible value found in range";
  return false;
}

bool params_expand(const JVal& schema, const std::string& seed,
                   std::string& out, std::string& err) {
  if (schema.t != J_OBJ) {
    err = "param_schema must be a JSON object";
    return false;
  }
  if (seed.size() != 32) {
    err = "seed must be 32 bytes";
    return false;
  }
  std::vector<PSpec> specs;
  for (auto& kv : schema.obj) {
    const JVal& d = kv.second;
    PSpec s{kv.first, false, 0, 0, ""};
    if (s.name.empty() || s.name.size() > 32) {
      err = "bad parameter name";
      return false;
    }
    const JVal* t = json_get(d, "type");
    const JVal* lo = json_get(d, "min");
    const JVal* hi = json_get(d, "max");
    if (!t || t->t != J_STR || (t->s != "int" && t->s != "prime")) {
      err = "parameter '" + s.name + "': type must be \"int\" or \"prime\"";
      return false;
    }
    s.prime = t->s == "prime";
    if (!lo || !hi || !json_int(*lo, s.lo) || !json_int(*hi, s.hi)) {
      err = "parameter '" + s.name + "': min and max must be integers";
      return false;
    }
    if (s.lo > s.hi) {
      err = "parameter '" + s.name + "': min > max";
      return false;
    }
    if (s.lo < -PARAM_ABS_MAX || s.hi > PARAM_ABS_MAX) {
      err = "parameter '" + s.name + "': bounds exceed 1e18";
      return false;
    }
    if (const JVal* c = json_get(d, "coprime_with")) {
      if (c->t != J_STR) {
        err = "parameter '" + s.name + "': coprime_with must be a string";
        return false;
      }
      s.coprime = c->s;
    }
    specs.push_back(s);
  }
  for (auto& s : specs) {
    if (s.coprime.empty()) {
      continue;
    }
    auto it = std::find_if(specs.begin(), specs.end(), [&](const PSpec& o) {
      return o.name == s.coprime;
    });
    if (it == specs.end()) {
      err = "parameter '" + s.name + "': coprime_with references unknown '" +
            s.coprime + "'";
      return false;
    }
    if (!it->coprime.empty()) {
      err =
          "parameter '" + s.name + "': coprime_with target must be independent";
      return false;
    }
  }
  std::sort(specs.begin(), specs.end(), [](const PSpec& a, const PSpec& b) {
    bool da = !a.coprime.empty(), db = !b.coprime.empty();
    if (da != db) {
      return !da;
    }
    return a.name < b.name;
  });
  std::map<std::string, int64_t> done;
  for (auto& s : specs) {
    int64_t v;
    if (!gen(seed, s, done, v, err)) {
      return false;
    }
    done[s.name] = v;
  }
  out = "{";
  bool first = true;
  for (auto& kv : done) {
    if (!first) {
      out += ',';
    }
    first = false;
    out += json_quote(kv.first) + ':' + std::to_string(kv.second);
  }
  out += '}';
  return true;
}

std::string seed_derive(const std::string& key, int64_t user_id,
                        int64_t problem_id, int template_version) {
  std::string msg = "halmos:v1:" + std::to_string(user_id) + ":" +
                    std::to_string(problem_id) + ":" +
                    std::to_string(template_version);
  uint8_t h[32];
  hmac_sha256(key.data(), key.size(), msg.data(), msg.size(), h);
  return std::string((const char*)h, 32);
}

}  // namespace hm
