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
  std::string math;        // the math as parsed (ASCII-normalised)
  std::string cite;        // citation hint, e.g. "am-gm"; may be empty
  Statement stmt;
};

struct ProofBranch {
  int parent = -1;  // -1 for the root
  int depth = 0;    // 0 for the root
  int group = -1;   // case split this branch belongs to; -1 for the root
  int line = 0;     // line that opened it; 0 for the root
  std::string label;
};

// A group of sibling cases, closed explicitly ("in both cases") or
// implicitly (a shallower case or the end of the proof).
struct ProofGroup {
  int parent = 0;      // branch the cases split
  int close_line = 0;  // line of the closing phrase; 0 if implicit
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
bool proof_parse(const std::string& text, ProofGraph& g);
const char* proof_role_text(int role);
std::string proof_graph_json(const ProofGraph& g);

}  // namespace hm
