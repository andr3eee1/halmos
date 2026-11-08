#include "rules.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "json.h"

namespace hm {

const char* const RULES_VERSION = "olympiad/1";

const std::vector<Rule>& rules_all() {
  static const std::vector<Rule> rules = {
      // ---------------------------------------------------- the score
      {"barem", RA_SCORE, 0, 0, false, "Points come from the marking scheme",
       "Punctajul vine din barem",
       "An incomplete proof scores the milestones its sound steps reach, at "
       "most 6 points; only a complete proof scores 7."},
      {"complete", RA_SCORE, 0, 0, false, "A complete proof starts from 7",
       "O demonstratie completa porneste de la 7",
       "A proof whose sound steps state the goal scores 7, less the "
       "deductions below, and never less than its milestones."},
      {"strict", RA_SCORE, 0, 0, false, "Strict problems",
       "Probleme cu punctare stricta",
       "On a problem marked strict, any wrong step scores 0."},

      // ------------------------------------------------------ errors
      {"wrong_needed", RA_INVALIDATE, 0, 0, false,
       "An error the argument rests on",
       "O greseala pe care se sprijina "
       "rationamentul",
       "A step that is false (the report shows a counterexample) invalidates "
       "every later step that needs it, and whatever needs those. The goal "
       "counts only if sound steps state it."},
      {"independent", RA_ACCEPT, 0, 0, false,
       "Parts that do not rest on an error keep their credit",
       "Partile care nu depind de greseala isi pastreaza punctele",
       "A step that holds without the wrong one keeps its status and its "
       "milestone points."},
      {"slip", RA_DEDUCT, 1, 2, false, "A slip the proof does not need",
       "O greseala de calcul de care demonstratia nu depinde",
       "A false step that nothing on the way to the goal needs (a side "
       "computation), in a proof that still reaches the goal soundly: 1 "
       "point each, at most 2."},
      {"division_slip", RA_DEDUCT, 1, 2, false,
       "A division by a possible zero the proof does not need",
       "O impartire la o expresie care poate fi zero, de care demonstratia "
       "nu depinde",
       "Dividing by an expression that can be zero, where the goal does not "
       "need the result: 1 point each, at most 2 (with slips)."},
      {"circular", RA_INVALIDATE, 0, 0, false, "Circular reasoning",
       "Rationament circular",
       "Assuming what is to be proved, or using it as known. Steps that "
       "need it do not count; an announcement nothing uses costs nothing."},

      // ------------------------------------------- gaps in a true proof
      {"lemma_gap", RA_DEDUCT, 2, 2, true,
       "A known lemma used without its reason",
       "O lema cunoscuta folosita fara justificare",
       "\"a^2 is even, so a is even\": a prime dividing a power divides the "
       "base (Euclid's lemma). Give the reason (\"since 2 is prime\") or "
       "prove it. 2 points, once per lemma."},
      {"missing_base_case", RA_DEDUCT, 1, 1, true,
       "Induction without a base "
       "case",
       "Inductie fara verificare",
       "The inductive step is right and the base case is true, but the proof "
       "never checks it: 1 point."},
      {"attainment", RA_DEDUCT, 2, 2, true,
       "The extreme value is never shown to be attained",
       "Nu se arata ca valoarea extrema este atinsa",
       "A minimum (maximum) is a bound that is reached: give the point of "
       "equality (\"with equality for x = 1\"). Without it the bound alone "
       "is proved: 2 points."},
      {"unexplained_inequality", RA_DEDUCT, 1, 2, false,
       "A large inequality step without its reason",
       "Un pas mare de inegalitate fara justificare",
       "A true inequality step bigger than the judge accepts unexplained, "
       "with no named inequality (\"By AM-GM\"): 1 point each, at most 2. "
       "The goal itself, stated in one step, is not a proof and goes to "
       "review."},

      // -------------------------------------------- accepted on purpose
      {"wlog", RA_ACCEPT, 0, 0, false, "Without loss of generality",
       "Fara a restrange generalitatea",
       "Assuming an order of variables (a >= b, a >= b >= c) is allowed when "
       "the problem is symmetric in them; otherwise it is an assumption the "
       "problem does not give."},
      {"named_result", RA_ACCEPT, 0, 0, false, "Named results",
       "Rezultate cunoscute",
       "Citing a known inequality (\"By AM-GM\", \"By Cauchy-Schwarz\") "
       "allows a step twice as large; citing Euclid's lemma or that 2 is "
       "prime justifies passing a divisibility to the base."},
      {"irrelevant", RA_ACCEPT, 0, 0, false, "Extra correct statements",
       "Afirmatii corecte in plus",
       "Correct statements the proof does not need cost nothing."},
      {"appeal", RA_ACCEPT, 0, 0, false, "Appeals", "Contestatii",
       "A reviewer may accept a flagged line: a step in review then counts "
       "as verified, and a gap loses its deduction."},

      // ------------------------------------------------ for a person
      {"unverified", RA_REVIEW, 0, 0, false, "A step the judge cannot check",
       "Un pas pe care judge-ul nu il poate verifica",
       "A step no tactic verifies and no counterexample refutes goes to a "
       "reviewer; the check goes on as if it were accepted."},
      {"step_too_large", RA_REVIEW, 0, 0, false,
       "An algebra step too large to follow", "Un pas de calcul prea mare",
       "A true identity that rewrites too much at once (more than the "
       "problem's step limit) goes to a reviewer."},
      {"unsupported_assumption", RA_REVIEW, 0, 0, false,
       "An assumption the problem does not give",
       "O presupunere pe care problema nu o da",
       "Assuming something that does not follow (and is not a symmetric "
       "order of variables) goes to a reviewer."},
      {"contradiction_not_shown", RA_REVIEW, 0, 0, false,
       "A contradiction that is not shown", "O contradictie nearatata",
       "A proof by contradiction whose facts do not visibly conflict goes to "
       "a reviewer."},
      {"incomplete_cases", RA_REVIEW, 0, 0, false, "Cases that miss values",
       "Cazuri care nu acopera toate valorile",
       "A case split that leaves values out goes to a reviewer, who weighs "
       "the missing case."},
  };
  return rules;
}

const Rule& rule(const char* id) {
  for (const Rule& r : rules_all()) {
    if (strcmp(r.id, id) == 0) {
      return r;
    }
  }
  fprintf(stderr, "unknown grading rule '%s'\n", id);
  abort();
}

static const char* action_text(int a) {
  static const char* n[] = {"deduct", "invalidate", "review", "accept",
                            "score"};
  return n[a];
}

std::string rules_json() {
  std::string o = "{\"version\":" + json_quote(RULES_VERSION) + ",\"rules\":[";
  const std::vector<Rule>& rs = rules_all();
  for (size_t i = 0; i < rs.size(); i++) {
    const Rule& r = rs[i];
    o += i ? "," : "";
    o += "{\"id\":" + json_quote(r.id) +
         ",\"action\":" + json_quote(action_text(r.action));
    if (r.action == RA_DEDUCT) {
      o += ",\"points\":" + std::to_string(r.points) +
           ",\"cap\":" + std::to_string(r.cap) +
           ",\"once\":" + (r.once ? "true" : "false");
    }
    o += ",\"title\":" + json_quote(r.title) +
         ",\"title_ro\":" + json_quote(r.title_ro) +
         ",\"text\":" + json_quote(r.text) + "}";
  }
  return o + "]}";
}

}  // namespace hm
