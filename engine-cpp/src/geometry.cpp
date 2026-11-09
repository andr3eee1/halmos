#include "geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hm {

namespace {

const long double kPi = 3.14159265358979323846L;
const long double kTiny = 1e-9L;  // a length this small is degenerate
const long double kTol = 1e-7L;   // relative tolerance of an equation

bool is_cap(char c) {
  return c >= 'A' && c <= 'Z';
}

bool is_word_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '\'';
}

// Set names written with doubled capitals are not segments.
bool set_name(char a, char b) {
  return a == b &&
         (a == 'R' || a == 'Z' || a == 'N' || a == 'Q' || a == 'C' || a == 'P');
}

long double norm(long double x, long double y) {
  return std::sqrt(x * x + y * y);
}

GeoVal pt(long double x, long double y) {
  GeoVal v;
  v.point = true;
  v.x = x;
  v.y = y;
  return v;
}

GeoVal real(long double x) {
  GeoVal v;
  v.x = x;
  return v;
}

// The circumcenter of a, b, c; false when they are collinear.
bool circumcenter(const GeoVal& a, const GeoVal& b, const GeoVal& c,
                  GeoVal& o) {
  long double bx = b.x - a.x, by = b.y - a.y;
  long double cx = c.x - a.x, cy = c.y - a.y;
  long double d = 2 * (bx * cy - by * cx);
  long double s = std::max(bx * bx + by * by, cx * cx + cy * cy);
  if (std::fabs(d) <= kTiny * (1 + s)) {
    return false;
  }
  long double b2 = bx * bx + by * by, c2 = cx * cx + cy * cy;
  o = pt(a.x + (cy * b2 - by * c2) / d, a.y + (bx * c2 - cx * b2) / d);
  return true;
}

// The foot of the perpendicular from p to line ab.
bool foot(const GeoVal& p, const GeoVal& a, const GeoVal& b, GeoVal& f) {
  long double dx = b.x - a.x, dy = b.y - a.y;
  long double l2 = dx * dx + dy * dy;
  if (l2 <= kTiny * kTiny) {
    return false;
  }
  long double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2;
  f = pt(a.x + t * dx, a.y + t * dy);
  return true;
}

