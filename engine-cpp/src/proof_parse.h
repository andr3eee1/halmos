// Proof parser: turns a typed proof (English or Romanian prose with math
// between $...$) into a tree of branches holding ordered claims.
// See docs/proof-engine.md, sections 2 and 3.
//
// Each math segment becomes a claim whose role comes from the connector
// words before it:
//   ASSUME  let, assume, suppose, fie, presupunem, notam, ...
//   CASE    a line starting with case/cazul/if/daca/otherwise/altfel
//   DERIVE  then, so, hence, atunci, deci, rezulta, =>, <=>, ... (default)
// "By X" / "conform X" is kept as a citation hint. "In both cases" /
// "in ambele cazuri" closes the innermost group of cases.
//
// Parsing never judges: it only records structure. Malformed input is
// reported in ProofGraph::errors with a 1-based line and column.
#pragma once
#include <string>
#include <vector>

#include "expr.h"

namespace hm {

enum ProofRole { PR_ASSUME, PR_CASE, PR_DERIVE };

struct ProofClaim {
  int line = 0;  // 1-based
  int col = 0;   // 1-based, in characters of the original line
  int role = PR_DERIVE;
  int branch = 0;
  bool via_arrow = false;  // introduced by =>, <=> or ==>
  // Part of the structure, not a claim to check: the variable or the
  // statement of an induction ("We prove $P(n)$ by induction on $n$").
  bool marker = false;
  // The line calls two numbers coprime ("in lowest terms", "prime intre ele").
  bool coprime = false;
  // The line gives the reason for passing a divisibility from a power to its
  // base: "since 2 is prime", "by Euclid's lemma".
  bool euclid = false;
  // The line applies the pigeonhole principle: its math is rewritten to
  // N > k (m - 1) for N objects in k boxes and a box with at least m.
  // pigeon names the three, e.g. "n + 1 objects, n boxes, at least 2".
  std::string pigeon;
  // The line uses the characteristic equation of a recurrence, or its
  // general solution: its new letters (t, A, B) are introduced.
  bool charac = false;
  // "$x = 2$ works": the value satisfies the problem's conditions; checked
  // by putting it in, not deduced.
  bool satisfies = false;
  // "Let $p$ be the smallest divisor of $n$ greater than $1$": the claims
  // p | n and p > 1 describe p, which exists when n > 1; least_divisor is
  // n as written.
  std::string least_divisor;
  // "$n$ has no prime divisor" (also with "$n >= 2$"): the variable; the
  // judge keeps the statement as such (docs/proof-engine.md, 4zc).
  std::string no_prime;
  // "$a$ has a prime divisor $p$": the claim reads p | a and names the new
  // prime p.
  std::string prime_divisor;
  std::string math;  // the math as parsed (ASCII-normalised)
  std::string cite;  // citation hint, e.g. "am-gm"; may be empty
  Statement stmt;
};

// B_CONTRA: an assumption made for contradiction, up to the line that
// states the contradiction. B_BASE, B_STEP: the base case and the inductive
// step of an induction.
enum BranchKind { B_CASE, B_CONTRA, B_BASE, B_STEP };

struct ProofBranch {
  int parent = -1;  // -1 for the root
  int depth = 0;    // 0 for the root
  int group = -1;   // case split this branch belongs to; -1 for the root
  int line = 0;     // line that opened it; 0 for the root
  int kind = B_CASE;
  std::string label;
  // B_CONTRA opened by a minimal counterexample ("let $n$ be the smallest
  // ... with ...", "fie $n$ cel mai mic ..."): the variable chosen least.
  std::string minimal;
};

enum GroupKind { G_CASES, G_CONTRA, G_INDUCTION };

// A group of sibling cases, closed explicitly ("in both cases") or
// implicitly (a shallower case or the end of the proof). A contradiction
// block is a group with one branch; an induction groups its base cases and
// its step.
struct ProofGroup {
  int parent = 0;      // branch the cases split
  int close_line = 0;  // line of the closing phrase; 0 if implicit
  int kind = G_CASES;
  int open_line = 0;  // line that started it
  std::vector<int> branches;
};

struct ProofError {
  int line = 0;
  int col = 0;
  std::string msg;
};

struct ProofGraph {
  std::vector<ProofBranch> branches;  // branches[0] is the root
  std::vector<ProofGroup> groups;
  std::vector<ProofClaim> claims;
  std::vector<ProofError> errors;
  int qed_line = 0;  // last line carrying "qed", "∎" or "c.t.d."
};

const int PROOF_MAX_BYTES = 65536;
const int PROOF_MAX_LINES = 2000;
const int PROOF_MAX_CLAIMS = 1000;
const int PROOF_MAX_DEPTH = 6;

// Returns false if any error was recorded. The graph is filled either way,
// so the errors can be shown next to everything that did parse.
bool proof_parse(const std::string& text, ProofGraph& g,
                 const ParseOpts* opts = nullptr);
const char* proof_role_text(int role);
// Prose folded the way the parser matches words: lower case, Romanian
// diacritics dropped, other non-ASCII characters turned into spaces.
std::string proof_fold_prose(const std::string& prose);
std::string proof_graph_json(const ProofGraph& g);

}  // namespace hm
