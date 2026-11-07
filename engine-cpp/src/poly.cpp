#include "poly.h"

#include <algorithm>
#include <set>

namespace hm {

namespace {

Mono mono_mul(const Mono& a, const Mono& b) {
  Mono out;
  out.reserve(a.size() + b.size());
  size_t i = 0, j = 0;
  while (i < a.size() || j < b.size()) {
    if (j == b.size() || (i < a.size() && a[i].first < b[j].first)) {
      out.push_back(a[i++]);
    } else if (i == a.size() || b[j].first < a[i].first) {
      out.push_back(b[j++]);
    } else {
      out.push_back({a[i].first, a[i].second + b[j].second});
      i++;
      j++;
    }
  }
  return out;
}

bool within_limits(const Poly& p) {
  if ((int)p.t.size() > POLY_MAX_TERMS) {
    return false;
  }
  for (auto& kv : p.t) {
    if (mono_degree(kv.first) > POLY_MAX_DEGREE) {
      return false;
    }
  }
  return true;
}

// Adds c * m into p.
bool accumulate(Poly& p, const Mono& m, Rat c) {
  auto it = p.t.find(m);
  if (it == p.t.end()) {
    if (c.n != 0) {
      p.t.emplace(m, c);
    }
    return true;
  }
  Rat s;
  if (!rat_add(it->second, c, s)) {
    return false;
  }
  if (s.n == 0) {
    p.t.erase(it);
  } else {
    it->second = s;
  }
  return true;
}

bool product(const std::vector<Poly>& fs, Poly& out) {
  Poly acc = poly_const(Rat{1, 1});
  for (auto& f : fs) {
    if (!poly_mul(acc, f, acc)) {
      return false;
    }
  }
  out = acc;
  return true;
}

bool number_of(const std::string& text, Rat& out) {
  if (text.size() > 18) {
    return false;
  }
  i128 n = 0, d = 1;
  bool frac = false;
  for (char c : text) {
    if (c == '.') {
      frac = true;
      continue;
    }
    n = n * 10 + (c - '0');
    if (frac) {
      d *= 10;
    }
  }
  return rat_make(n, d, out);
}

// Moves constant denominator factors into the numerator, and clears the
// denominator of zero.
bool tidy(RatFun& f) {
  std::vector<Poly> keep;
  for (auto& d : f.den) {
    Rat c;
    if (poly_constant(d, c)) {
      if (c.n == 0) {
        return false;
      }
      Rat inv;
      if (!rat_div(Rat{1, 1}, c, inv) || !poly_scale(f.num, inv, f.num)) {
        return false;
      }
    } else {
      keep.push_back(d);
    }
  }
  f.den = poly_is_zero(f.num) ? std::vector<Poly>{} : keep;
  return (int)f.den.size() <= RATFUN_MAX_DEN;
}

// Splits b's factors into those matched in a and the rest.
std::vector<Poly> unmatched(const std::vector<Poly>& a,
                            const std::vector<Poly>& b) {
  std::vector<bool> used(a.size(), false);
  std::vector<Poly> rest;
  for (auto& f : b) {
    bool hit = false;
    for (size_t i = 0; i < a.size(); i++) {
      if (!used[i] && poly_equal(a[i], f)) {
        used[i] = true;
        hit = true;
        break;
      }
    }
    if (!hit) {
      rest.push_back(f);
    }
  }
  return rest;
}

bool rf_add(const RatFun& a, const RatFun& b, bool sub, RatFun& out) {
  std::vector<Poly> extra_b = unmatched(a.den, b.den);
  std::vector<Poly> extra_a = unmatched(b.den, a.den);
  Poly pa, pb, x, y;
  if (!product(extra_b, pb) || !product(extra_a, pa) ||
      !poly_mul(a.num, pb, x) || !poly_mul(b.num, pa, y)) {
    return false;
  }
  RatFun r;
  if (!(sub ? poly_sub(x, y, r.num) : poly_add(x, y, r.num))) {
    return false;
  }
  r.den = a.den;
  r.den.insert(r.den.end(), extra_b.begin(), extra_b.end());
  out = std::move(r);
  return tidy(out);
}

bool rf_mul(const RatFun& a, const RatFun& b, RatFun& out) {
  RatFun r;
  if (!poly_mul(a.num, b.num, r.num)) {
    return false;
  }
  r.den = a.den;
  r.den.insert(r.den.end(), b.den.begin(), b.den.end());
  out = std::move(r);
  return tidy(out);
}

bool rf_inverse(const RatFun& a, RatFun& out) {
  if (poly_is_zero(a.num)) {
    return false;
  }
  RatFun r;
  if (!product(a.den, r.num)) {
    return false;
  }
  r.den = {a.num};
  out = std::move(r);
  return tidy(out);
}

bool rf_of(const Expr& e, int id, PolyVars& vars,
           const std::map<int, Poly>& sub, RatFun& out) {
  const Node& x = e.n[id];
  switch (x.k) {
    case N_NUM: {
      Rat c;
      if (!number_of(x.text, c)) {
        return false;
      }
      out = RatFun{poly_const(c), {}};
      return true;
    }
    case N_VAR: {
      int v = vars.id(x.text);
      auto it = sub.find(v);
      out = RatFun{it == sub.end() ? poly_var(v) : it->second, {}};
      return true;
    }
    case N_ADD:
    case N_MUL: {
      RatFun acc{poly_const(Rat{x.k == N_ADD ? 0 : 1, 1}), {}};
      for (int k : x.kids) {
        RatFun t;
        if (!rf_of(e, k, vars, sub, t)) {
          return false;
        }
        bool ok =
            x.k == N_ADD ? rf_add(acc, t, false, acc) : rf_mul(acc, t, acc);
        if (!ok) {
          return false;
        }
      }
      out = std::move(acc);
      return true;
    }
    case N_SUB:
    case N_DIV: {
      RatFun a, b;
      if (!rf_of(e, x.kids[0], vars, sub, a) ||
          !rf_of(e, x.kids[1], vars, sub, b)) {
        return false;
      }
      if (x.k == N_SUB) {
        return rf_add(a, b, true, out);
      }
      RatFun inv;
      return rf_inverse(b, inv) && rf_mul(a, inv, out);
    }
    case N_NEG: {
      RatFun a;
      if (!rf_of(e, x.kids[0], vars, sub, a) ||
          !poly_scale(a.num, Rat{-1, 1}, a.num)) {
        return false;
      }
      out = std::move(a);
      return true;
    }
    case N_POW: {
      RatFun base, ex;
      Rat k;
      if (!rf_of(e, x.kids[0], vars, sub, base) ||
          !rf_of(e, x.kids[1], vars, sub, ex) || !ex.den.empty() ||
          !poly_constant(ex.num, k) || k.d != 1 || k.n > POLY_MAX_DEGREE ||
          k.n < -POLY_MAX_DEGREE) {
        return false;
      }
      if (k.n < 0 && !rf_inverse(base, base)) {
        return false;
      }
      int n = (int)(k.n < 0 ? -k.n : k.n);
      RatFun r;
      if (!poly_pow(base.num, n, r.num)) {
        return false;
      }
      for (int i = 0; i < n; i++) {
        r.den.insert(r.den.end(), base.den.begin(), base.den.end());
      }
      out = std::move(r);
      return tidy(out);
    }
  }
  return false;
}

}  // namespace

int PolyVars::id(const std::string& name) {
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i] == name) {
      return (int)i;
    }
  }
  names.push_back(name);
  return (int)names.size() - 1;
}