bool geo_call(const std::string& f, const std::vector<GeoVal>& a, GeoVal& out) {
  for (auto& v : a) {
    if (!v.point) {
      return false;
    }
  }
  auto len = [&](int i, int j) {
    return norm(a[j].x - a[i].x, a[j].y - a[i].y);
  };
  if (f == "dist") {
    out = real(len(0, 1));
    return true;
  }
  if (f == "angle") {
    long double ux = a[0].x - a[1].x, uy = a[0].y - a[1].y;
    long double vx = a[2].x - a[1].x, vy = a[2].y - a[1].y;
    if (norm(ux, uy) <= kTiny || norm(vx, vy) <= kTiny) {
      return false;
    }
    out = real(std::atan2(std::fabs(ux * vy - uy * vx), ux * vx + uy * vy));
    return true;
  }
  if (f == "area") {
    long double cr = (a[1].x - a[0].x) * (a[2].y - a[0].y) -
                     (a[1].y - a[0].y) * (a[2].x - a[0].x);
    out = real(std::fabs(cr) / 2);
    return true;
  }
  if (f == "perp" || f == "para") {
    long double ux = a[1].x - a[0].x, uy = a[1].y - a[0].y;
    long double vx = a[3].x - a[2].x, vy = a[3].y - a[2].y;
    long double s = norm(ux, uy) * norm(vx, vy);
    if (s <= kTiny * kTiny) {
      return false;
    }
    out = real(f == "perp" ? (ux * vx + uy * vy) / s : (ux * vy - uy * vx) / s);
    return true;
  }
  if (f == "collinear") {
    long double s = len(0, 1) * len(0, 2);
    if (s <= kTiny * kTiny) {
      out = real(0);  // two of the points coincide
      return true;
    }
    long double cr = (a[1].x - a[0].x) * (a[2].y - a[0].y) -
                     (a[1].y - a[0].y) * (a[2].x - a[0].x);
    out = real(cr / s);
    return true;
  }
  if (f == "concyclic") {
    GeoVal o;
    if (!circumcenter(a[0], a[1], a[2], o)) {
      return false;
    }
    long double r = norm(a[0].x - o.x, a[0].y - o.y);
    out = real((norm(a[3].x - o.x, a[3].y - o.y) - r) / r);
    return true;
  }
  if (f == "similar" || f == "congruent") {
    long double p[3] = {len(0, 1), len(1, 2), len(2, 0)};
    long double q[3] = {len(3, 4), len(4, 5), len(5, 3)};
    if (std::min({p[0], p[1], p[2], q[0], q[1], q[2]}) <= kTiny) {
      return false;
    }
    long double s = 0;
    if (f == "congruent") {
      for (int i = 0; i < 3; i++) {
        s += std::fabs(p[i] - q[i]);
      }
      out = real(s / (p[0] + p[1] + p[2]));
    } else {
      long double r0 = p[0] / q[0];
      out = real((std::fabs(p[1] / q[1] - r0) + std::fabs(p[2] / q[2] - r0)) /
                 r0);
    }
    return true;
  }
  if (f == "midpoint") {
    out = pt((a[0].x + a[1].x) / 2, (a[0].y + a[1].y) / 2);
    return true;
  }
  if (f == "centroid") {
    out = pt((a[0].x + a[1].x + a[2].x) / 3, (a[0].y + a[1].y + a[2].y) / 3);
    return true;
  }
  if (f == "circumcenter") {
    return circumcenter(a[0], a[1], a[2], out);
  }
  if (f == "orthocenter") {
    GeoVal o;
    if (!circumcenter(a[0], a[1], a[2], o)) {
      return false;
    }
    out = pt(a[0].x + a[1].x + a[2].x - 2 * o.x,
             a[0].y + a[1].y + a[2].y - 2 * o.y);
    return true;
  }
  if (f == "incenter") {
    long double la = len(1, 2), lb = len(2, 0), lc = len(0, 1);
    long double s = la + lb + lc;
    GeoVal o;
    if (!circumcenter(a[0], a[1], a[2], o)) {
      return false;  // collinear: no triangle
    }
    out = pt((la * a[0].x + lb * a[1].x + lc * a[2].x) / s,
             (la * a[0].y + lb * a[1].y + lc * a[2].y) / s);
    return true;
  }
  if (f == "foot") {
    return foot(a[0], a[1], a[2], out);
  }
  if (f == "reflect") {
    GeoVal m;
    if (!foot(a[0], a[1], a[2], m)) {
      return false;
    }
    out = pt(2 * m.x - a[0].x, 2 * m.y - a[0].y);
    return true;
  }
  if (f == "intersect") {
    long double ux = a[1].x - a[0].x, uy = a[1].y - a[0].y;
    long double vx = a[3].x - a[2].x, vy = a[3].y - a[2].y;
    long double d = ux * vy - uy * vx;
    if (std::fabs(d) <= kTiny * (1 + norm(ux, uy) * norm(vx, vy))) {
      return false;
    }
    long double t = ((a[2].x - a[0].x) * vy - (a[2].y - a[0].y) * vx) / d;
    out = pt(a[0].x + t * ux, a[0].y + t * uy);
    return true;
  }
  return false;
}

// A small, fixed random source: the same proof always gets the same points.
struct Rng {
  uint64_t s;

  explicit Rng(uint64_t seed)
      : s(seed * 2654435761ULL + 0x9E3779B97F4A7C15ULL) {}

  long double uniform(long double lo, long double hi) {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return lo + (hi - lo) * (long double)(s >> 11) / (long double)(1ULL << 53);
  }
};

