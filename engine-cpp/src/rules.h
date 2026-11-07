// The grading rules, built into the judge and applied to every problem. They
// follow how olympiad juries (ONM, and the IMO's marking practice) grade a
// written proof: points come from the marking scheme (the milestones), an
// argument that rests on an error earns nothing, a correct proof loses
// points only for named faults, and what the judge cannot settle goes to a
// person. See docs/proof-engine.md, section 6, and `halmosd rules`.
//
// The checker (proof_check.cpp) detects the events; this table says what
// each one does and how it is explained. Reports cite rules by id.
#pragma once
#include <string>
#include <vector>

namespace hm {

enum RuleAction {
  RA_DEDUCT,      // points off a proof that reaches the goal soundly
  RA_INVALIDATE,  // the step and what rests on it do not count
  RA_REVIEW,      // a person decides
  RA_ACCEPT,      // allowed: no points off
  RA_SCORE,       // how the score itself is formed
};

struct Rule {
  const char* id;
  int action;
  int points;  // RA_DEDUCT: points off each time
  int cap;     // RA_DEDUCT: most points off in one proof under this rule
  // Counted once per proof (per lemma, for lemma_gap), not per occurrence.
  bool once;
  const char* title;     // English
  const char* title_ro;  // Romanian
  const char* text;      // when it applies, in a sentence or two
};

// Version of the rule set, written into every report.
extern const char* const RULES_VERSION;

const std::vector<Rule>& rules_all();
// The rule with this id; aborts on an unknown id (a programming error).
const Rule& rule(const char* id);
// The catalog as JSON: {"version": ..., "rules": [...]}.
std::string rules_json();

}  // namespace hm