Poly poly_const(Rat c) {
  Poly p;
  if (c.n != 0) {
    p.t[Mono{}] = c;
  }
  return p;
}

Poly poly_var(int id) {
  Poly p;
  p.t[Mono{{id, 1}}] = Rat{1, 1};
  return p;
}

bool poly_add(const Poly& a, const Poly& b, Poly& out) {
  Poly r = a;
  for (auto& kv : b.t) {
    if (!accumulate(r, kv.first, kv.second)) {
      return false;
    }
  }
  out = std::move(r);
  return within_limits(out);
}

bool poly_sub(const Poly& a, const Poly& b, Poly& out) {
  Poly r = a;
  for (auto& kv : b.t) {
    if (!accumulate(r, kv.first, Rat{-kv.second.n, kv.second.d})) {
      return false;
    }
  }
  out = std::move(r);
  return within_limits(out);
}

bool poly_mul(const Poly& a, const Poly& b, Poly& out) {
  if ((double)a.t.size() * (double)b.t.size() > 4.0 * POLY_MAX_TERMS) {
    return false;
  }
  Poly r;
  for (auto& x : a.t) {
    for (auto& y : b.t) {
      Rat c;
      if (!rat_mul(x.second, y.second, c) ||
          !accumulate(r, mono_mul(x.first, y.first), c)) {
        return false;
      }
    }
  }
  out = std::move(r);
  return within_limits(out);
}

bool poly_scale(const Poly& a, Rat c, Poly& out) {
  Poly r;
  if (c.n != 0) {
    for (auto& kv : a.t) {
      Rat x;
      if (!rat_mul(kv.second, c, x)) {
        return false;
      }
      r.t.emplace(kv.first, x);
    }
  }
  out = std::move(r);
  return true;
}

bool poly_pow(const Poly& a, int k, Poly& out) {
  Poly acc = poly_const(Rat{1, 1});
  for (int i = 0; i < k; i++) {
    if (!poly_mul(acc, a, acc)) {
      return false;
    }
  }
  out = std::move(acc);
  return true;
}