// Degenerate configurations: two points that coincide, or three on a line,
// in some of the configurations but not all. What the facts force (M on
// BC for a midpoint) holds in every one; what holds only sometimes is a
// degenerate branch of the facts (A, B, C on one line satisfies "D on AB,
// E on AC, DE ∥ BC" too), and those configurations are dropped.
void drop_degenerate(const std::vector<std::string>& points,
                     std::vector<GeoEnv>& envs) {
  size_t np = points.size();
  if (envs.size() < 2 || np < 2) {
    return;
  }
  // Per configuration, which pairs and triples are degenerate.
  std::vector<std::vector<bool>> deg(envs.size());
  for (size_t e = 0; e < envs.size(); e++) {
    std::vector<GeoVal> p;
    long double scale = 1;
    for (auto& name : points) {
      p.push_back(envs[e].at(name));
      scale = std::max({scale, std::fabs(p.back().x), std::fabs(p.back().y)});
    }
    long double eps = 1e-6L * scale;
    for (size_t i = 0; i < np; i++) {
      for (size_t j = i + 1; j < np; j++) {
        deg[e].push_back(norm(p[i].x - p[j].x, p[i].y - p[j].y) <= eps);
        for (size_t k = j + 1; k < np; k++) {
          long double ux = p[j].x - p[i].x, uy = p[j].y - p[i].y;
          long double vx = p[k].x - p[i].x, vy = p[k].y - p[i].y;
          long double s = std::max(ux * ux + uy * uy, vx * vx + vy * vy);
          deg[e].push_back(std::fabs(ux * vy - uy * vx) <= 1e-6L * s);
        }
      }
    }
  }
  size_t m = deg[0].size();
  std::vector<int> count(m, 0);
  for (auto& d : deg) {
    for (size_t q = 0; q < m; q++) {
      count[q] += d[q];
    }
  }
  std::vector<GeoEnv> kept;
  for (size_t e = 0; e < envs.size(); e++) {
    bool sporadic = false;
    for (size_t q = 0; q < m && !sporadic; q++) {
      sporadic = deg[e][q] && count[q] < (int)envs.size();
    }
    if (!sporadic) {
      kept.push_back(envs[e]);
    }
  }
  envs = kept;
}

}  // namespace

bool geo_point_name(const std::string& v) {
  return v.size() == 1 && is_cap(v[0]);
}

int geo_arity(const std::string& name) {
  static const std::map<std::string, int> kArity = {
      {"dist", 2},        {"angle", 3},    {"area", 3},
      {"perp", 4},        {"para", 4},     {"collinear", 3},
      {"concyclic", 4},   {"similar", 6},  {"congruent", 6},
      {"midpoint", 2},    {"centroid", 3}, {"circumcenter", 3},
      {"orthocenter", 3}, {"incenter", 3}, {"foot", 3},
      {"reflect", 3},     {"intersect", 4}};
  auto it = kArity.find(name);
  return it == kArity.end() ? 0 : it->second;
}

