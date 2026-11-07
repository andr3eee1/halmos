#include <string>

#include "check.h"
#include "judge.h"
#include "lp.h"
#include "poly.h"
#include "proof_check.h"

using namespace hm;

namespace {

struct Run {
  ProofCheckOut o;
  std::string report;

  bool has(const std::string& s) const {
    return report.find(s) != std::string::npos;
  }
};

Run check(const std::string& text, std::vector<std::string> hyps,
          const std::string& goal, std::vector<ProofMilestone> miles = {},
          bool strict = false, int max_step = 40, int64_t budget = 4000000) {
  ProofCheckIn in;
  in.text = text;
  in.spec.hypotheses = std::move(hyps);
  in.spec.goal = goal;
  in.spec.strict = strict;
  in.spec.max_step = max_step;
  in.milestones = std::move(miles);
  in.seed = 42;
  in.budget = budget;
  Run r;
  r.o = proof_check(in);
  r.report = r.o.report;
  return r;
}

const char* kQuadratic =
    "Fie $x$ cu $x^2 - 5x + 6 = 0$.\n"
    "Atunci $(x - 2)(x - 3) = 0$.\n"
    "Cazul 1: $x - 2 = 0$, deci $x = 2$.\n"
    "Cazul 2: $x - 3 = 0$, deci $x = 3$.\n"
    "În ambele cazuri $x = 2$ sau $x = 3$. ∎\n";

void test_worked_example() {
  // Finding one root is worth 3 points.
  std::vector<ProofMilestone> m = {{1, "x = 2", 3}};
  Run r = check(kQuadratic, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", m);
  CHECK(!r.o.review);
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK_EQ(r.o.score, 7);
  CHECK(r.has("\"tactic\":\"rewrite\""));
  CHECK(r.has("\"milestones\":[{\"ordinal\":1,\"line\":3,\"points\":3}]"));
  CHECK(r.has("\"goal\":{\"reached\":true}"));
  CHECK(r.has("\"first_issue\":null"));

  // A wrong value in case 2: x = 3 satisfies the case and breaks "x = 4".
  std::string bad = kQuadratic;
  bad.replace(bad.find("deci $x = 3$"), 12, "deci $x = 4$");
  Run w = check(bad, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", m);
  CHECK_EQ(w.o.verdict, std::string("partial"));
  CHECK_EQ(w.o.score, 3);
  CHECK(w.has("\"status\":\"wrong\""));
  CHECK(w.has("\"witness\":{\"x\":\"3\"},\"lhs\":\"3\",\"rhs\":\"4\""));
  CHECK(w.has("\"first_issue\":{\"line\":4,\"kind\":\"wrong\"}"));
  // Strict scoring: any error is zero.
  Run s = check(bad, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", m, true);
  CHECK_EQ(s.o.verdict, std::string("wrong_answer"));
  CHECK_EQ(s.o.score, 0);
  // Without milestones a broken proof scores zero either way.
  Run z = check(bad, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3");
  CHECK_EQ(z.o.verdict, std::string("wrong_answer"));
}

void test_identities() {
  const char* goal = "(a+b)^2 - (a-b)^2 = 4ab";
  Run r = check(
      "$(a+b)^2 - (a-b)^2 = (a^2 + 2ab + b^2) - (a^2 - 2ab + b^2) = 4ab$\n", {},
      goal);
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"tactic\":\"identity\""));

  // A false link: (a+b)^2 is not a^2 + b^2; a = b = 1 shows it.
  Run w = check("$(a+b)^2 = a^2 + b^2$.\n", {}, "(a+b)^2 = a^2 + 2ab + b^2");
  CHECK_EQ(w.o.verdict, std::string("wrong_answer"));
  CHECK(
      w.has("\"witness\":{\"a\":\"1\",\"b\":\"1\"},\"lhs\":\"4\","
            "\"rhs\":\"2\""));

  // A chain names the link that fails.
  Run l = check("$(a+b)^2 = a^2 + 2ab + b^2 = a^2 + b^2$.\n", {},
                "(a+b)^2 = a^2 + 2ab + b^2");
  CHECK(
      l.has("\"link\":\"(+ (* 2 a b) (^ a 2) (^ b 2)) = (+ (^ a 2) (^ b "
            "2))\""));

  // Crafted to vanish modulo 1e9+7 only: the second prime rejects it.
  Run c = check("$1000000007 x = 0$.\n", {}, "x = x");
  CHECK_EQ(c.o.verdict, std::string("wrong_answer"));

  // A correct but huge jump goes to review when the limit is small.
  Run big = check("$(a+b)^3 = a^3 + 3a^2 b + 3a b^2 + b^3$.\n", {},
                  "(a+b)^3 = a^3 + 3a^2 b + 3a b^2 + b^3", {}, false, 3);
  CHECK(big.o.review);
  CHECK(big.has("step too large"));
}

void test_substitution() {
  // x + 1/x = 3 gives x^2 + 1/x^2 = 7.
  Run r = check(
      "Let $t = x + 1/x$. Then $t = 3$.\n"
      "So $t^2 = 9$.\n"
      "But $t^2 = x^2 + 2 + 1/x^2$.\n"
      "Hence $x^2 + 1/x^2 = 7$.\n",
      {"x + 1/x = 3"}, "x^2 + 1/x^2 = 7");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"reason\":\"definition of t\""));
  CHECK(r.has("\"tactic\":\"multiply\""));

  // Adding two equations.
  Run c = check("Adding them, $2x = 8$, so $x = 4$ and $y = 1$.\n",
                {"x + y = 5", "x - y = 3"}, "x = 4");
  CHECK_EQ(c.o.verdict, std::string("halmos"));
  CHECK(c.has("\"tactic\":\"combination\""));
}

void test_division() {
  const char* proof = "Since $x != 0$, dividing gives $y = z$.\n";
  Run r = check(proof, {"x y = x z", "x != 0"}, "y = z");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"tactic\":\"divide\""));

  // Without x != 0 the division is a domain error, with x = 0 as evidence.
  Run d = check("Dividing by $x$ gives $y = z$.\n", {"x y = x z"}, "y = z");
  CHECK_EQ(d.o.verdict, std::string("domain_error"));
  CHECK(d.has("\"status\":\"domain\""));
  CHECK(d.has("\"witness\":{\"x\":\"0\""));

  // Case split on x = 0 / otherwise makes the division legal.
  Run c = check(
      "If $x = 0$ we are done.\n"
      "Otherwise $x != 0$, so dividing $x^2 = x$ by $x$ gives $x = 1$.\n"
      "In both cases $x = 0$ or $x = 1$.\n",
      {"x^2 = x"}, "x = 0 or x = 1");
  CHECK_EQ(c.o.verdict, std::string("halmos"));
}

