#include "poly.h"

#include <algorithm>
#include <cmath>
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
           const std::map<int, Poly>& sub, RatFun& out);

// base^k for an integer k (negative: the inverse).
bool rf_powi(const RatFun& b0, int64_t k, RatFun& out) {
  if (k > POLY_MAX_DEGREE || k < -POLY_MAX_DEGREE) {
    return false;
  }
  RatFun base = b0;
  if (k < 0 && !rf_inverse(base, base)) {
    return false;
  }
  int n = (int)(k < 0 ? -k : k);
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

std::string rf_text(const RatFun& f, const PolyVars& v) {
  std::string s = "(" + poly_text(f.num, v) + ")";
  for (auto& d : f.den) {
    s += "/(" + poly_text(d, v) + ")";
  }
  return s;
}

// The constant term of p as a small integer, or 0.
int64_t small_constant(const Poly& p) {
  auto it = p.t.find(Mono{});
  if (it == p.t.end() || it->second.d != 1 || it->second.n > 16 ||
      it->second.n < -16) {
    return 0;
  }
  return it->second.n;
}

// The variable for an atom; its side facts are recorded the first time.
int atom(PolyVars& vars, const std::string& name, const PolySide& side) {
  int v = vars.id(name);
  for (auto& s : vars.sides) {
    if (s.var == v) {
      return v;
    }
  }
  PolySide s = side;
  s.var = v;
  vars.sides.push_back(s);
  return v;
}

// The k-th root of a nonnegative integer when it is one, or -1.
int64_t int_root(int64_t n, int64_t k) {
  if (n < 0) {
    return -1;
  }
  int64_t guess = std::llround(std::pow((double)n, 1.0 / (double)k));
  for (int64_t r = std::max<int64_t>(0, guess - 1); r <= guess + 1; r++) {
    i128 p = 1;
    for (int64_t i = 0; i < k && p <= n; i++) {
      p *= r;
    }
    if (p == n) {
      return r;
    }
  }
  return -1;
}

// The k-th root of c when it is rational.
bool rat_root(Rat c, int64_t k, Rat& out) {
  bool neg = c.n < 0;
  if (neg && k % 2 == 0) {
    return false;
  }
  int64_t rn = int_root(neg ? -c.n : c.n, k), rd = int_root(c.d, k);
  if (rn < 0 || rd <= 0) {
    return false;
  }
  out = Rat{neg ? -rn : rn, rd};
  return true;
}

bool nonneg_var(const PolyVars& vars, int v) {
  for (auto& s : vars.sides) {
    if (s.var == v) {
      return s.nonneg || s.positive;
    }
  }
  return false;
}

// root(k, c m^k) = root(k, c) m, with m a monomial whose variables have a
// known sign (nonnegative, where k is even and the power odd): for the roots
// s, t of positive variables, sqrt(s^2 t^2) = st. root(k, c) is c's root
// when that is rational, otherwise a constant atom.
bool root_of_monomial(const std::string& fn, const RatFun& arg, int64_t deg,
                      PolyVars& vars, RatFun& out) {
  if (!arg.den.empty() || arg.num.t.size() != 1) {
    return false;
  }
  const auto& term = *arg.num.t.begin();
  Mono m;
  for (auto& ve : term.first) {
    if (ve.second % deg != 0) {
      return false;
    }
    int e = (int)(ve.second / deg);
    if (deg % 2 == 0 && e % 2 == 1 && !nonneg_var(vars, ve.first)) {
      return false;
    }
    m.push_back({ve.first, e});
  }
  Rat c = term.second;
  Rat r;
  Poly p;
  if (rat_root(c, deg, r)) {
    p.t[m] = r;
    out = RatFun{p, {}};
    return true;
  }
  if (m.empty() || (deg % 2 == 0 && c.n < 0)) {
    return false;  // a constant root stays the atom it is
  }
  std::string cs = "(" + poly_text(poly_const(c), vars) + ")";
  std::string name = fn == "sqrt"
                         ? "sqrt(" + cs + ")"
                         : "root((" + std::to_string(deg) + "), " + cs + ")";
  PolySide side;
  side.nonneg = side.positive = c.n > 0;
  int v = vars.id(name);
  Poly pw;
  side.has_eq = poly_pow(poly_var(v), (int)deg, pw) &&
                poly_sub(pw, poly_const(c), side.eq);
  v = atom(vars, name, side);
  m.push_back({v, 1});
  std::sort(m.begin(), m.end());
  p.t[m] = Rat{1, 1};
  out = RatFun{p, {}};
  return true;
}

bool rf_call(const Expr& e, int id, PolyVars& vars,
             const std::map<int, Poly>& sub, RatFun& out) {
  const Node& x = e.n[id];
  std::vector<RatFun> args;
  for (int k : x.kids) {
    RatFun a;
    if (!rf_of(e, k, vars, sub, a)) {
      return false;
    }
    args.push_back(a);
  }
  std::string name = x.text + "(";
  for (size_t i = 0; i < args.size(); i++) {
    name += (i ? ", " : "") + rf_text(args[i], vars);
  }
  name += ")";
  PolySide side;
  Rat c;
  if (args.empty()) {
    // pi: a positive constant of its own.
    side.nonneg = side.positive = x.text == "pi";
    out = RatFun{poly_var(atom(vars, name, side)), {}};
    return true;
  }
  RatFun arg = args.back();
  {
    // A fraction that is a constant, a/b * b/a: its value, so that
    // sqrt(a/b * b/a) = 1.
    Poly d = poly_const(Rat{1, 1});
    bool ok = !arg.den.empty();
    for (auto& f : arg.den) {
      ok = ok && poly_mul(d, f, d);
    }
    if (ok && !d.t.empty() && !arg.num.t.empty()) {
      const auto& lead = *d.t.begin();
      auto it = arg.num.t.find(lead.first);
      Rat ratio;
      Poly scaled;
      if (it != arg.num.t.end() && rat_div(it->second, lead.second, ratio) &&
          poly_scale(d, ratio, scaled) && poly_equal(scaled, arg.num)) {
        arg = RatFun{poly_const(ratio), {}};
      }
    }
  }
  if (x.text == "sqrt" || x.text == "root" || x.text == "abs") {
    int64_t deg = 2;
    if (x.text == "root") {
      if (!args[0].den.empty() || !poly_constant(args[0].num, c) || c.d != 1 ||
          c.n < 2 || c.n > 6) {
        return false;
      }
      deg = c.n;
    }
    if (x.text != "abs" && root_of_monomial(x.text, arg, deg, vars, out)) {
      return true;
    }
    side.nonneg = x.text != "root" || deg % 2 == 0;
    Rat ac;
    side.positive = side.nonneg && arg.den.empty() &&
                    poly_constant(arg.num, ac) && ac.n > 0;
    int v = vars.id(name);
    Poly pw, rhs;
    if (arg.den.empty() && poly_pow(poly_var(v), (int)deg, pw)) {
      rhs = arg.num;
      if (x.text == "abs" && !poly_mul(arg.num, arg.num, rhs)) {
        rhs = Poly();
      }
      if (!rhs.t.empty() || poly_is_zero(arg.num)) {
        side.has_eq = poly_sub(pw, rhs, side.eq);
      }
    }
    v = atom(vars, name, side);
    out = RatFun{poly_var(v), {}};
    return true;
  }
  out = RatFun{poly_var(atom(vars, name, side)), {}};
  return true;
}

// A power with a symbolic exponent: b^(e + c) = b^c * [b^e].
bool rf_symbolic_pow(const Expr& e, const Node& x, PolyVars& vars,
                     const std::map<int, Poly>& sub, RatFun& out) {
  RatFun base, ex;
  if (!rf_of(e, x.kids[0], vars, sub, base) ||
      !rf_of(e, x.kids[1], vars, sub, ex) || !ex.den.empty()) {
    return false;
  }
  int64_t c = small_constant(ex.num);
  Poly rest;
  if (!poly_sub(ex.num, poly_const(Rat{c, 1}), rest)) {
    return false;
  }
  RatFun scale;
  if (!rf_powi(base, c, scale)) {
    return false;
  }
  if (poly_is_zero(rest)) {
    out = scale;
    return true;
  }
  PolySide side;
  Rat bc;
  side.positive = base.den.empty() && poly_constant(base.num, bc) && bc.n > 0;
  side.nonneg = side.positive;
  int v = atom(vars, rf_text(base, vars) + "^(" + poly_text(rest, vars) + ")",
               side);
  return rf_mul(RatFun{poly_var(v), {}}, scale, out);
}

// A sum or product with a symbolic upper bound u = base + c: the free value
// S(base) plus (or minus) the last c terms, as in the evaluator.
bool rf_big(const Expr& e, int id, PolyVars& vars,
            const std::map<int, Poly>& sub, RatFun& out) {
  const Node& x = e.n[id];
  bool prod = x.k == N_PROD;
  RatFun lo, hi;
  Rat a;
  if (!rf_of(e, x.kids[0], vars, sub, lo) ||
      !rf_of(e, x.kids[1], vars, sub, hi) || !lo.den.empty() ||
      !hi.den.empty() || !poly_constant(lo.num, a) || a.d != 1) {
    return false;
  }
  int index = vars.id(x.text);
  auto term = [&](const Poly& at, RatFun& t) {
    std::map<int, Poly> s2 = sub;
    s2[index] = at;
    return rf_of(e, x.kids[2], vars, s2, t);
  };
  RatFun acc{poly_const(Rat{prod ? 1 : 0, 1}), {}};
  auto fold = [&](const RatFun& t, bool add) {
    if (prod) {
      RatFun inv;
      return add ? rf_mul(acc, t, acc)
                 : (rf_inverse(t, inv) && rf_mul(acc, inv, acc));
    }
    return rf_add(acc, t, !add, acc);
  };
  Rat u;
  if (poly_constant(hi.num, u)) {
    if (u.d != 1 || u.n - a.n > 200) {
      return false;
    }
    for (int64_t j = a.n; j <= u.n; j++) {
      RatFun t;
      if (!term(poly_const(Rat{j, 1}), t) || !fold(t, true)) {
        return false;
      }
    }
    out = acc;
    return true;
  }
  int64_t c = small_constant(hi.num);
  Poly base;
  if (!poly_sub(hi.num, poly_const(Rat{c, 1}), base)) {
    return false;
  }
  uint64_t key = expr_sum_key(e, id);
  int64_t start = a.n;
  if (vars.lowers) {
    auto it = vars.lowers->find(key);
    if (it != vars.lowers->end() && it->second > start) {
      start = it->second;
    }
  }
  char hex[32];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)key);
  int v = atom(vars,
               std::string(prod ? "prod" : "sum") + "#" + hex + "[" +
                   std::to_string(start) + "](" + poly_text(base, vars) + ")",
               PolySide());
  acc = RatFun{poly_var(v), {}};
  for (int64_t j = a.n; j < start; j++) {
    RatFun t;
    if (!term(poly_const(Rat{j, 1}), t) || !fold(t, true)) {
      return false;
    }
  }
  for (int64_t i = 1; i <= c; i++) {
    Poly at;
    RatFun t;
    if (!poly_add(base, poly_const(Rat{i, 1}), at) || !term(at, t) ||
        !fold(t, true)) {
      return false;
    }
  }
  for (int64_t i = 0; i < -c; i++) {
    Poly at;
    RatFun t;
    if (!poly_sub(base, poly_const(Rat{i, 1}), at) || !term(at, t) ||
        !fold(t, false)) {
      return false;
    }
  }
  out = acc;
  return true;
}