std::string geo_rewrite(const std::string& s, std::vector<int>& map) {
  std::string out;
  map.clear();
  size_t n = s.size();
  auto emit = [&](const std::string& t, size_t at) {
    out += t;
    map.insert(map.end(), t.size(), (int)at);
  };
  auto boundary_before = [&](size_t i) {
    return i == 0 || !is_word_char(s[i - 1]);
  };
  auto skip = [&](size_t i) {
    while (i < n && s[i] == ' ') {
      i++;
    }
    return i;
  };
  // k capitals at i, standing alone.
  auto caps = [&](size_t i, size_t k) {
    if (i + k > n || !boundary_before(i)) {
      return false;
    }
    for (size_t j = 0; j < k; j++) {
      if (!is_cap(s[i + j])) {
        return false;
      }
    }
    return i + k == n || (!is_word_char(s[i + k]) && s[i + k] != '(');
  };
  auto word = [&](size_t i, const char* w) {
    size_t len = strlen(w);
    return boundary_before(i) && s.compare(i, len, w) == 0 &&
           (i + len == n || !is_word_char(s[i + len]));
  };
  auto args = [&](size_t i, size_t k) {
    std::string a;
    for (size_t j = 0; j < k; j++) {
      a += (j ? ", " : "") + std::string(1, s[i + j]);
    }
    return a;
  };
  // "triangle ABC", "△ABC" or "ABC": the end, and the letters at *at.
  auto triangle = [&](size_t i, size_t& at) {
    if (word(i, "triangle")) {
      i = skip(i + 8);
    } else if (s.compare(i, 3, "\xE2\x96\xB3") == 0) {
      i = skip(i + 3);
    }
    if (!caps(i, 3)) {
      return (size_t)0;
    }
    at = i;
    return i + 3;
  };
  size_t i = 0;
  while (i < n) {
    // angle ABC, ∠ABC
    size_t after = 0;
    if (word(i, "angle") || word(i, "measuredangle")) {
      after = i + (s[i] == 'a' ? 5 : 13);
    } else if (s.compare(i, 3, "\xE2\x88\xA0") == 0) {
      after = i + 3;
    }
    if (after) {
      size_t j = skip(after);
      if (caps(j, 3)) {
        emit("angle(" + args(j, 3) + ")", i);
        i = j + 3;
        continue;
      }
    }
    if (s.compare(i, 2, "\xC2\xB0") == 0) {
      emit("*pi/180", i);
      i += 2;
      continue;
    }
    // triangle ABC ~ triangle DEF; ≅ for congruent.
    size_t t1 = 0, e1 = triangle(i, t1);
    if (e1) {
      size_t j = skip(e1);
      const char* rel = nullptr;
      size_t rl = 0;
      if (j < n && s[j] == '~') {
        rel = "similar";
        rl = 1;
      } else if (s.compare(j, 3, "\xE2\x88\xBC") == 0) {  // ∼
        rel = "similar";
        rl = 3;
      } else if (s.compare(j, 3, "\xE2\x89\x85") == 0) {  // ≅
        rel = "congruent";
        rl = 3;
      } else if (word(j, "sim")) {
        rel = "similar";
        rl = 3;
      } else if (word(j, "cong")) {
        rel = "congruent";
        rl = 4;
      }
      size_t t2 = 0, e2 = rel ? triangle(skip(j + rl), t2) : 0;
      if (e2) {
        emit(
            std::string(rel) + "(" + args(t1, 3) + ", " + args(t2, 3) + ") = 0",
            i);
        i = e2;
        continue;
      }
    }
    // AB ⊥ CD, AB ∥ CD
    if (caps(i, 2) && !set_name(s[i], s[i + 1])) {
      size_t j = skip(i + 2);
      const char* rel = nullptr;
      size_t rl = 0;
      if (s.compare(j, 3, "\xE2\x8A\xA5") == 0) {
        rel = "perp";
        rl = 3;
      } else if (s.compare(j, 3, "\xE2\x88\xA5") == 0) {
        rel = "para";
        rl = 3;
      } else if (word(j, "perp")) {
        rel = "perp";
        rl = 4;
      } else if (word(j, "parallel")) {
        rel = "para";
        rl = 8;
      } else if (s.compare(j, 2, "||") == 0) {
        rel = "para";
        rl = 2;
      }
      size_t k = rel ? skip(j + rl) : 0;
      if (rel && caps(k, 2)) {
        emit(std::string(rel) + "(" + args(i, 2) + ", " + args(k, 2) + ") = 0",
             i);
        i = k + 2;
        continue;
      }
      emit("dist(" + args(i, 2) + ")", i);
      i += 2;
      continue;
    }
    emit(std::string(1, s[i]), i);
    i++;
  }
  return out;
}

bool geo_mentions(const Expr& e, int id) {
  const Node& x = e.n[id];
  if (x.k == N_VAR && geo_point_name(x.text)) {
    return true;
  }
  if (x.k == N_CALL && geo_arity(x.text) > 0) {
    return true;
  }
  for (int k : x.kids) {
    if (geo_mentions(e, k)) {
      return true;
    }
  }
  return false;
}

bool geo_eval(const Expr& e, int id, const GeoEnv& env, GeoVal& out) {
  const Node& x = e.n[id];
  if (x.k == N_SUM || x.k == N_PROD) {
    return false;
  }
  std::vector<GeoVal> a;
  for (int k : x.kids) {
    GeoVal v;
    if (!geo_eval(e, k, env, v)) {
      return false;
    }
    a.push_back(v);
  }
  switch (x.k) {
    case N_NUM:
      out = real(std::strtold(x.text.c_str(), nullptr));
      return true;
    case N_VAR: {
      auto it = env.find(x.text);
      if (it == env.end()) {
        return false;
      }
      out = it->second;
      return true;
    }
    case N_ADD:
    case N_SUB:
      out = a[0];
      for (size_t i = 1; i < a.size(); i++) {
        if (a[i].point != out.point) {
          return false;
        }
        long double s = x.k == N_ADD ? 1 : -1;
        out.x += s * a[i].x;
        out.y += s * a[i].y;
      }
      return true;
    case N_MUL: {
      out = real(1);
      for (auto& v : a) {
        if (v.point && out.point) {
          return false;
        }
        if (v.point) {
          out = pt(out.x * v.x, out.x * v.y);
        } else {
          out.x *= v.x;
          out.y *= v.x;
        }
      }
      return true;
    }
    case N_DIV:
      if (a[1].point || std::fabs(a[1].x) <= 1e-300L) {
        return false;
      }
      out = a[0];
      out.x /= a[1].x;
      out.y /= a[1].x;
      return true;
    case N_NEG:
      out = a[0];
      out.x = -out.x;
      out.y = -out.y;
      return true;
    case N_POW:
      if (a[0].point || a[1].point) {
        return false;
      }
      out = real(std::pow(a[0].x, a[1].x));
      return std::isfinite(out.x);
    case N_CALL: {
      if (geo_arity(x.text) > 0) {
        return (int)a.size() == geo_arity(x.text) && geo_call(x.text, a, out);
      }
      if (x.text == "pi" && a.empty()) {
        out = real(kPi);
        return true;
      }
      if (a.size() != 1 || a[0].point) {
        return false;
      }
      long double v = a[0].x;
      if (x.text == "sqrt" && v >= 0) {
        out = real(std::sqrt(v));
      } else if (x.text == "abs") {
        out = real(std::fabs(v));
      } else if (x.text == "sin") {
        out = real(std::sin(v));
      } else if (x.text == "cos") {
        out = real(std::cos(v));
      } else if (x.text == "tan") {
        out = real(std::tan(v));
      } else {
        return false;
      }
      return std::isfinite(out.x);
    }
    default:
      return false;
  }
}