void test_cases() {
  // x^3 = 19x - 30 holds for x in {2, 3} but is not a constant combination
  // of the hypothesis: only the case split proves it.
  Run r = check(
      "Then $(x - 2)(x - 3) = 0$.\n"
      "Case 1: $x = 2$. Then $x^3 = 8 = 19x - 30$.\n"
      "Case 2: $x = 3$. Then $x^3 = 27 = 19x - 30$.\n"
      "In both cases $x^3 = 19x - 30$.\n",
      {"x^2 - 5x + 6 = 0"}, "x^3 = 19x - 30");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"tactic\":\"cases\""));

  // One case is not a split. A false conclusion still has a counterexample
  // (x = 3); a true one goes to review.
  Run one = check(
      "Case 1: $x = 2$. Then $x^3 = 8$.\n"
      "In all cases $x^3 = 8$.\n",
      {"x^2 - 5x + 6 = 0"}, "x^3 = 8");
  CHECK_EQ(one.o.verdict, std::string("wrong_answer"));
  CHECK(one.has("\"witness\":{\"x\":\"3\"}"));
  Run half = check(
      "Case 1: $x = 2$. Then $x^3 = 8 = 19x - 30$.\n"
      "In all cases $x^3 = 19x - 30$.\n",
      {"x^2 - 5x + 6 = 0"}, "x^3 = 19x - 30");
  CHECK(half.o.review);
  CHECK(half.has("do not visibly cover every possibility"));

  // An impossible case closes itself: x = 4 contradicts the hypothesis.
  Run imp = check(
      "Case 1: $x = 4$. Then $x = 7$.\n"
      "Case 2: $x != 4$.\n",
      {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3");
  CHECK(imp.has("\"tactic\":\"contradiction\""));
}

void test_outcomes() {
  // All steps right, goal not reached: milestone points or unproven_goal.
  // The engine could derive the goal from line 1, but the proof never says
  // it. Restating a hypothesis earns no milestone, deriving it does.
  std::vector<ProofMilestone> m = {{1, "(x-2)(x-3) = 0", 2}};
  Run p = check("Then $(x - 2)(x - 3) = 0$.\n", {"x^2 - 5x + 6 = 0"},
                "x = 2 or x = 3", m);
  CHECK_EQ(p.o.verdict, std::string("partial"));
  CHECK_EQ(p.o.score, 2);
  Run u = check("Then $(x - 2)(x - 3) = 0$.\n", {"x^2 - 5x + 6 = 0"},
                "x = 2 or x = 3");
  CHECK_EQ(u.o.verdict, std::string("unproven_goal"));
  CHECK_EQ(u.o.score, 0);

  // Claims of the form A != B are not checked yet.
  Run ne = check("Then $x != 1$.\n", {}, "x = x");
  CHECK(ne.o.review);
  CHECK(ne.has("claims of the form A != B are not checked"));

  // An assumption the problem does not give.
  Run as = check("Presupunem că $x = 5$.\n", {"x^2 = 4"}, "x = 2 or x = -2");
  CHECK(as.o.review);
  CHECK(as.has("assumes something the problem does not give"));

  // Unknown variables and malformed math are parse errors.
  Run unk = check("Then $y = 2$.\n", {"x = 2"}, "x = 2");
  CHECK_EQ(unk.o.verdict, std::string("parse_error"));
  CHECK(unk.has("unknown variable 'y'"));
  Run bad = check("Then $x = = 2$.\n", {"x = 2"}, "x = 2");
  CHECK_EQ(bad.o.verdict, std::string("parse_error"));
  CHECK(bad.has("\"first_issue\":{\"line\":1,\"kind\":\"parse\""));

  // A review does not hide a later error from the reviewer.
  Run later = check("Then $x != 0$.\nSo $x = 3$.\n", {"x = 2"}, "x = 2");
  CHECK(later.o.review);
  CHECK(later.has("\"status\":\"wrong\""));

  // Out of budget: review, never a verdict about the proof.
  Run cheap = check(kQuadratic, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", {},
                    false, 40, 200);
  CHECK(cheap.o.review);
  CHECK(cheap.has("\"budget_exhausted\":true"));

  // Misconfigured problems are judge errors.
  CHECK_EQ(check("$x = 1$\n", {"x ="}, "x = 1").o.verdict,
           std::string("judge_error"));
  CHECK_EQ(check("$x = 1$\n", {}, "x != 1").o.verdict,
           std::string("judge_error"));

  // Determinism: same input, same report.
  CHECK_EQ(check(kQuadratic, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3").report,
           check(kQuadratic, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3").report);
}

void test_judge_proofs() {
  JudgeIn in;
  in.kind = SUB_PROOF;
  in.payload = kQuadratic;
  // No spec: a person grades it.
  JudgeOut o = judge_run(in);
  CHECK(o.review);
  CHECK(o.details.find("no automatic proof checking") != std::string::npos);
  in.proof_spec_json =
      "{\"variables\":[\"x\"],\"hypotheses\":[\"x^2 - 5x + 6 = 0\"],"
      "\"goal\":\"x = 2 or x = 3\"}";
  o = judge_run(in);
  CHECK(!o.review);
  CHECK_EQ(o.verdict, std::string("halmos"));
  // Photos only: nothing typed to check.
  in.payload = "[2 photos attached]";
  CHECK(judge_run(in).review);
  // Instance parameters are constants in the spec and the proof.
  in.proof_spec_json =
      "{\"hypotheses\":[\"x + a = 10\"],\"goal\":\"x = 10 - a\"}";
  in.params_json = "{\"a\":3}";
  in.payload = "So $x = 7$.\n";
  o = judge_run(in);
  CHECK_EQ(o.verdict, std::string("halmos"));
  in.proof_spec_json = "{\"goal\":5}";
  CHECK_EQ(judge_run(in).verdict, std::string("judge_error"));
}

void test_reviews() {
  // A step the engine cannot check (A != B) blocks the verdict until
  // a reviewer accepts its line; then the rest is judged as usual.
  ProofCheckIn in;
  in.text = "Then $x != 0$.\nDeci $x = 2$ sau $x = 3$.\n";
  in.spec.hypotheses = {"x^2 - 5x + 6 = 0"};
  in.spec.goal = "x = 2 or x = 3";
  in.seed = 7;
  CHECK(proof_check(in).review);
  in.accepted_lines = {1};
  ProofCheckOut o = proof_check(in);
  CHECK(!o.review);
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK(o.report.find("\"tactic\":\"accepted\"") != std::string::npos);
  CHECK(o.report.find("accepted by a reviewer") != std::string::npos);
  // Accepting a line does not hide a definite error elsewhere.
  in.text = "Then $x != 0$.\nDeci $x = 4$.\n";
  CHECK_EQ(proof_check(in).verdict, std::string("wrong_answer"));

  // A reviewer's grade replaces the verdict but keeps the engine's report.
  JudgeIn j;
  j.kind = SUB_PROOF;
  j.payload = "[2 photos attached]";
  j.review_verdict = "partial";
  j.review_score = 4;
  j.review_note = "Good idea, gap in case 2.";
  j.reviewer = "alice";
  JudgeOut g = judge_run(j);
  CHECK(!g.review);
  CHECK_EQ(g.verdict, std::string("partial"));
  CHECK_EQ(g.score, 4);
  CHECK(g.details.find("\"review\":{\"by\":\"alice\",\"verdict\":\"partial\","
                       "\"score\":4,\"note\":\"Good idea, gap in case 2.\"}") !=
        std::string::npos);
  j.payload = kQuadratic;
  j.proof_spec_json =
      "{\"hypotheses\":[\"x^2 - 5x + 6 = 0\"],\"goal\":\"x = 2 or x = 3\"}";
  j.review_verdict = "wrong_answer";
  j.review_score = 0;
  g = judge_run(j);
  CHECK_EQ(g.verdict, std::string("wrong_answer"));
  CHECK(g.details.find("\"steps\":[") != std::string::npos);
  CHECK(g.details.find("\"review\":{") != std::string::npos);
}

Run nt(const std::string& text, std::vector<std::string> hyps,
       const std::string& goal, bool integers = true,
       std::vector<ProofMilestone> miles = {}) {
  ProofCheckIn in;
  in.text = text;
  in.spec.hypotheses = std::move(hyps);
  in.spec.goal = goal;
  in.spec.integers = integers;
  in.milestones = std::move(miles);
  in.seed = 11;
  Run r;
  r.o = proof_check(in);
  r.report = r.o.report;
  return r;
}

void test_number_theory() {
  // Congruences are decided on every residue class.
  Run r = nt("$n^3 - n = (n - 1) n (n + 1)$.\nSo $6 | n^3 - n$.\n", {},
             "6 | n^3 - n");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"tactic\":\"residues\",\"mod\":6"));

  // A residue case split covers every residue mod 3; the goal is stated in
  // each case, so it is reached without a closing line.
  const char* cases =
      "Case 1: $n ≡ 0 (mod 3)$. Then $n^3 - n ≡ 0 (mod 3)$.\n"
      "Case 2: $n ≡ 1 (mod 3)$. Then $n^3 - n ≡ 0 (mod 3)$.\n"
      "Case 3: $n ≡ 2 (mod 3)$. Then $n^3 - n ≡ 0 (mod 3)$.\n";
  CHECK_EQ(nt(cases, {}, "3 | n^3 - n").o.verdict, std::string("halmos"));
  std::string two = cases;
  two.erase(two.find("Case 3"));
  CHECK_EQ(nt(two, {}, "3 | n^3 - n").o.verdict, std::string("unproven_goal"));

  // "Let n = 3k + 1" is justified by the case condition.
  Run w = nt(
      "Case 1: $n ≡ 1 (mod 3)$. Let $n = 3k + 1$. Then $n^2 = 9k^2 + 6k + 1$. "
      "So $n^2 ≡ 1 (mod 3)$.\n",
      {}, "n^2 equiv 1 (mod 3)");
  CHECK(w.has("\"tactic\":\"write_as\""));
  CHECK(w.has("writes n with a new integer k"));
  CHECK(!w.has("\"status\":\"review\""));
  Run unjust = nt("Let $n = 3k + 1$.\n", {}, "n equiv 1 (mod 3)");
  CHECK(unjust.o.review);
  CHECK(unjust.has("but n ≡ 1 (mod 3) is not shown"));

  // A false congruence has an integer counterexample.
  Run bad = nt("Then $n^2 ≡ 2 (mod 3)$.\n", {}, "n equiv n (mod 3)");
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  CHECK(bad.has("\"witness\":{\"n\":\"0\"},\"lhs\":\"1\",\"rhs\":\"0\""));

  // Known congruences constrain the residues (working modulus 8).
  CHECK_EQ(nt("So $n^2 ≡ 1 (mod 8)$.\n", {"n equiv 1 (mod 4)"},
              "n^2 equiv 1 (mod 8)")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(nt("So $n^2 ≡ 1 (mod 8)$.\n", {}, "n^2 equiv 1 (mod 8)").o.verdict,
           std::string("wrong_answer"));

  // Non-divisibility.
  Run nd = nt("Then $3 ∤ 3n + 1$.\n", {}, "n equiv n (mod 3)");
  CHECK_EQ(nd.o.verdict, std::string("unproven_goal"));
  CHECK(nd.has("\"status\":\"ok\",\"tactic\":\"residues\""));

  // Integers only: real variables go to review until declared.
  Run real = nt("Then $x^2 ≡ x (mod 2)$.\n", {}, "x equiv x (mod 2)", false);
  CHECK(real.o.review);
  CHECK(real.has("is not known to be an integer"));
  CHECK_EQ(nt("Fie $x in ZZ$.\nThen $x^2 ≡ x (mod 2)$.\n", {},
              "x^2 equiv x (mod 2)", false)
               .o.verdict,
           std::string("halmos"));
  // A symbolic modulus is not decided by residues.
  Run sym = nt("Then $n ≡ n + m (mod m)$.\n", {}, "n equiv m (mod 2)");
  CHECK(sym.o.review);
  CHECK(sym.has("the modulus must be a nonzero integer constant"));

  // Congruence milestones.
  std::vector<ProofMilestone> m = {{1, "n^3 equiv n (mod 2)", 2}};
  Run mi = nt("Then $n^3 ≡ n (mod 2)$.\n", {}, "6 | n^3 - n", true, m);
  CHECK_EQ(mi.o.verdict, std::string("partial"));
  CHECK_EQ(mi.o.score, 2);
}

void test_poly_lp() {
  // Rational functions from expressions, with exact coefficients.
  PolyVars v;
  Expr e;
  ExprErr pe;
  CHECK(expr_parse("(a - b)^2 + 1/2", e, pe));
  RatFun f;
  CHECK(ratfun_of(e, v, {}, f));
  CHECK(f.den.empty());
  CHECK_EQ(poly_text(f.num, v), std::string("a^2 - 2ab + b^2 + 1/2"));
  CHECK(expr_parse("1/a + 1/b", e, pe));
  CHECK(ratfun_of(e, v, {}, f));
  CHECK_EQ(f.den.size(), (size_t)2);
  CHECK_EQ(poly_text(f.num, v), std::string("a + b"));
  CHECK(expr_parse("x^n", e, pe));
  CHECK(!ratfun_of(e, v, {}, f));

  // x + y = 3, x - y = 1, x, y >= 0: x = 2, y = 1. Maximizing x alone.
  std::vector<std::vector<Rat>> a = {{{1, 1}, {1, 1}}, {{1, 1}, {-1, 1}}};
  std::vector<Rat> b = {{3, 1}, {1, 1}};
  LpOut o;
  int64_t work = 0;
  CHECK_EQ(lp_solve(a, b, {}, o, work, 1000000), 1);
  CHECK_EQ(rat_text(o.x[0]), std::string("2"));
  CHECK_EQ(rat_text(o.x[1]), std::string("1"));
  // x + y = -1 has no nonnegative solution.
  CHECK_EQ(lp_solve({{{1, 1}, {1, 1}}}, {{-1, 1}}, {}, o, work, 1000000), 0);
  // x + y = 2 maximizing y.
  CHECK_EQ(lp_solve({{{1, 1}, {1, 1}}}, {{2, 1}}, {{0, 1}, {1, 1}}, o, work,
                    1000000),
           1);
  CHECK_EQ(rat_text(o.obj), std::string("2"));
}

Run ord(const std::string& text, std::vector<std::string> hyps,
        const std::string& goal, std::vector<ProofMilestone> miles = {},
        int max_terms = 4, bool integers = false) {
  ProofCheckIn in;
  in.text = text;
  in.spec.hypotheses = std::move(hyps);
  in.spec.goal = goal;
  in.spec.max_terms = max_terms;
  in.spec.integers = integers;
  in.milestones = std::move(miles);
  in.seed = 5;
  Run r;
  r.o = proof_check(in);
  r.report = r.o.report;
  return r;
}

void test_inequalities() {
  // AM-GM for two numbers, the classic way; the certificate is shown.
  Run am = ord("Since $(a - b)^2 >= 0$, we get $a^2 + b^2 >= 2ab$.\n", {},
               "a^2 + b^2 >= 2ab");
  CHECK_EQ(am.o.verdict, std::string("halmos"));
  CHECK(am.has("\"tactic\":\"squares\""));
  CHECK(am.has("\"cert\":\"a^2 - 2ab + b^2 = (a - b)^2\""));
  CHECK(am.has("\"tactic\":\"sum\",\"from\":[1]"));

  // Three squares in one step, within the default limit of 4.
  Run three = ord("So $a^2 + b^2 + c^2 >= ab + bc + ca$.\n", {},
                  "a^2 + b^2 + c^2 >= ab + bc + ca");
  CHECK_EQ(three.o.verdict, std::string("halmos"));
  CHECK(three.has("\"terms\":3"));

  // Denominators of known sign are cleared.
  Run rec = ord("Then $1/a + 1/b >= 4/(a + b)$.\n", {"a > 0", "b > 0"},
                "1/a + 1/b >= 4/(a + b)");
  CHECK_EQ(rec.o.verdict, std::string("halmos"));
  CHECK_EQ(
      ord("Then $1/b < 1/a$.\n", {"a > 0", "b > a"}, "1/b < 1/a").o.verdict,
      std::string("halmos"));

  // Chains combine: x^2 >= x >= 1 gives the goal x^2 >= 1.
  Run ch = ord("Then $x^2 >= x >= 1$.\n", {"x >= 1"}, "x^2 >= 1");
  CHECK_EQ(ch.o.verdict, std::string("halmos"));
  CHECK(ch.has("\"tactic\":\"product\"") || ch.has("\"tactic\":\"squares\""));

  // Equations are substituted: a + b = 2 makes ab <= 1 a square.
  Run eq = ord("So $ab <= 1$.\n", {"a + b = 2"}, "ab <= 1");
  CHECK_EQ(eq.o.verdict, std::string("halmos"));
  CHECK(eq.has("(b - 1)^2"));

  // Cauchy-Schwarz for two terms: one square of a binomial.
  Run cs = ord("Then $(a^2 + b^2)(c^2 + d^2) >= (ac + bd)^2$.\n", {},
               "(a^2 + b^2)(c^2 + d^2) >= (ac + bd)^2");
  CHECK_EQ(cs.o.verdict, std::string("halmos"));
  CHECK(cs.has("\"terms\":1"));
  Run cs3 = ord("Then $(a^2+b^2+c^2)(x^2+y^2+z^2) >= (ax+by+cz)^2$.\n", {},
                "(a^2+b^2+c^2)(x^2+y^2+z^2) >= (ax+by+cz)^2");
  CHECK_EQ(cs3.o.verdict, std::string("halmos"));
  CHECK(cs3.has("= (ay - bx)^2 + (az - cx)^2 + (bz - cy)^2\""));

  // Squares of binomials over a half-degree monomial basis.
  Run ds = ord("Then $a^4 + b^4 >= a^3 b + a b^3$.\n", {},
               "a^4 + b^4 >= a^3 b + a b^3");
  CHECK_EQ(ds.o.verdict, std::string("halmos"));
  CHECK(ds.has("(a^2 - ab)^2"));
  CHECK(ds.has("(ab - b^2)^2"));
  CHECK_EQ(
      ord("Then $x^4 - 4x + 3 >= 0$.\n", {}, "x^4 - 4x + 3 >= 0").o.verdict,
      std::string("halmos"));
  Run rx = ord("Then $x + 1/x >= 2$.\n", {"x > 0"}, "x + 1/x >= 2");
  CHECK_EQ(rx.o.verdict, std::string("halmos"));
  CHECK(rx.has("\"cert\":\"x^2 - 2x + 1 = (x - 1)^2\""));

  // Strict claims need something strictly positive.
  CHECK_EQ(ord("Then $x^2 + 1 > 0$.\n", {}, "x^2 + 1 > 0").o.verdict,
           std::string("halmos"));
  Run strict0 = ord("Then $x^2 > 0$.\n", {}, "x^2 > 0");
  CHECK_EQ(strict0.o.verdict, std::string("wrong_answer"));
  CHECK(strict0.has("\"witness\":{\"x\":\"0\"}"));
  CHECK_EQ(ord("Then $x^2 > 0$.\n", {"x != 0"}, "x^2 > 0").o.verdict,
           std::string("halmos"));

  // A false step has a counterexample, fractions included.
  Run bad = ord("Then $a^2 >= a$.\n", {}, "a^2 >= a");
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  CHECK(bad.has("\"witness\":{\"a\":\"1/2\"},\"lhs\":\"1/4\",\"rhs\":\"1/2\""));

  // AM-GM for three numbers needs facts times squares: too large for one
  // step by default, fine with a citation or a larger limit.
  std::vector<std::string> pos = {"a >= 0", "b >= 0", "c >= 0"};
  const char* amgm3 = "So $a^3 + b^3 + c^3 >= 3abc$.\n";
  Run big = ord(amgm3, pos, "a^3 + b^3 + c^3 >= 3abc", {}, 2);
  CHECK(big.o.review);
  CHECK(big.has("step too large: the certificate needs"));
  CHECK_EQ(ord(amgm3, pos, "a^3 + b^3 + c^3 >= 3abc", {}, 0).o.verdict,
           std::string("halmos"));
  Run cited = ord("By AM-GM, $a^3 + b^3 + c^3 >= 3abc$.\n", pos,
                  "a^3 + b^3 + c^3 >= 3abc");
  CHECK_EQ(cited.o.verdict, std::string("halmos"));
  CHECK(cited.has("a(b - c)^2"));

  // Sign case splits are exhaustive when they cover <, = and >.
  const char* split =
      "Case 1: $x >= 0$. Then $x^3 >= 0$, so $x^4 >= 0$.\n"
      "Case 2: $x < 0$. Then $x^3 < 0$, so $x^4 >= 0$.\n";
  Run sp = ord(split, {}, "x^4 >= 0");
  CHECK_EQ(sp.o.verdict, std::string("halmos"));
  std::string gap = split;
  gap.replace(gap.find("$x >= 0$"), 8, "$x > 0$");
  CHECK_EQ(ord(gap, {}, "x^4 >= 0").o.verdict, std::string("unproven_goal"));

  // Facts that cannot hold together make a case vacuous.
  Run vac = ord("Case 1: $x < 0$. Then $x = 5$.\nCase 2: $x >= 0$.\n",
                {"x > 1"}, "x >= 0");
  CHECK(vac.has("\"tactic\":\"contradiction\""));

  // Over the integers, n > 0 means n >= 1.
  CHECK_EQ(ord("So $n >= 1$.\n", {"n > 0"}, "n >= 1", {}, 4, true).o.verdict,
           std::string("halmos"));
  CHECK_EQ(ord("So $n >= 1$.\n", {"n > 0"}, "n >= 1").o.verdict,
           std::string("wrong_answer"));

  // Inequality milestones, matched up to rearranging: (a - b)^2 >= 0 states
  // a^2 + b^2 >= 2ab.
  std::vector<ProofMilestone> m = {{1, "a^2 + b^2 >= 2ab", 2}};
  Run mi =
      ord("Then $(a - b)^2 >= 0$.\n", {}, "a^2 + b^2 + c^2 >= ab + bc + ca", m);
  CHECK_EQ(mi.o.verdict, std::string("partial"));
  CHECK_EQ(mi.o.score, 2);

  // The goal must be stated: a stronger fact elsewhere is not enough, and a
  // strict goal needs a strict statement.
  CHECK_EQ(ord("Then $x^2 + 1 >= 1$.\n", {}, "x^2 + 1 > 0").o.verdict,
           std::string("unproven_goal"));

  // Disjunctions of inequalities go to review.
  Run dis = ord("Then $x > 0$ or $x <= 0$.\n", {}, "x^2 >= 0");
  CHECK(dis.o.review);

  // max_terms comes from the proof spec.
  ProofSpec s;
  std::string err;
  CHECK(proof_spec_from_json("{\"goal\":\"x >= 0\",\"max_terms\":7}", s, err));
  CHECK_EQ(s.max_terms, 7);
  CHECK(
      !proof_spec_from_json("{\"goal\":\"x >= 0\",\"max_terms\":-1}", s, err));
}

}  // namespace

void test_check() {
  test_poly_lp();
  test_inequalities();
  test_number_theory();
  test_reviews();
  test_worked_example();
  test_identities();
  test_substitution();
  test_division();
  test_cases();
  test_outcomes();
  test_judge_proofs();
}