bool poly_equal(const Poly& a, const Poly& b) {
  if (a.t.size() != b.t.size()) {
    return false;
  }
  for (auto ia = a.t.begin(), ib = b.t.begin(); ia != a.t.end(); ++ia, ++ib) {
    if (ia->first != ib->first || ia->second.n != ib->second.n ||
        ia->second.d != ib->second.d) {
      return false;
    }
  }
  return true;
}

bool poly_is_zero(const Poly& a) {
  return a.t.empty();
}

bool poly_constant(const Poly& a, Rat& c) {
  if (a.t.empty()) {
    c = Rat{0, 1};
    return true;
  }
  if (a.t.size() == 1 && a.t.begin()->first.empty()) {
    c = a.t.begin()->second;
    return true;
  }
  return false;
}

int mono_degree(const Mono& m) {
  int d = 0;
  for (auto& p : m) {
    d += p.second;
  }
  return d;
}

int poly_degree(const Poly& a) {
  int d = -1;
  for (auto& kv : a.t) {
    d = std::max(d, mono_degree(kv.first));
  }
  return d;
}

bool poly_subst(const Poly& a, const std::map<int, Poly>& sub, Poly& out) {
  Poly r;
  for (auto& kv : a.t) {
    Poly term = poly_const(kv.second);
    Mono rest;
    for (auto& ve : kv.first) {
      auto it = sub.find(ve.first);
      if (it == sub.end()) {
        rest.push_back(ve);
        continue;
      }
      Poly pw;
      if (!poly_pow(it->second, ve.second, pw) || !poly_mul(term, pw, term)) {
        return false;
      }
    }
    if (!rest.empty()) {
      Poly m;
      m.t[rest] = Rat{1, 1};
      if (!poly_mul(term, m, term)) {
        return false;
      }
    }
    if (!poly_add(r, term, r)) {
      return false;
    }
  }
  out = std::move(r);
  return true;
}

std::vector<int> poly_vars(const Poly& a) {
  std::set<int> s;
  for (auto& kv : a.t) {
    for (auto& ve : kv.first) {
      s.insert(ve.first);
    }
  }
  return std::vector<int>(s.begin(), s.end());
}

bool poly_integral(const Poly& a) {
  for (auto& kv : a.t) {
    if (kv.second.d != 1) {
      return false;
    }
  }
  return true;
}

std::string mono_text(const Mono& m, const PolyVars& v) {
  bool short_names = true;
  for (auto& ve : m) {
    short_names = short_names && v.names[ve.first].size() == 1;
  }
  std::string s;
  for (auto& ve : m) {
    if (!s.empty() && !short_names) {
      s += "*";
    }
    s += v.names[ve.first];
    if (ve.second > 1) {
      s += "^" + std::to_string(ve.second);
    }
  }
  return s;
}

std::string poly_text(const Poly& a, const PolyVars& v) {
  if (a.t.empty()) {
    return "0";
  }
  // Highest degree first; within a degree, higher powers of earlier
  // variables first: a^2, ab, b^2.
  std::vector<std::pair<const Mono*, Rat>> terms;
  for (auto& kv : a.t) {
    terms.push_back({&kv.first, kv.second});
  }
  std::stable_sort(terms.begin(), terms.end(), [](auto& x, auto& y) {
    int dx = mono_degree(*x.first), dy = mono_degree(*y.first);
    if (dx != dy) {
      return dx > dy;
    }
    const Mono& ma = *x.first;
    const Mono& mb = *y.first;
    for (size_t i = 0; i < ma.size() && i < mb.size(); i++) {
      if (ma[i].first != mb[i].first) {
        return ma[i].first < mb[i].first;
      }
      if (ma[i].second != mb[i].second) {
        return ma[i].second > mb[i].second;
      }
    }
    return ma.size() < mb.size();
  });
  std::string s;
  for (size_t i = 0; i < terms.size(); i++) {
    Rat c = terms[i].second;
    bool neg = c.n < 0;
    Rat mag{neg ? -c.n : c.n, c.d};
    s += i == 0 ? (neg ? "-" : "") : (neg ? " - " : " + ");
    std::string m = mono_text(*terms[i].first, v);
    if (m.empty()) {
      s += rat_text(mag);
    } else {
      if (mag.n != 1 || mag.d != 1) {
        s += rat_text(mag) + (mag.d != 1 ? " " : "");
      }
      s += m;
    }
  }
  return s;
}

bool ratfun_of(const Expr& e, PolyVars& vars, const std::map<int, Poly>& sub,
               RatFun& out) {
  return e.root >= 0 && rf_of(e, e.root, vars, sub, out);
}

bool ratfun_sub(const RatFun& a, const RatFun& b, RatFun& out) {
  return rf_add(a, b, true, out);
}

bool ratfun_mul(const RatFun& a, const RatFun& b, RatFun& out) {
  return rf_mul(a, b, out);
}

}  // namespace hm
