// Exact multivariate polynomials with rational coefficients, and rational
// functions built from them. Used by the inequality checker, which needs
// coefficients (not values at points) to find positivity certificates.
//
// Every operation can fail: on coefficient overflow, or when a result grows
// past POLY_MAX_TERMS terms or POLY_MAX_DEGREE in total degree. Callers then
// give up on the claim instead of guessing.
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "expr.h"
#include "rat.h"

namespace hm {

const int POLY_MAX_TERMS = 3000;
const int POLY_MAX_DEGREE = 16;
const int RATFUN_MAX_DEN = 12;

// (variable index, exponent) pairs, sorted by index, exponents positive.
using Mono = std::vector<std::pair<int, int>>;

struct Poly {
  std::map<Mono, Rat> t;  // only nonzero coefficients
};

// What is known about an atom (a root, a power with a symbolic exponent):
// eq = 0 when has_eq (sqrt(x)^2 - x), and its sign.
struct PolySide {
  int var = -1;
  bool has_eq = false;
  Poly eq;
  bool nonneg = false;
  bool positive = false;
};

// Variable names by index, shared by the polynomials of one context.
// Roots, functions, sums and powers with symbolic exponents become atoms:
// variables named after their (substituted) arguments, so that
// sqrt(x) in two places is one variable and 2^(k+1) is 2 * 2^k.
struct PolyVars {
  std::vector<std::string> names;
  std::vector<PolySide> sides;
  // Sums: the lower bound each summand is rebased to (expr_sum_lowers).
  const std::map<uint64_t, int64_t>* lowers = nullptr;
  int id(const std::string& name);
};

// The variable named `name`, with its side facts recorded the first time.
int poly_atom(PolyVars& vars, const std::string& name, const PolySide& side);

Poly poly_const(Rat c);
Poly poly_var(int id);
bool poly_add(const Poly& a, const Poly& b, Poly& out);
bool poly_sub(const Poly& a, const Poly& b, Poly& out);
bool poly_mul(const Poly& a, const Poly& b, Poly& out);
bool poly_scale(const Poly& a, Rat c, Poly& out);
bool poly_pow(const Poly& a, int k, Poly& out);
bool poly_equal(const Poly& a, const Poly& b);
bool poly_is_zero(const Poly& a);
// True and the value when a is a constant (zero included).
bool poly_constant(const Poly& a, Rat& c);
int mono_degree(const Mono& m);
int poly_degree(const Poly& a);  // -1 for the zero polynomial
// Variables replaced by polynomials: sub[id] when present, else unchanged.
bool poly_subst(const Poly& a, const std::map<int, Poly>& sub, Poly& out);
// The variable indices that occur.
std::vector<int> poly_vars(const Poly& a);
// Every coefficient is an integer.
bool poly_integral(const Poly& a);
// "a^2 - 2ab + b^2"; names longer than one letter are joined with '*'.
std::string poly_text(const Poly& a, const PolyVars& v);
std::string mono_text(const Mono& m, const PolyVars& v);

// num / (den[0] * den[1] * ...). Denominator factors are nonconstant; a
// factor may repeat.
struct RatFun {
  Poly num;
  std::vector<Poly> den;
};

// The expression as a rational function, with variables replaced by the
// polynomials in sub. Fails on symbolic exponents and on the limits above.
bool ratfun_of(const Expr& e, PolyVars& vars, const std::map<int, Poly>& sub,
               RatFun& out);
// a - b and a * b.
bool ratfun_sub(const RatFun& a, const RatFun& b, RatFun& out);
bool ratfun_mul(const RatFun& a, const RatFun& b, RatFun& out);

}  // namespace hm
