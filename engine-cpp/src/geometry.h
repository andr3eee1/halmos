// Synthetic geometry, checked numerically (docs/proof-engine.md, 4v).
//
// In a geometry problem every single capital letter is a point of the
// plane. Lengths (AB), angles (angle ABC), perpendicular and parallel
// lines and the usual constructions (midpoint, foot, circumcenter, ...)
// are functions of the points' coordinates. A step is checked by sampling
// configurations that satisfy the facts known so far, Newton's method
// pulling random points onto them, and testing the claim in each.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "expr.h"

namespace hm {

// A value: a real number (x), or a point (x, y).
struct GeoVal {
  bool point = false;
  long double x = 0, y = 0;
};

// Values of the variables: points by their letter, real numbers by name.
using GeoEnv = std::map<std::string, GeoVal>;

// A capital letter: a point, in a geometry problem.
bool geo_point_name(const std::string& v);

// The geometry functions, with their number of arguments; 0 if not one.
int geo_arity(const std::string& name);

// "AB" -> dist(A, B), "angle ABC" (or ∠ABC) -> angle(A, B, C),
// "AB ⊥ CD" -> perp(A, B, C, D) = 0, "AB ∥ CD" -> para(A, B, C, D) = 0,
// "triangle ABC ~ triangle DEF" -> similar(A, B, C, D, E, F) = 0 (≅:
// congruent), "°" -> *pi/180. map[i] is the position in src of out[i].
std::string geo_rewrite(const std::string& src, std::vector<int>& map);

// The value of e at env; false where it is undefined (a degenerate
// triangle, parallel lines) or ill-typed (a product of two points).
bool geo_eval(const Expr& e, int id, const GeoEnv& env, GeoVal& out);

// e mentions a point or a geometry function.
bool geo_mentions(const Expr& e, int id);

// A relation between two sides: R_EQ, R_NE, R_LT, R_LE, R_GT, R_GE.
struct GeoRel {
  const Expr* l = nullptr;
  const Expr* r = nullptr;
  int op = 0;
};

// 1 true, 0 false, -1 undefined at env.
int geo_truth(const GeoRel& rel, const GeoEnv& env);

// Up to want configurations of the points and reals in which every
// relation of facts holds; fixed gives variables a set value (parameters).
// Returns false when the facts cannot be evaluated at all.
bool geo_sample(const std::vector<std::string>& points,
                const std::vector<std::string>& reals, const GeoEnv& fixed,
                const std::vector<GeoRel>& facts, int want, uint64_t seed,
                std::vector<GeoEnv>& out);

// A configuration as JSON text, for a counterexample: {"A":"(0.5, 1.2)"}.
std::string geo_env_json(const GeoEnv& env, const GeoEnv& fixed);

}  // namespace hm
