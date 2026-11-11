// Proof checking, v1: algebra. Takes a typed proof, verifies every claim of
// its proof graph (proof_parse.h) with deterministic algebra, and grades it.
// See docs/proof-engine.md, sections 4 to 6.
//
// A claim passes only through a sound tactic, tried in this order:
//   identity      both sides agree everywhere (after substitution)
//   rewrite       a constant multiple of one known fact
//   combination   a linear combination of known facts
//   multiply      a known fact multiplied by an expression
//   divide        a known fact divided by an expression shown to be nonzero
//   zero product  "ab = 0, so a = 0 or b = 0"
//   cases         the claim holds in every case of an exhaustive case split
// Definitions ("Let t = x + 1/x") and solved values inside a branch ("x = 2")
// are substituted before any test. Every test runs at random points modulo
// two primes (1e9+7 and 998244353).
//
// A claim that no tactic verifies is Wrong only with a counterexample: small
// integers that satisfy every known fact and break the claim. Dividing by an
// expression that can be zero is a domain error only with such a point.
// Otherwise the claim goes to human review.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "equiv.h"

namespace hm {

struct ProofSpec {
  // Free variables of the problem. Empty: those of the hypotheses and goal.
  std::vector<std::string> variables;
  std::vector<std::string> hypotheses;  // statements given by the problem
  std::string goal;                     // an equation or a disjunction of them
  // "Find all x such that ...": the unknowns to determine. The goal is
  // then empty and the proof's answer (x = a or x = b ...) takes its place.
  std::vector<std::string> find;
  // "Find the minimum (maximum) of E": the expression. The goal is then
  // empty and the proof's bound E >= m (E <= m) with a point of equality
  // takes its place.
  std::string minimize, maximize;
  bool strict = false;    // scoring: strict or milestones
  bool integers = false;  // domain: every problem variable is an integer
  int max_step = 40;      // largest step size; 0 = no limit
  // Inequalities: most nonlinear terms (products, squares) in the
  // certificate of one step; 0 = no limit. A cited inequality doubles it.
  int max_terms = 4;
  // Functions and sequences the problem talks about, as single letters:
  // f(x), a_n.
  std::vector<std::string> functions;
  // Variables the hypotheses hold for all values of (functional equations,
  // recurrences), and conditions on them ("x > 0").
  std::vector<std::string> forall;
  std::vector<std::string> forall_where;
  // Complex numbers (points, for the complex-number method): conj(z) is
  // their conjugate, i the imaginary unit, |z| = sqrt(z conj(z)).
  std::vector<std::string> complex;
  // Synthetic geometry: capitals are points of the plane (4v).
  bool geometry = false;
};

struct ProofMilestone {
  int ordinal = 0;
  std::string relation;  // an equation
  int points = 0;
};

struct ProofCheckIn {
  std::string text;
  ProofSpec spec;
  std::vector<ProofMilestone> milestones;
  std::vector<Binding> params;  // instance parameters: constants everywhere
  uint64_t seed = 0;
  int64_t budget = 4000000;  // expression evaluations; then human review
  // Lines a reviewer accepted: steps there that would go to review count as
  // verified instead.
  std::vector<int> accepted_lines;
  // Lines whose steps to review count as wrong (the "reject" outcome of a
  // review hint, docs/proof-engine.md 6).
  std::vector<int> rejected_lines;
  // The optional reader (docs/proof-reader.md): one sentence of the proof
  // in, its claims out as {"claims":[{"role":"derive","math":"..."}]}, or
  // "" when it has none. Lines the checker leaves undecided are rewritten
  // from it, and a rewrite is kept only if the checker verifies it.
  // variant 0 is the reading; variant 1, a differently worded prompt,
  // confirms a false claim before it counts as the student's own.
  std::function<std::string(const std::string&, int)> reader;
  int reader_lines = 6;  // at most this many lines go to the reader
  // Lines rewritten by the reader: line -> the sentence as written.
  std::map<int, std::string> read_lines;
};

struct ProofCheckOut {
  bool review = false;  // true: a person decides; verdict and score unset
  std::string verdict;  // verdict_code label
  int score = 0;
  std::string report;  // JSON object
};

// Reads {"variables": [...], "hypotheses": [...], "goal": "..."}.
bool proof_spec_from_json(const std::string& json, ProofSpec& s,
                          std::string& err);
ProofCheckOut proof_check(const ProofCheckIn& in);

}  // namespace hm