int geo_truth(const GeoRel& rel, const GeoEnv& env) {
  GeoVal l, r;
  if (!geo_eval(*rel.l, rel.l->root, env, l) ||
      !geo_eval(*rel.r, rel.r->root, env, r) || l.point != r.point) {
    return -1;
  }
  long double scale =
      1 + std::fabs(l.x) + std::fabs(l.y) + std::fabs(r.x) + std::fabs(r.y);
  long double gap = norm(l.x - r.x, l.y - r.y);
  bool eq = gap <= kTol * scale;
  if (rel.op == R_EQ) {
    return eq ? 1 : 0;
  }
  if (rel.op == R_NE) {
    return eq ? 0 : 1;
  }
  if (l.point) {
    return -1;
  }
  switch (rel.op) {
    case R_LT:
      return !eq && l.x < r.x ? 1 : 0;
    case R_LE:
      return eq || l.x < r.x ? 1 : 0;
    case R_GT:
      return !eq && l.x > r.x ? 1 : 0;
    case R_GE:
      return eq || l.x > r.x ? 1 : 0;
    default:
      return -1;
  }
}

bool geo_sample(const std::vector<std::string>& points,
                const std::vector<std::string>& reals, const GeoEnv& fixed,
                const std::vector<GeoRel>& facts, int want, uint64_t seed,
                std::vector<GeoEnv>& out) {
  out.clear();
  size_t n = 2 * points.size() + reals.size();
  std::vector<const GeoRel*> eqs;
  for (auto& f : facts) {
    if (f.op == R_EQ) {
      eqs.push_back(&f);
    }
  }
  auto env_of = [&](const std::vector<long double>& u) {
    GeoEnv env = fixed;
    for (size_t i = 0; i < points.size(); i++) {
      env[points[i]] = pt(u[2 * i], u[2 * i + 1]);
    }
    for (size_t i = 0; i < reals.size(); i++) {
      env[reals[i]] = real(u[2 * points.size() + i]);
    }
    return env;
  };
  // The equations' residuals at u, two for an equation of points.
  auto residuals = [&](const std::vector<long double>& u,
                       std::vector<long double>& r) {
    r.clear();
    GeoEnv env = env_of(u);
    for (auto* f : eqs) {
      GeoVal l, rv;
      if (!geo_eval(*f->l, f->l->root, env, l) ||
          !geo_eval(*f->r, f->r->root, env, rv) || l.point != rv.point) {
        return false;
      }
      r.push_back(l.x - rv.x);
      if (l.point) {
        r.push_back(l.y - rv.y);
      }
    }
    return true;
  };
  auto size_of = [](const std::vector<long double>& r) {
    long double s = 0;
    for (auto v : r) {
      s += v * v;
    }
    return s;
  };
  Rng rng(seed);
  bool evaluated = eqs.empty();
  int attempts = want * 12;
  long budget = 4000000;  // evaluations of the residuals, all attempts
  for (int t = 0; t < attempts && (int)out.size() < want && budget > 0; t++) {
    std::vector<long double> u(n), r;
    for (auto& v : u) {
      v = rng.uniform(-2, 2);
    }
    bool ok = residuals(u, r);
    budget--;
    for (int it = 0; ok && it < 60 && budget > 0; it++) {
      long double cur = size_of(r);
      if (cur <= 1e-26L) {
        break;
      }
      size_t m = r.size();
      // The Jacobian, by central differences.
      std::vector<std::vector<long double>> J(m, std::vector<long double>(n));
      std::vector<long double> rp, rm;
      for (size_t j = 0; j < n && ok; j++) {
        long double h = 1e-7L * (1 + std::fabs(u[j]));
        long double keep = u[j];
        u[j] = keep + h;
        ok = residuals(u, rp);
        u[j] = keep - h;
        ok = ok && residuals(u, rm);
        u[j] = keep;
        budget -= 2;
        for (size_t i = 0; ok && i < m; i++) {
          J[i][j] = (rp[i] - rm[i]) / (2 * h);
        }
      }
      if (!ok) {
        break;
      }
      // The least-norm step: dx = -J^T (J J^T + lambda I)^-1 r.
      std::vector<std::vector<long double>> A(m,
                                              std::vector<long double>(m + 1));
      long double diag = 0;
      for (size_t i = 0; i < m; i++) {
        for (size_t k = 0; k < m; k++) {
          long double s = 0;
          for (size_t j = 0; j < n; j++) {
            s += J[i][j] * J[k][j];
          }
          A[i][k] = s;
        }
        diag = std::max(diag, A[i][i]);
        A[i][m] = r[i];
      }
      for (size_t i = 0; i < m; i++) {
        A[i][i] += 1e-12L * (1 + diag);
      }
      for (size_t c = 0; c < m && ok; c++) {
        size_t p = c;
        for (size_t i = c + 1; i < m; i++) {
          if (std::fabs(A[i][c]) > std::fabs(A[p][c])) {
            p = i;
          }
        }
        std::swap(A[c], A[p]);
        if (std::fabs(A[c][c]) <= 1e-300L) {
          ok = false;
          break;
        }
        for (size_t i = 0; i < m; i++) {
          if (i == c) {
            continue;
          }
          long double q = A[i][c] / A[c][c];
          for (size_t k = c; k <= m; k++) {
            A[i][k] -= q * A[c][k];
          }
        }
      }
      if (!ok) {
        break;
      }
      std::vector<long double> dx(n, 0);
      for (size_t i = 0; i < m; i++) {
        long double y = A[i][m] / A[i][i];
        for (size_t j = 0; j < n; j++) {
          dx[j] -= J[i][j] * y;
        }
      }
      // Halve the step until the residual shrinks.
      long double step = 1;
      bool better = false;
      std::vector<long double> v(n);
      while (step > 1e-4L && !better) {
        for (size_t j = 0; j < n; j++) {
          v[j] = u[j] + step * dx[j];
        }
        budget--;
        if (residuals(v, rp) && size_of(rp) < cur) {
          better = true;
        } else {
          step /= 2;
        }
      }
      if (!better) {
        break;
      }
      u = v;
      r = rp;
    }
    if (!ok) {
      continue;
    }
    evaluated = true;
    bool far = false;
    for (auto v : u) {
      far = far || !std::isfinite(v) || std::fabs(v) > 1e3L;
    }
    if (far) {
      continue;
    }
    GeoEnv env = env_of(u);
    bool holds = true;
    for (auto& f : facts) {
      holds = holds && geo_truth(f, env) == 1;
    }
    if (holds) {
      out.push_back(env);
    }
  }
  drop_degenerate(points, out);
  return evaluated;
}

std::string geo_env_json(const GeoEnv& env, const GeoEnv& fixed) {
  std::string o = "{";
  bool first = true;
  char buf[96];
  for (auto& kv : env) {
    if (fixed.count(kv.first)) {
      continue;
    }
    if (kv.second.point) {
      snprintf(buf, sizeof buf, "(%.4Lg, %.4Lg)", kv.second.x, kv.second.y);
    } else {
      snprintf(buf, sizeof buf, "%.4Lg", kv.second.x);
    }
    o += (first ? "\"" : ",\"") + kv.first + "\":\"" + buf + "\"";
    first = false;
  }
  return o + "}";
}

}  // namespace hm