bool rf_of(const Expr& e, int id, PolyVars& vars,
           const std::map<int, Poly>& sub, RatFun& out) {
  const Node& x = e.n[id];
  switch (x.k) {
    case N_CALL:
      return rf_call(e, id, vars, sub, out);
    case N_SUM:
    case N_PROD:
      return rf_big(e, id, vars, sub, out);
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
          !rf_of(e, x.kids[1], vars, sub, ex) || !ex.den.empty()) {
        return false;
      }
      if (!poly_constant(ex.num, k)) {
        return rf_symbolic_pow(e, x, vars, sub, out);
      }
      if (k.d != 1) {
        // b^(p/q) = root(q, b)^p
        std::string name =
            "root(" + std::to_string(k.d) + ", " + rf_text(base, vars) + ")";
        PolySide side;
        side.nonneg = k.d % 2 == 0;
        Rat bc;
        side.positive =
            base.den.empty() && poly_constant(base.num, bc) && bc.n > 0;
        Poly pw;
        if (base.den.empty() && k.d <= 6) {
          int v0 = vars.id(name);
          if (poly_pow(poly_var(v0), (int)k.d, pw)) {
            side.has_eq = poly_sub(pw, base.num, side.eq);
          }
        }
        int v = atom(vars, name, side);
        return rf_powi(RatFun{poly_var(v), {}}, k.n, out);
      }
      if (k.n > POLY_MAX_DEGREE || k.n < -POLY_MAX_DEGREE) {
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

int poly_atom(PolyVars& vars, const std::string& name, const PolySide& side) {
  return atom(vars, name, side);
}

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
