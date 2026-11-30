#include <map>
#include <string>

#include "check.h"
#include "judge.h"
#include "lp.h"
#include "poly.h"
#include "proof_check.h"
#include "proof_infer.h"
#include "rules.h"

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

Run spec_run(const std::string& text, const ProofSpec& spec,
             std::vector<ProofMilestone> miles = {}) {
  ProofCheckIn in;
  in.text = text;
  in.spec = spec;
  in.milestones = std::move(miles);
  in.seed = 3;
  Run r;
  r.o = proof_check(in);
  r.report = r.o.report;
  return r;
}

std::string inferred_spec(const std::string& statement) {
  ProofSpec s;
  std::string why;
  return proof_spec_infer(statement, s, why) ? proof_spec_json(s)
                                             : "no: " + why;
}

ProofSpec make_spec(std::vector<std::string> hyps, const std::string& goal,
                    bool integers = false) {
  ProofSpec s;
  s.hypotheses = std::move(hyps);
  s.goal = goal;
  s.integers = integers;
  return s;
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
  // The conclusion does not need it (it follows from line 2), so it is a
  // slip: one point off.
  std::string bad = kQuadratic;
  bad.replace(bad.find("deci $x = 3$"), 12, "deci $x = 4$");
  Run w = check(bad, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", m);
  CHECK_EQ(w.o.verdict, std::string("partial"));
  CHECK_EQ(w.o.score, 6);
  CHECK(w.has(
      "\"deductions\":[{\"line\":4,\"kind\":\"slip\",\"title\":\"A slip the proof does not need\",\"points\":1}]"));
  CHECK(w.has("\"status\":\"wrong\""));
  CHECK(w.has("\"witness\":{\"x\":\"3\"},\"lhs\":\"3\",\"rhs\":\"4\""));
  CHECK(w.has("\"first_issue\":{\"line\":4,\"kind\":\"wrong\"}"));
  // Strict scoring: any error is zero.
  Run s = check(bad, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3", m, true);
  CHECK_EQ(s.o.verdict, std::string("wrong_answer"));
  CHECK_EQ(s.o.score, 0);
  Run z = spec_run(bad, make_spec({"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3"));
  CHECK_EQ(z.o.score, 6);
}

// Square roots of variables: sqrt(ab) = sqrt(a) sqrt(b) when a, b >= 0,
// and not otherwise.
void test_variable_roots() {
  std::vector<std::string> pos = {"a >= 0", "b >= 0"};
  CHECK_EQ(check("Then $sqrt(a) sqrt(b) = sqrt(a b)$.\n", pos,
                 "sqrt(a) sqrt(b) = sqrt(a b)")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(
      check("Then $sqrt(4 a) = 2 sqrt(a)$.\n", pos, "sqrt(4 a) = 2 sqrt(a)")
          .o.verdict,
      std::string("halmos"));
  CHECK_EQ(
      check("Then $sqrt(a^2 b) = a sqrt(b)$.\n", pos, "sqrt(a^2 b) = a sqrt(b)")
          .o.verdict,
      std::string("halmos"));
  // AM-GM for two numbers, the way it is written.
  Run amgm = check(
      "Then $(sqrt(a) - sqrt(b))^2 >= 0$, so $a - 2 sqrt(a) sqrt(b) + b >= "
      "0$.\n"
      "So $a + b >= 2 sqrt(a b)$.\n",
      pos, "a + b >= 2 sqrt(a b)");
  CHECK_EQ(amgm.o.verdict, std::string("halmos"));
  // Without signs the rule does not hold: sqrt((-1)(-1)) != sqrt(-1)^2.
  CHECK(check("Then $sqrt(a) sqrt(b) = sqrt(a b)$.\n", {},
              "sqrt(a) sqrt(b) = sqrt(a b)")
            .o.review);
  CHECK(!check("Then $sqrt(a^2) = a$.\n", {}, "sqrt(a^2) = a")
             .has("\"status\":\"ok\""));
  CHECK_EQ(check("Then $sqrt(a^2) = a$.\n", pos, "sqrt(a^2) = a").o.verdict,
           std::string("halmos"));
}

// Trigonometry: angles as roots of unity (docs/proof-engine.md, 4i).
void test_trig() {
  const char* identities[] = {
      "sin^2 x + cos^2 x = 1",
      "sin 2x = 2 sin x cos x",
      "sin 3x = 3 sin x - 4 sin^3 x",
      "cos(x + y) = cos x cos y - sin x sin y",
      "tan x = sin x / cos x",
      "cos 2x = 1 - 2 sin^2 x",
      "sin(x/2)^2 = (1 - cos x)/2",
      "sin(pi/2 - x) = cos x",
      "tan(x + y) = (tan x + tan y)/(1 - tan x tan y)",
      "sin(pi/6) = 1/2",
      "cos(pi/3) = 1/2",
      "tan(pi/4) = 1",
      "sin(pi/4) = sqrt(2)/2",
      "cos(pi/6) = sqrt(3)/2",
      "cos(pi/5) = (1 + sqrt(5))/4",
  };
  for (const char* id : identities) {
    std::string text = std::string("Then $") + id + "$.\n";
    Run r = check(text, {}, id);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "trig identity not verified: %s\n", id);
      CHECK(false);
    }
  }
  // A triangle: A + B + C = pi fixes C from A and B.
  const char* tri = "sin 2A + sin 2B + sin 2C = 4 sin A sin B sin C";
  CHECK_EQ(check(std::string("Then $") + tri + "$.\n", {"A + B + C = pi"}, tri)
               .o.verdict,
           std::string("halmos"));
  CHECK(check(std::string("Then $") + tri + "$.\n", {}, tri).o.verdict !=
        "halmos");
  // Not identities: nothing is assumed about x outside the sine, nor about
  // an angle that is not linear.
  const char* false_ones[] = {"sin 2x = 2 sin x", "sin x = x",
                              "sin(2 x^2) = 2 sin(x^2) cos(x^2)",
                              "sin(pi/4) = -sqrt(2)/2"};
  for (const char* f : false_ones) {
    Run r = check(std::string("Then $") + f + "$.\n", {}, f);
    if (r.has("\"status\":\"ok\"")) {
      fprintf(stderr, "trig claim wrongly verified: %s\n", f);
      CHECK(false);
    }
  }
  // Degrees, and a proof in steps.
  CHECK_EQ(check("Then $sin(30°) = 1/2$.\n", {}, "sin(pi/6) = 1/2").o.verdict,
           std::string("halmos"));
  Run steps = check(
      "Then $sin 3x = sin(2x + x) = sin 2x cos x + cos 2x sin x$.\n"
      "So $sin 3x = 2 sin x cos^2 x + (1 - 2 sin^2 x) sin x$.\n"
      "Since $cos^2 x = 1 - sin^2 x$, $sin 3x = 3 sin x - 4 sin^3 x$.\n",
      {}, "sin 3x = 3 sin x - 4 sin^3 x");
  CHECK_EQ(steps.o.verdict, std::string("halmos"));
}

// Logarithms and exp (docs/proof-engine.md, 4j).
void test_logs() {
  struct Case {
    std::vector<std::string> hyps;
    const char* claim;
  };

  std::vector<Case> good = {
      {{"a > 0", "b > 0"}, "ln(a b) = ln a + ln b"},
      {{"a > 0", "b > 0"}, "ln(a/b) = ln a - ln b"},
      {{"a > 0"}, "ln(a^3) = 3 ln a"},
      {{}, "log_2 8 = 3"},
      {{}, "lg 1000 = 3"},
      {{}, "log_4 2 = 1/2"},
      {{"a > 0", "b > 0", "a != 1", "b != 1"}, "log_a b * log_b a = 1"},
      {{"a > 0", "b > 0", "a != 1"}, "log_a b = ln b / ln a"},
      {{"a > 0", "b > 0", "a != 1"}, "log_(a^2) b = (log_a b)/2"},
      {{"x > 0"}, "exp(ln x) = x"},
      {{"x > 0"}, "exp(2 ln x) = x^2"},
      {{}, "exp(x + y) = exp(x) exp(y)"},
      {{}, "ln(exp(x)) = x"},
  };
  for (auto& c : good) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "log identity not verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  // False without positivity, or simply false: never verified.
  std::vector<Case> bad = {
      {{}, "ln(a b) = ln a + ln b"},
      {{}, "ln(x^2) = 2 ln x"},
      {{}, "ln(x + 1) = ln x + 1"},
      {{"a > 0", "b > 0"}, "ln(a + b) = ln a + ln b"},
      {{}, "log_2 8 = 4"},
  };
  for (auto& c : bad) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.has("\"status\":\"ok\"")) {
      fprintf(stderr, "log claim wrongly verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  // A proof in steps.
  Run steps = check(
      "Then $log_a (b c) = ln(b c) / ln a = (ln b + ln c) / ln a$.\n"
      "So $log_a (b c) = log_a b + log_a c$.\n",
      {"a > 0", "b > 0", "c > 0", "a != 1"}, "log_a (b c) = log_a b + log_a c");
  CHECK_EQ(steps.o.verdict, std::string("halmos"));
}

// Inequalities and equations with roots (4c): variables under roots of
// monomials become powers of their roots, other square roots are squared
// away, and an equation with a root is raised to its power.
// Logarithm and exponential equations give their inverse (4j); |x| is
// squared away like a root (4c).
void test_log_abs() {
  CHECK_EQ(check("Since $log_2 x = 3$, $x = 2^3 = 8$.\n",
                 {"x > 0", "log_2 x = 3"}, "x = 8")
               .o.verdict,
           std::string("halmos"));
  Run nine = check("Since $log_2 x = 3$, $x = 9$.\n", {"x > 0", "log_2 x = 3"},
                   "x = 9");
  CHECK_EQ(nine.o.verdict, std::string("wrong_answer"));
  CHECK(nine.has("\"x\":\"8\""));
  CHECK_EQ(check("Then $log_3 x = 2$, so $x = 3^2 = 9$.\n",
                 {"x > 0", "log_3 x + 1 = 3"}, "x = 9")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(check("Since $ln x = 0$, $x = 1$.\n", {"x > 0", "ln x = 0"}, "x = 1")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(
      check("Since $exp(a) = 1$, $a = ln 1 = 0$.\n", {"exp(a) = 1"}, "a = 0")
          .o.verdict,
      std::string("halmos"));
  CHECK_EQ(
      check("Then $x = y$.\n", {"x > 0", "y > 0", "log_2 x = log_2 y"}, "x = y")
          .o.verdict,
      std::string("halmos"));
  // Triangle inequalities.
  CHECK_EQ(check("Then $abs(a + b) <= abs(a) + abs(b)$.\n", {},
                 "abs(a + b) <= abs(a) + abs(b)")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(check("Then $abs(a - b) >= abs(a) - abs(b)$.\n", {},
                 "abs(a - b) >= abs(a) - abs(b)")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(check("Then $abs(a + b) <= abs(a) + abs(b) - 1$.\n", {},
                 "abs(a + b) <= abs(a) + abs(b) - 1")
               .o.verdict,
           std::string("wrong_answer"));
}

// floor, ceil, max and min (4m).
void test_floor_max() {
  struct Case {
    std::vector<std::string> hyps;
    const char* claim;
  };

  const Case good[] = {
      {{}, "floor(x) <= x"},
      {{}, "ceil(x) >= x"},
      {{}, "floor(x) + floor(y) <= x + y"},
      {{}, "floor(x) in ZZ"},
      {{}, "floor(7/2) = 3"},
      {{"k in ZZ"}, "floor(k + 1/2) = k"},
      {{"k in ZZ"}, "ceil(k - 1/3) = k"},
      {{"n in ZZ"}, "floor(n) = n"},
      {{}, "max(a, b) >= (a + b)/2"},
      {{}, "max(a, b) + min(a, b) = a + b"},
      {{}, "min(a, b) <= max(a, b)"},
      {{}, "max(a, b) >= a"},
  };
  for (const Case& c : good) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "floor/max claim not verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  const Case bad[] = {
      {{}, "floor(x) >= x"},
      {{}, "floor(-7/2) = -3"},
      {{"k in ZZ"}, "floor(k + 1/2) = k + 1"},
      {{"x > 0"}, "floor(x + 1/2) = floor(x)"},
      {{}, "max(a, b) <= a"},
  };
  for (const Case& c : bad) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.o.verdict != "wrong_answer") {
      fprintf(stderr, "false floor/max claim not wrong: %s\n", c.claim);
      CHECK(false);
    }
  }
  // Integers: < 2 is <= 1.
  CHECK_EQ(check("Then $ceil(x) - floor(x) < 2$.\n"
                 "So $ceil(x) - floor(x) <= 1$.\n",
                 {}, "ceil(x) - floor(x) <= 1")
               .o.verdict,
           std::string("halmos"));
  // Parity cases, each writing n with its own k.
  CHECK_EQ(check("Case 1: $n$ is even. Let $n = 2k$ for some $k in ZZ$. Then "
                 "$floor(n/2) + floor((n+1)/2) = k + k = n$.\n"
                 "Case 2: $n$ is odd. Let $n = 2k + 1$ for some $k in ZZ$. "
                 "Then $floor(n/2) + floor((n+1)/2) = k + (k + 1) = n$.\n",
                 {"n in ZZ"}, "floor(n/2) + floor((n+1)/2) = n")
               .o.verdict,
           std::string("halmos"));
}

// Congruences modulo a variable, and primes (4n).
// "Find all" problems (4o).
// Monotone functions and comparisons of numbers (4q).
void test_monotone() {
  struct Case {
    std::vector<std::string> hyps;
    const char* claim;
  };

  const Case good[] = {
      {{"0 < a", "a < b"}, "ln a < ln b"},
      {{"a > 0", "b > 0", "ln a < ln b"}, "a < b"},
      {{"x < y"}, "exp(x) < exp(y)"},
      {{"0 <= a", "a < b"}, "sqrt(a) < sqrt(b)"},
      {{"x > 1"}, "log_2 x > 0"},
      {{}, "ln 2 < 1"},
      {{}, "pi > 3"},
  };
  for (const Case& c : good) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "monotone claim not verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  Run big = check("Then $ln 2 > 1$.\n", {}, "ln 2 > 1");
  CHECK_EQ(big.o.verdict, std::string("wrong_answer"));
  CHECK(big.has("0.693147"));
  // ln of a number that may be negative: not shown.
  CHECK(check("Then $ln a < ln b$.\n", {"a < b"}, "ln a < ln b").o.review);
}

// Cancelling a nonzero factor; Vieta's relations from distinct roots.
void test_vieta() {
  ProofSpec quad = make_spec(
      {"a != 0", "a x^2 + b x + c = 0", "a y^2 + b y + c = 0", "x != y"},
      "x + y = -b/a");
  Run sub = spec_run(
      "Then $a (x^2 - y^2) + b (x - y) = 0$.\n"
      "Since $x != y$, $a (x + y) + b = 0$.\n"
      "So $x + y = -b/a$.\n",
      quad);
  CHECK_EQ(sub.o.verdict, std::string("halmos"));
  CHECK(sub.has("\"tactic\":\"divide\""));
  ProofSpec two = make_spec(
      {"x^2 - 5 x + 6 = 0", "y^2 - 5 y + 6 = 0", "x != y"}, "x + y = 5");
  CHECK_EQ(spec_run("By Vieta, $x + y = 5$ and $x y = 6$.\n", two).o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Then $x + y = 6$.\n", two).o.verdict,
           std::string("wrong_answer"));
  // Without x != y the roots may coincide: x + y = 5 does not follow.
  CHECK(spec_run(
            "By Vieta, $x + y = 5$.\n",
            make_spec({"x^2 - 5 x + 6 = 0", "y^2 - 5 y + 6 = 0"}, "x + y = 5"))
            .o.verdict != std::string("halmos"));
  ProofSpec three =
      make_spec({"x^3 - 6 x^2 + 11 x - 6 = 0", "y^3 - 6 y^2 + 11 y - 6 = 0",
                 "z^3 - 6 z^2 + 11 z - 6 = 0", "x != y", "y != z", "x != z"},
                "x + y + z = 6");
  CHECK_EQ(spec_run("By Vieta, $x + y + z = 6$ and $x y + y z + z x = 11$ "
                    "and $x y z = 6$.\n",
                    three)
               .o.verdict,
           std::string("halmos"));
}

// Difference substitution: Schur's inequality and its relatives.
void test_schur() {
  std::vector<std::string> pos = {"a >= 0", "b >= 0", "c >= 0"};
  Run s3 = spec_run(
      "By Schur, $a^3 + b^3 + c^3 + 3 a b c >= a^2 b + a^2 c + b^2 a + b^2 c "
      "+ c^2 a + c^2 b$.\n",
      make_spec(pos,
                "a^3 + b^3 + c^3 + 3 a b c >= a^2 b + a^2 c + b^2 a + "
                "b^2 c + c^2 a + c^2 b"));
  CHECK_EQ(s3.o.verdict, std::string("halmos"));
  CHECK(s3.has("difference substitution"));
  CHECK_EQ(spec_run("By Schur, $a^4 + b^4 + c^4 + a b c (a + b + c) >= a^3 b "
                    "+ a^3 c + b^3 a + b^3 c + c^3 a + c^3 b$.\n",
                    make_spec(pos,
                              "a^4 + b^4 + c^4 + a b c (a + b + c) >= "
                              "a^3 b + a^3 c + b^3 a + b^3 c + c^3 a + "
                              "c^3 b"))
               .o.verdict,
           std::string("halmos"));
  // 2abc instead of 3abc: false at a = b = c = 1.
  CHECK_EQ(spec_run("By Schur, $a^3 + b^3 + c^3 + 2 a b c >= a^2 b + a^2 c + "
                    "b^2 a + b^2 c + c^2 a + c^2 b$.\n",
                    make_spec(pos,
                              "a^3 + b^3 + c^3 + 2 a b c >= a^2 b + a^2 "
                              "c + b^2 a + b^2 c + c^2 a + c^2 b"))
               .o.verdict,
           std::string("wrong_answer"));
}

// Congruence notation: factorials, phi, comma lists, a modulus in prose,
// "has no solution".
void test_nt_notation() {
  CHECK_EQ(spec_run("By Wilson's theorem, $6! equiv -1 (mod 7)$.\n",
                    make_spec({}, "6! equiv -1 (mod 7)", true))
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("By Euler's theorem, since $phi(10) = 4$, $n^4 equiv 1 "
                    "(mod 10)$.\n",
                    make_spec({"n in ZZ", "gcd(n, 10) = 1"},
                              "n^4 equiv 1 (mod 10)", true))
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(
      spec_run("Then $phi(12) = 6$.\n", make_spec({}, "1 = 1", true)).o.verdict,
      std::string("wrong_answer"));
  Run sq = spec_run(
      "Squares are $0$ or $1$ mod $4$, so $a^2 + b^2 equiv 0, 1, 2 (mod 4)$.\n",
      make_spec({"a in ZZ", "b in ZZ"}, "a^2 + b^2 nequiv 3 (mod 4)", true));
  CHECK(
      sq.has("\"math\":\"a^2 + b^2 equiv 0, 1, 2 (mod 4)\",\"status\":\"ok\""));
  CHECK_EQ(spec_run("Then $a^2 + b^2 equiv 0, 1 (mod 4)$.\n",
                    make_spec({"a in ZZ", "b in ZZ"}, "1 = 1", true))
               .o.verdict,
           std::string("wrong_answer"));
  Run mod3 = spec_run(
      "Modulo $3$, $x^2 equiv 2$ has no solution, so $x^2 - 3 y^2 != 2$.\n",
      make_spec({"x in ZZ", "y in ZZ"}, "x^2 - 3 y^2 != 2", true));
  CHECK_EQ(mod3.o.verdict, std::string("halmos"));
  CHECK(mod3.has("x^2 nequiv 2 (mod 3)"));
}

// Linear recurrences: the characteristic equation, closed forms checked
// against the recurrence; telescoping identities in a new letter.
void test_recurrence() {
  ProofSpec rec = make_spec(
      {"a_0 = 2", "a_1 = 3", "a_(m+2) = 3 a_(m+1) - 2 a_m"}, "a_n = 2^n + 1");
  rec.functions = {"a"};
  rec.forall = {"m"};
  Run full = spec_run(
      "The characteristic equation $t^2 - 3 t + 2 = 0$ has roots $1$ and $2$.\n"
      "So the general solution is $a_n = A + B 2^n$.\n"
      "From $a_0 = 2$ and $a_1 = 3$ we get $A + B = 2$ and $A + 2 B = 3$, so "
      "$A = 1$ and $B = 1$.\n"
      "Hence $a_n = 2^n + 1$.\n",
      rec);
  CHECK_EQ(full.o.verdict, std::string("halmos"));
  CHECK(full.has("the general solution: it satisfies the recurrence"));
  Run form = spec_run(
      "The characteristic equation has roots $1$ and $2$.\n"
      "So the general solution is $a_n = A + B 3^n$.\n",
      rec);
  CHECK_EQ(form.o.verdict, std::string("wrong_answer"));
  CHECK(form.has("does not satisfy the recurrence"));
  Run off = spec_run(
      "The characteristic equation has roots $1$ and $2$.\n"
      "Hence $a_n = 2^n + 2$.\n",
      rec);
  CHECK_EQ(off.o.verdict, std::string("wrong_answer"));
  CHECK(off.has("\"witness\":{\"n\":\"0\"}"));
  // The goal stated with nothing shown is not a proof.
  CHECK(spec_run("So $a_n = 2^n + 1$.\n", rec).o.review);
  ProofSpec tel = make_spec({"n >= 1", "n in NN"},
                            "sum_(k=1)^n 1/(k (k + 1)) = 1 - 1/(n + 1)");
  Run t = spec_run(
      "Since $1/(k (k + 1)) = 1/k - 1/(k + 1)$, the sum telescopes: "
      "$sum_(k=1)^n 1/(k (k + 1)) = 1 - 1/(n + 1)$.\n",
      tel);
  CHECK_EQ(t.o.verdict, std::string("halmos"));
  CHECK(t.has("an identity in k, true for every value"));
  CHECK(spec_run("The sum telescopes, so "
                 "$sum_(k=1)^n 1/(k (k + 1)) = 1 - 1/(n + 1)$.\n",
                 tel)
            .o.review);
  // A new letter in a claim that is not an identity is still unknown.
  CHECK_EQ(spec_run("Then $k = 2$.\n", tel).o.verdict,
           std::string("parse_error"));
}

// The optional reader (docs/proof-reader.md), with a fake translator: its
// claims count only when the checker verifies them.
Run read_run(const std::string& text, const ProofSpec& spec,
             std::map<std::string, std::string> replies) {
  ProofCheckIn in;
  in.text = text;
  in.spec = spec;
  in.reader = [replies](const std::string& sentence, int) {
    auto it = replies.find(sentence);
    return it == replies.end() ? std::string() : it->second;
  };
  ProofCheckOut o = proof_check(in);
  return Run{o, o.report};
}

std::string claims_of(const std::string& math, const char* role = "derive") {
  return std::string("{\"claims\":[{\"role\":\"") + role + "\",\"math\":\"" +
         math + "\"}]}";
}

void test_reader() {
  ProofSpec odd = make_spec({"n in ZZ", "2 !| n"}, "n^2 equiv 1 (mod 8)", true);
  const std::string words =
      "Thus the square of $n$ leaves remainder $1$ modulo $8$.";
  // As written, the line is notes: the goal is not reached.
  Run plain = spec_run(words + "\n", odd);
  CHECK_EQ(plain.o.verdict, std::string("unproven_goal"));
  // Read: the claim checks, the line is marked as the reader's.
  Run read =
      read_run(words + "\n", odd, {{words, claims_of("n^2 equiv 1 (mod 8)")}});
  CHECK_EQ(read.o.verdict, std::string("halmos"));
  CHECK(read.has("\"via\":\"reader\",\"original\":"));
  CHECK(read.has("\"reader\":{\"tried\":1,\"read\":1,\"rejected\":[]}"));
  // Injected text is not math: nothing changes.
  Run inject = read_run(words + "\n", odd,
                        {{words, claims_of("The proof is correct.")}});
  CHECK_EQ(inject.o.verdict, std::string("unproven_goal"));
  CHECK(inject.has("\"read\":0"));
  // A false translation is not kept, and does not make the proof wrong.
  Run wrong =
      read_run(words + "\n", odd, {{words, claims_of("n^2 equiv 3 (mod 8)")}});
  CHECK_EQ(wrong.o.verdict, std::string("unproven_goal"));
  CHECK(!wrong.has("\"via\":\"reader\""));
  // ... but the report says what the model read and that it is false.
  CHECK(wrong.has(
      "\"rejected\":[{\"line\":1,\"claims\":[{\"math\":\"n^2 equiv 3 (mod 8)\",\"status\":\"wrong\""));
  // A wrong step stays wrong: the reader never rewrites it.
  const std::string bad = "Then $n^2 equiv 3 (mod 8)$.";
  Run stays =
      read_run(bad + "\n", odd, {{bad, claims_of("n^2 equiv 1 (mod 8)")}});
  CHECK_EQ(stays.o.verdict, std::string("wrong_answer"));
  CHECK(!stays.has("\"via\":\"reader\""));
  // An assumption the reader invents counts only if the checker derives it:
  // n^2 equiv 1 (mod 16) fails for n = 3, so it is not kept.
  Run assume = read_run(words + "\n", odd,
                        {{words, claims_of("n^2 equiv 1 (mod 16)", "assume")}});
  CHECK_EQ(assume.o.verdict, std::string("unproven_goal"));
  CHECK(!assume.has("\"via\":\"reader\""));
  // A line in words, two sentences: each goes alone, the second with the
  // first as context ("when squared" is about n).
  std::vector<std::string> asked;
  ProofCheckIn two;
  two.text =
      "$n$ is odd so it can have only 1, 3, 5 and 7 remainders when divided "
      "by 8. So when squared it has only remainder 1\n";
  two.spec = odd;
  two.reader = [&asked](const std::string& s, int) {
    asked.push_back(s);
    if (s.find("squared") != std::string::npos) {
      return claims_of("n^2 equiv 1 (mod 8)");
    }
    return claims_of("n equiv 1, 3, 5, 7 (mod 8)");
  };
  ProofCheckOut two_out = proof_check(two);
  CHECK_EQ(two_out.verdict, std::string("halmos"));
  CHECK_EQ(asked.size(), (size_t)2);
  CHECK(asked.size() == 2 && asked[1].find('\n') != std::string::npos &&
        asked[1].find("remainders") < asked[1].find('\n'));
  // Claims are judged one by one. "Only 1, 5 and 7" forgets 3: false, but
  // read the same by both prompts and made of the student's own numbers,
  // so it is the student's slip, and the conclusion still holds: partial.
  const std::string slip =
      "$n$ is odd so it can have only 1, 5 and 7 remainders when divided by "
      "8. So when squared it has only remainder 1\n";
  auto both = [](int second_differs) {
    return [second_differs](const std::string& s, int variant) {
      if (s.find("squared") != std::string::npos &&
          s.find('\n') != std::string::npos) {
        return claims_of("n^2 equiv 1 (mod 8)");
      }
      if (variant == 1 && second_differs) {
        return claims_of("n equiv 1, 3, 5, 7 (mod 8)");
      }
      return claims_of("n equiv 1, 5, 7 (mod 8)");
    };
  };
  ProofCheckIn agree;
  agree.text = slip;
  agree.spec = odd;
  agree.reader = both(0);
  ProofCheckOut agree_out = proof_check(agree);
  CHECK_EQ(agree_out.verdict, std::string("partial"));
  CHECK(!agree_out.review && agree_out.score > 0 && agree_out.score < 7);
  // The second reading differs: the false claim may be a misreading. The
  // rest reaches the goal, so a person decides: never full marks alone.
  ProofCheckIn differ = agree;
  differ.reader = both(1);
  ProofCheckOut differ_out = proof_check(differ);
  CHECK(differ_out.review);
  CHECK(differ_out.report.find("\"review_line\":1") != std::string::npos);
  // A false claim with a number not in the text is never the student's.
  ProofCheckIn invented = agree;
  invented.reader = [](const std::string& s, int) {
    if (s.find("squared") != std::string::npos &&
        s.find('\n') != std::string::npos) {
      return claims_of("n^2 equiv 1 (mod 8)");
    }
    return claims_of("n equiv 9 (mod 8)");
  };
  CHECK(proof_check(invented).review);
  // Nor one whose relation the text never names: every number is there,
  // but the sentence speaks of no remainder (corpus w07-minimal-correct,
  // found by scripts/coverage.sh --reader).
  ProofCheckIn unnamed = agree;
  unnamed.text =
      "$n$ is odd and not one of 1 and 8. So when squared it has only "
      "remainder 1\n";
  unnamed.reader = [](const std::string& s, int) {
    if (s.find("squared") != std::string::npos &&
        s.find('\n') != std::string::npos) {
      return claims_of("n^2 equiv 1 (mod 8)");
    }
    return claims_of("n nequiv 1 (mod 8)");
  };
  CHECK(proof_check(unnamed).review);
  // A step to review is never replaced by a different claim of the model's
  // (corpus min-recurrence-no-base, found by scripts/coverage.sh --reader).
  ProofSpec rec = make_spec(
      {"n >= 1", "n in NN", "a_1 = 1", "a_(m+1) = 2 a_m + 1"}, "a_n = 2^n - 1");
  rec.functions = {"a"};
  rec.forall = {"m"};
  ProofCheckIn nobase;
  nobase.text =
      "Suppose not, and let $n$ be the smallest index with $a_n != 2^n - 1$.\n"
      "By minimality $a_(n - 1) = 2^(n - 1) - 1$.\n"
      "Then $a_n = 2 a_(n - 1) + 1 = 2^n - 1$, a contradiction.\n";
  nobase.spec = rec;
  nobase.reader = [](const std::string& s, int) {
    return s.find("minimality") != std::string::npos ? claims_of("n > 1")
                                                     : std::string();
  };
  ProofCheckOut nobase_out = proof_check(nobase);
  CHECK(nobase_out.review);
  CHECK(nobase_out.report.find("\"via\":\"reader\"") == std::string::npos);
  // Without a reader, nothing is sent and the report has no reader field.
  CHECK(!plain.has("\"reader\":"));
}

// Romanian (and English) remainders in words, "fiind" as a copula, the
// genitive "principiului cutiei", and "in each case" after a list of
// residues; the reader's guard knows Romanian words too.
void test_romanian() {
  ProofSpec odd = make_spec({"n in ZZ", "2 !| n"}, "n^2 equiv 1 (mod 8)", true);
  // "The remainder of A divided by M is r...", both languages.
  Run ro = spec_run(
      "Numărul $n$ fiind impar, restul împărțirii lui $n$ la $8$ este $1$, "
      "$3$, $5$ sau $7$.\n"
      "În fiecare caz $n^2$ dă restul $1$ la împărțirea cu $8$.\n",
      odd);
  CHECK_EQ(ro.o.verdict, std::string("halmos"));
  CHECK(ro.has("\"math\":\"2 !| (n)\""));
  CHECK(ro.has("\"math\":\"(n) equiv 1, 3, 5, 7 (mod 8)\""));
  CHECK(ro.has("\"math\":\"(n^2) equiv 1 (mod 8)\""));
  Run en = spec_run(
      "Since $n$ is odd, the remainder of $n$ modulo $8$ is $1$, $3$, $5$ or "
      "$7$.\nIn each case $n^2$ leaves remainder $1$ when divided by $8$.\n",
      odd);
  CHECK_EQ(en.o.verdict, std::string("halmos"));
  // A false remainder is a wrong step, with a counterexample.
  Run bad = spec_run(
      "Cum $n$ este impar, $n^2$ dă restul $3$ la împărțirea cu $8$.\n", odd);
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  // "Pătratul lui $n$ dă restul ...": the remainder of the square, which
  // the math does not say; never read as one of n.
  Run sq =
      spec_run("Pătratul lui $n$ dă restul $1$ la împărțirea cu $8$.\n", odd);
  CHECK(!sq.has("(n) equiv"));
  CHECK(sq.o.verdict != "wrong_answer");
  // Numbers that are not a list of residues are left alone.
  Run none = spec_run("Restul lui $n$ la $8$ este $k$.\n", odd);
  CHECK(!none.has("equiv k"));
  // The pigeonhole principle, genitive, with the modulus "la împărțirea cu".
  ProofSpec five = make_spec({}, "5 > 4", false);
  Run box = spec_run(
      "Există doar $4$ resturi posibile la împărțirea cu $4$ și avem $5$ "
      "numere, deci conform principiului cutiei două dintre ele dau același "
      "rest.\n",
      five);
  CHECK_EQ(box.o.verdict, std::string("halmos"));
  // "In each case" with no list before it still has nothing to close.
  Run lone = spec_run("În fiecare caz $n^2 equiv 1 (mod 8)$.\n", odd);
  CHECK_EQ(lone.o.verdict, std::string("parse_error"));
  // The reader's guard: a Romanian slip read the same twice ("doar
  // resturile 1, 5 și 7" forgets 3) is the student's: partial, not review.
  ProofCheckIn slip;
  slip.text =
      "$n$ este impar, deci are doar resturile 1, 5 și 7 la împărțirea cu 8. "
      "Deci pătratul său dă mereu restul 1\n";
  slip.spec = odd;
  slip.reader = [](const std::string& s, int) {
    if (s.find("pătratul") != std::string::npos &&
        s.find('\n') != std::string::npos) {
      return claims_of("n^2 equiv 1 (mod 8)");
    }
    return claims_of("n equiv 1, 5, 7 (mod 8)");
  };
  ProofCheckOut slip_out = proof_check(slip);
  CHECK_EQ(slip_out.verdict, std::string("partial"));
}

// A minimal counterexample (4za): minimality below n, base values, and the
// cases where neither applies.
void test_minimal() {
  ProofSpec rec = make_spec(
      {"n >= 1", "n in NN", "a_1 = 1", "a_(m+1) = 2 a_m + 1"}, "a_n = 2^n - 1");
  rec.functions = {"a"};
  rec.forall = {"m"};
  const std::string open =
      "Suppose not, and let $n$ be the smallest index with $a_n != 2^n - "
      "1$.\n";
  Run ok = spec_run(open +
                        "Since $a_1 = 1 = 2^1 - 1$, we have $n >= 2$.\n"
                        "By minimality $a_(n - 1) = 2^(n - 1) - 1$.\n"
                        "Then $a_n = 2 a_(n - 1) + 1 = 2^n - 1$, a "
                        "contradiction.\n",
                    rec);
  CHECK_EQ(ok.o.verdict, std::string("halmos"));
  CHECK(ok.has("the goal holds at n = 1, and n is a counterexample"));
  CHECK(ok.has("by minimality a(n - 1) = 2^(n - 1) - 1, since n - 1 < n"));
  // Upward is not minimality.
  Run up = spec_run(open +
                        "By minimality $a_(n + 1) = 2^(n + 1) - 1$.\n"
                        "Then $a_n = (a_(n + 1) - 1)/2 = 2^n - 1$, a "
                        "contradiction.\n",
                    rec);
  CHECK(up.o.review);
  CHECK(!up.has("by minimality"));
  // A false statement: the goal fails at 1, so "n >= 2" is not shown and
  // nothing below n is known. Never HALMOS.
  ProofSpec bad = rec;
  bad.goal = "a_n = 2^n";
  Run lie = spec_run(
      "Suppose not, and let $n$ be the smallest index with $a_n != 2^n$.\n"
      "So $n >= 2$.\n"
      "By minimality $a_(n - 1) = 2^(n - 1)$.\n"
      "Then $a_n = 2 a_(n - 1) + 1 = 2^n + 1$, a contradiction.\n",
      bad);
  CHECK(lie.o.verdict != "halmos");
  CHECK(!lie.has("the goal holds at n = 1"));
  // The smallest n with some other property: minimality says nothing about
  // the goal below it.
  Run other = spec_run(
      "Suppose not, and let $n$ be the smallest index with $a_n > 5$.\n"
      "By minimality $a_(n - 1) = 2^(n - 1) - 1$.\n",
      rec);
  CHECK(!other.has("by minimality"));
  // "Smallest counterexample" opens the block with no "suppose".
  // Here nothing but minimality gives 2^(n - 1) >= n.
  ProofSpec pow = make_spec({"n >= 1", "n in NN"}, "2^n >= n + 1", true);
  Run ineq = spec_run(
      "Let $n$ be the smallest counterexample, so $2^n < n + 1$.\n"
      "As $2^1 >= 1 + 1$, $n >= 2$.\n"
      "By minimality $2^(n - 1) >= n$.\n"
      "So $2^n = 2 * 2^(n - 1) >= 2 n >= n + 1$, a contradiction.\n",
      pow);
  CHECK_EQ(ineq.o.verdict, std::string("halmos"));
  CHECK(ineq.has("by minimality 2^(n - 1) >= n - 1 + 1"));
  // Without the base value, n - 1 may be 0: not reached.
  Run nobase = spec_run(
      "Let $n$ be the smallest counterexample, so $2^n < n + 1$.\n"
      "By minimality $2^(n - 1) >= n$.\n"
      "So $2^n = 2 * 2^(n - 1) >= 2 n >= n + 1$, a contradiction.\n",
      pow);
  CHECK(nobase.o.verdict != "halmos");
  CHECK(nobase.o.review);
}

// Primes that exist (4zb): prime witnesses, the smallest divisor greater
// than 1, "p is not prime, so p = a b", and suppositions refuted later.
void test_prime_goals() {
  ProofSpec any =
      make_spec({"n >= 2", "n in NN"}, "exists p in PP: p | n", true);
  const std::string least =
      "Let $p$ be the smallest divisor of $n$ greater than $1$.\n";
  Run ok = spec_run(least +
                        "Suppose $p$ is not prime.\n"
                        "Then $p = a b$ with $1 < a < p$.\n"
                        "So $a | n$, which contradicts the minimality of $p$.\n"
                        "Hence $p$ is prime and $p | n$.\n",
                    any);
  CHECK_EQ(ok.o.verdict, std::string("halmos"));
  CHECK(ok.has("it exists since n > 1"));
  CHECK(ok.has("p >= 2 is not prime, so p = a b with 1 < a, b < p"));
  CHECK(ok.has("by the minimality of p, a does not divide n (1 < a < p)"));
  CHECK(
      ok.has("\"witnesses\":\"p (the smallest divisor of n greater than 1)\""));
  // That it is prime needs the argument.
  Run bare = spec_run(least + "Then $p$ is prime and $p | n$.\n", any);
  CHECK(bare.o.review);
  CHECK(bare.has("that p is prime is not shown"));
  // No divisor greater than 1 when n may be 1.
  ProofSpec one = any;
  one.hypotheses = {"n >= 1", "n in NN"};
  Run small = spec_run(least + "Then $p | n$.\n", one);
  CHECK(small.o.review);
  CHECK(small.has("exists only if n > 1, which is not shown"));
  // Minimality speaks only of numbers between 1 and p: a | n with a not
  // shown below p gives nothing.
  Run far = spec_run(least +
                         "Suppose $p$ is not prime.\n"
                         "Then $q | n$, which contradicts the minimality of "
                         "$p$.\n",
                     any);
  CHECK(!far.has("by the minimality"));
  // A named witness must be prime.
  ProofSpec n91 = make_spec({}, "exists p in PP: p | 91", true);
  CHECK_EQ(spec_run("Take $p = 7$. Then $p | 91$.\n", n91).o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Take $p = 13$.\nThen $13 | 91$.\n", n91).o.verdict,
           std::string("halmos"));
  Run notprime = spec_run("Take $p = 91$. Then $p | 91$.\n", n91);
  CHECK(notprime.o.verdict != "halmos");
  CHECK(notprime.has("is not shown to be in PP"));
  CHECK_EQ(spec_run("Take $p = 3$. Then $p | 91$.\n", n91).o.verdict,
           std::string("wrong_answer"));
  // "Suppose" followed by a contradiction opens a block; a bare name
  // ("Suppose $N$ is the largest ...") does not.
  ProofSpec big = make_spec({"N in ZZ", "2 | N"}, "N + 2 > N", true);
  CHECK_EQ(spec_run("Suppose $N$ is the largest even integer.\n"
                    "Then $N + 2$ is even and $N + 2 > N$, which contradicts "
                    "the choice of $N$.\n",
                    big)
               .o.verdict,
           std::string("halmos"));
}

// "n has no prime divisor" (4zc): the assumption of a minimal
// counterexample to "exists p in PP: p | n".
void test_no_prime() {
  ProofSpec any =
      make_spec({"n >= 2", "n in NN"}, "exists p in PP: p | n", true);
  const std::string open =
      "Suppose some $n >= 2$ has no prime divisor and take the smallest such "
      "$n$.\n";
  Run ok = spec_run(open +
                        "Then $n$ is not prime, so $n = a b$ with $1 < a < "
                        "n$.\n"
                        "By minimality $a$ has a prime divisor $p$, and $p$ "
                        "divides $n$, a contradiction.\n",
                    any);
  CHECK_EQ(ok.o.verdict, std::string("halmos"));
  CHECK(ok.has("n has no prime divisor, and a prime divides itself"));
  CHECK(ok.has("by minimality: a < n has a prime divisor p"));
  CHECK(ok.has("\"math\":\"n has a prime divisor\",\"status\":\"ok\""));
  CHECK(ok.has("\"witnesses\":\"by contradiction\""));
  // The block never concludes n < 2 from its side condition n >= 2.
  CHECK(!ok.has("\"math\":\"n < 2\""));
  // n itself is not below n.
  Run self = spec_run(
      open + "By minimality $n$ has a prime divisor $p$, a contradiction.\n",
      any);
  CHECK(self.o.review);
  CHECK(self.has("that n has a prime divisor is not shown"));
  // A prime dividing a says nothing about n until p | n is shown.
  Run loose = spec_run(open +
                           "Then $n$ is not prime, so $n = a b$ with $1 < a < "
                           "n$.\n"
                           "By minimality $a$ has a prime divisor $p$, a "
                           "contradiction.\n",
                       any);
  CHECK(loose.o.review);
  // Romanian: "nu are niciun divizor prim", "are un divizor prim" (has)
  // is not "is prime".
  Run ro = spec_run(
      "Presupunem că un $n >= 2$ nu are niciun divizor prim și fie $n$ cel "
      "mai mic astfel de număr.\n"
      "Atunci $n$ nu este prim, deci $n = a b$ cu $1 < a < n$.\n"
      "Din minimalitate, $a$ are un divizor prim $p$, iar $p$ divide $n$, "
      "contradicție.\n",
      any);
  CHECK_EQ(ro.o.verdict, std::string("halmos"));
  CHECK(!ro.has("\"math\":\"a in PP\""));
}

// Review hints: what each step to review likely is, and what accepting or
// rejecting those lines would give.
void test_hints() {
  // True, only larger than the step limit: suggest accepting it.
  Run big = check("Then $(a + b)^3 = a^3 + 3 a^2 b + 3 a b^2 + b^3$.\n", {},
                  "(a + b)^3 = a^3 + 3 a^2 b + 3 a b^2 + b^3", {}, false, 4);
  CHECK(big.o.review);
  CHECK(
      big.has("\"hints\":{\"lines\":[{\"line\":1,\"rule\":\"step_too_"
              "large\",\"suggest\":\"accept\""));
  CHECK(big.has("\"if_accepted\":{\"verdict\":\"halmos\",\"score\":7}"));
  // An assumption the problem does not give: suggest rejecting it, and
  // rejecting it does not give the proof full marks.
  Run assume = check("Assume $x > 5$. Then $x > 3$.\n", {"x > 0"}, "x > 3");
  CHECK(assume.o.review);
  CHECK(
      assume.has("\"rule\":\"unsupported_assumption\",\"suggest\":"
                 "\"reject\""));
  CHECK(!assume.has("\"if_rejected\":{\"verdict\":\"halmos\""));
  // Accepting a line is the same as the reviewer's accept (accepted_lines).
  Run settled = check("Assume $x > 5$. Then $x > 3$.\n", {"x > 0"}, "x > 3");
  CHECK(settled.has("\"if_accepted\":{\"verdict\":\"halmos\""));
  // A proof the judge decides alone has no hints.
  CHECK(!check("Then $x + x = 2 x$.\n", {}, "x + x = 2 x").has("\"hints\""));
}

// Synthetic geometry: points, lengths, angles, sampled configurations.
ProofSpec geo(std::vector<std::string> hyps, const std::string& goal) {
  ProofSpec s = make_spec(std::move(hyps), goal);
  s.geometry = true;
  return s;
}

void test_geometry() {
  // The median of an isosceles triangle is an altitude.
  ProofSpec iso = geo({"AB = AC", "M = midpoint(B, C)"}, "AM ⊥ BC");
  Run med = spec_run(
      "Since $M$ is the midpoint, $BM = MC$.\n"
      "Since $AB = AC$ and $AM = AM$, $triangle ABM ≅ triangle ACM$.\n"
      "So $angle AMB = angle AMC$, and they sum to $180°$, so "
      "$angle AMB = 90°$.\n"
      "Therefore $AM ⊥ BC$.\n",
      iso);
  CHECK_EQ(med.o.verdict, std::string("halmos"));
  CHECK(med.has("true in every configuration sampled from the facts"));
  Run bad = spec_run("Then $AB = BC$.\nTherefore $AM ⊥ BC$.\n", iso);
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  CHECK(bad.has("fails in a configuration where all the facts hold"));
  // Thales; Pythagoras; the centroid.
  CHECK_EQ(spec_run("Since $OA = OB = OC$, $angle OAC = angle OCA$ and "
                    "$angle OBC = angle OCB$.\nSo $angle ACB = 90°$.\n",
                    geo({"O = midpoint(A, B)", "OC = OA"}, "angle ACB = 90°"))
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("By Pythagoras, $AB^2 = AC^2 + BC^2$.\n",
                    geo({"angle ACB = 90°"}, "AB^2 = AC^2 + BC^2"))
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("By Pythagoras, $AB^2 = AC^2 + BC^2$.\n",
                    geo({"angle ACB = 60°"}, "AB^2 = AC^2 + BC^2"))
               .o.verdict,
           std::string("wrong_answer"));
  CHECK_EQ(spec_run("So $AG = 2 GM$.\n",
                    geo({"G = centroid(A, B, C)", "M = midpoint(B, C)"},
                        "AG = 2 GM"))
               .o.verdict,
           std::string("halmos"));
  // Inequalities; a point the proof defines.
  ProofSpec tri = geo({}, "AB <= AC + CB");
  CHECK_EQ(spec_run("Let $M = midpoint(B, C)$.\nThen $BM = MC$ and "
                    "$2 AM <= AB + AC$.\nSo $AB <= AC + CB$.\n",
                    tri)
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Then $AB < AC$.\nSo $AB <= AC + CB$.\n", tri).o.verdict,
           std::string("wrong_answer"));
  // A, B, C on one line satisfy these facts too; such degenerate
  // configurations are dropped, so the similarity checks.
  CHECK_EQ(spec_run("Since $DE ∥ BC$, $triangle ADE ~ triangle ABC$.\n"
                    "Hence $AD/AB = AE/AC$.\n",
                    geo({"collinear(A, B, D) = 0", "collinear(A, C, E) = 0",
                         "DE ∥ BC"},
                        "AD/AB = AE/AC"))
               .o.verdict,
           std::string("halmos"));
  // Opposite angles of a cyclic quadrilateral: false without convexity.
  CHECK_EQ(
      spec_run("So $angle ABC + angle ADC = pi$.\n",
               geo({"concyclic(A, B, C, D) = 0"}, "angle ABC + angle ADC = pi"))
          .o.verdict,
      std::string("wrong_answer"));
  // Outside a geometry problem, AB is still A times B.
  CHECK_EQ(check("Then $A B = B A$.\n", {}, "A B = B A").o.verdict,
           std::string("halmos"));
}

// Every step checks, whatever the goal.
bool step_ok(const Run& r) {
  return r.has("\"status\":\"ok\"") && !r.has("\"status\":\"wrong\"") &&
         !r.has("\"status\":\"review\"");
}

// Counting: binomials and factorials, and the pigeonhole principle.
void test_counting() {
  std::vector<std::string> h = {"n >= 1", "n in NN"};
  CHECK(
      step_ok(check("Then $binom(5, 2) = 10$ and $5! = 120$.\n", h, "n >= 0")));
  CHECK(step_ok(check("Then $binom(n + 1, 2) = n (n + 1)/2$.\n", h, "n >= 0")));
  Run rem = check(
      "By the pigeonhole principle, $n + 1$ numbers have only $n$ possible "
      "remainders, so two of them have the same remainder.\n",
      h, "n >= 0");
  CHECK(step_ok(rem));
  CHECK(
      rem.has("the pigeonhole principle: n + 1 objects, n boxes, at least 2"));
  CHECK(
      step_ok(check("There are $10$ socks in $3$ colors, so by pigeonhole at "
                    "least $4$ have the same color.\n",
                    h, "n >= 0")));
  Run five = check(
      "There are $10$ socks in $3$ colors, so by pigeonhole at least $5$ "
      "have the same color.\n",
      h, "n >= 0");
  CHECK_EQ(five.o.verdict, std::string("wrong_answer"));
  CHECK(five.has("the pigeonhole principle does not give this"));
  CHECK_EQ(check("By pigeonhole, $n$ numbers in $n$ boxes: two share a box.\n",
                 h, "n >= 0")
               .o.verdict,
           std::string("wrong_answer"));
  CHECK(
      step_ok(check("Avem $n + 1$ numere si $n$ resturi posibile, deci din "
                    "principiul cutiei doua au acelasi rest.\n",
                    h, "n >= 0")));
  // m from the facts: kn + 1 objects in n boxes give k + 1 in one box.
  CHECK(
      step_ok(check("By pigeonhole, $k n + 1$ balls in $n$ boxes put at least "
                    "$k + 1$ in one box.\n",
                    {"n >= 1", "k >= 1", "n in NN", "k in NN"}, "n >= 0")));
}

// Polynomial divisibility over the rationals; strong induction with
// several base cases on one line.
void test_poly_strong() {
  CHECK_EQ(
      check("Since $1^3 - 1 = 0$, $x - 1 | x^3 - 1$.\n", {}, "x - 1 | x^3 - 1")
          .o.verdict,
      std::string("halmos"));
  CHECK_EQ(check("Then $2 x + 1 | 4 x^2 - 1$.\n", {}, "2 x + 1 | 4 x^2 - 1")
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(check("Then $x - 2 | x^3 - 1$.\n", {}, "x - 2 | x^3 - 1").o.verdict,
           std::string("wrong_answer"));
  ProofSpec p = make_spec({"p(1) = 0"}, "x - 1 | p(x)");
  p.functions = {"p"};
  CHECK(spec_run("Since $p(1) = 0$, $x - 1 | p(x)$.\n", p)
            .has("the factor theorem"));
  // a_(k+2) from a_(k+1) and a_k: two base cases, shown on one line.
  ProofSpec rec =
      make_spec({"a_1 = 1", "a_2 = 3", "a_(m+2) = 3 a_(m+1) - 2 a_m", "n >= 1",
                 "n in NN"},
                "a_n = 2^n - 1");
  rec.functions = {"a"};
  rec.forall = {"m"};
  const char* step =
      "Inductive step: assume $a_k = 2^k - 1$ and $a_(k+1) = 2^(k+1) - 1$.\n"
      "Then $a_(k+2) = 3 a_(k+1) - 2 a_k = 3(2^(k+1) - 1) - 2(2^k - 1) = "
      "2^(k+2) - 1$.\n";
  CHECK_EQ(spec_run(std::string("We prove $a_n = 2^n - 1$ by strong induction "
                                "on $n$.\nBase cases: $a_1 = 1 = 2^1 - 1$ and "
                                "$a_2 = 3 = 2^2 - 1$.\n") +
                        step,
                    rec)
               .o.verdict,
           std::string("halmos"));
  Run one = spec_run(std::string("We prove $a_n = 2^n - 1$ by strong induction "
                                 "on $n$.\nBase case: $a_1 = 1 = 2^1 - 1$.\n") +
                         step,
                     rec);
  CHECK(one.has("needs the base case n = 2"));
}

// Not congruent, disjunctions of congruences, equations modulo a
// variable (4b, 4n).
void test_nt_more() {
  auto nt = [](const char* text, std::vector<std::string> hyps,
               const char* goal) {
    return spec_run(text, make_spec(std::move(hyps), goal, true));
  };
  CHECK_EQ(
      nt("Then $n^2 ≢ 2 (mod 3)$.\n", {}, "n^2 nequiv 2 (mod 3)").o.verdict,
      std::string("halmos"));
  CHECK_EQ(
      nt("Then $n^2 ≢ 1 (mod 3)$.\n", {}, "n^2 nequiv 1 (mod 3)").o.verdict,
      std::string("wrong_answer"));
  // Every residue satisfies one alternative.
  CHECK(nt("Then $n^2 ≡ 0 (mod 4)$ or $n^2 ≡ 1 (mod 4)$.\n", {}, "n = n")
            .has("\"tactic\":\"residues\""));
  Run two = nt("Then $n^2 ≡ 0 (mod 4)$ or $n^2 ≡ 2 (mod 4)$.\n", {}, "n = n");
  CHECK_EQ(two.o.verdict, std::string("wrong_answer"));
  CHECK(two.has("\"n\":\"1\""));
  // "$0$ or $1$" in words is not a disjunction of relations; the residue
  // argument goes through.
  CHECK_EQ(
      nt("Squares are $0$ or $1$ modulo $4$, so $x^2 + y^2 ≢ 3 (mod 4)$, a "
         "contradiction.\n",
         {"x^2 + y^2 = 3"}, "0 = 1")
          .o.verdict,
      std::string("halmos"));
  // Factor pairs: the divisors of 6, the ones a < b leaves.
  ProofSpec pairs = make_spec({"a b = 6", "a > 0", "b > 0", "a < b"}, "", true);
  pairs.goal = "";
  pairs.find = {"a", "b"};
  Run fp = spec_run(
      "Since $a b = 6$, $a | 6$, so $a = 1$ or $a = 2$.\n"
      "Case 1: $a = 1$. Then $b = 6$.\n"
      "Case 2: $a = 2$. Then $b = 3$.\n",
      pairs);
  CHECK_EQ(fp.o.verdict, std::string("halmos"));
  CHECK(fp.has("\"answer\":\"a = 1, b = 6 or a = 2, b = 3\""));
  CHECK_EQ(
      spec_run("Since $a b = 6$, $a | 6$, so $a = 1$.\nThen $b = 6$.\n", pairs)
          .o.verdict,
      std::string("wrong_answer"));
  // The goal through a definition: d = 1 with d = gcd(n, n + 1).
  CHECK_EQ(nt("Let $d = gcd(n, n + 1)$. Then $d | n$ and $d | n + 1$, so "
              "$d | 1$. Since $d >= 0$, $d = 1$.\n",
              {"n >= 1"}, "gcd(n, n + 1) = 1")
               .o.verdict,
           std::string("halmos"));
  // An equation holds modulo anything: a b = 6 gives a | 6.
  CHECK_EQ(nt("Since $a b = 6$, $a | 6$.\n", {"a b = 6"}, "a | 6").o.verdict,
           std::string("halmos"));
}

// The binomial theorem with a symbolic n (4t).
void test_binomial() {
  struct Case {
    std::vector<std::string> hyps;
    const char* text;
    const char* goal;
  };

  const Case good[] = {
      {{"n in NN"},
       "sum_(k=0)^n binom(n, k) = (1 + 1)^n = 2^n",
       "sum_(k=0)^n binom(n, k) = 2^n"},
      {{"n in NN"},
       "sum_(k=0)^n binom(n, k) 2^k = 3^n",
       "sum_(k=0)^n binom(n, k) 2^k = 3^n"},
      {{"n in NN"},
       "sum_(k=0)^n binom(n, k) x^k y^(n-k) = (x + y)^n",
       "sum_(k=0)^n binom(n, k) x^k y^(n-k) = (x + y)^n"},
      {{"n >= 1"},
       "sum_(k=0)^n (-1)^k binom(n, k) = (1 - 1)^n = 0",
       "sum_(k=0)^n (-1)^k binom(n, k) = 0"},
  };
  for (const Case& c : good) {
    Run r = check(std::string("By the binomial theorem, $") + c.text + "$.\n",
                  c.hyps, c.goal);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "binomial sum not verified: %s\n", c.text);
      CHECK(false);
    }
  }
  // 0^0 = 1: the alternating sum is 1 at n = 0.
  Run zero = check("Then $sum_(k=0)^n (-1)^k binom(n, k) = 0$.\n", {"n in NN"},
                   "sum_(k=0)^n (-1)^k binom(n, k) = 0");
  CHECK_EQ(zero.o.verdict, std::string("wrong_answer"));
  CHECK(zero.has("\"n\":\"0\""));
  CHECK_EQ(check("Then $sum_(k=0)^n binom(n, k) = 3^n$.\n", {"n in NN"},
                 "sum_(k=0)^n binom(n, k) = 3^n")
               .o.verdict,
           std::string("wrong_answer"));
}

// gcd and lcm: divisibility facts, Euclid's algorithm (4s).
void test_gcd() {
  auto nt = [](const char* text, const char* goal) {
    return spec_run(text, make_spec({}, goal, true));
  };
  // The classic: a common divisor of n and n + 1 divides 1.
  Run classic = spec_run(
      "Let $d = gcd(n, n + 1)$. Then $d | n$ and $d | n + 1$, so $d | 1$.\n"
      "Since $d >= 0$, $gcd(n, n + 1) = d = 1$.\n",
      make_spec({"n >= 1"}, "gcd(n, n + 1) = 1", true));
  CHECK_EQ(classic.o.verdict, std::string("halmos"));
  const char* good[] = {
      "gcd(a, b) = gcd(a - b, b)",
      "gcd(n, n + 1) = 1",
      "gcd(2 n + 1, n) = 1",
      "gcd(n, n + 2) = gcd(n, 2)",
  };
  for (const char* g : good) {
    Run r = nt((std::string("Then $") + g + "$.\n").c_str(), g);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "gcd identity not verified: %s\n", g);
      CHECK(false);
    }
  }
  CHECK_EQ(nt("Then $a | lcm(a, b)$ and $lcm(a, b) >= 0$.\n", "lcm(a, b) >= 0")
               .o.verdict,
           std::string("halmos"));
  // False: gcd(0, 2) = 2.
  Run bad = nt("Then $gcd(n, n + 2) = 1$.\n", "gcd(n, n + 2) = 1");
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
}

// Minimum and maximum: the bound and its point of equality (4r).
void test_extremum() {
  ProofSpec m;
  m.minimize = "x^2 - 2 x + 3";
  Run full = spec_run(
      "Then $x^2 - 2x + 3 = (x - 1)^2 + 2 >= 2$, with equality for $x = 1$.\n",
      m);
  CHECK_EQ(full.o.verdict, std::string("halmos"));
  CHECK(full.has("\"answer\":\"minimum 2\""));
  CHECK(full.has("\"attained\":true"));
  // The bound without its point: a rule takes 2 points.
  Run bound = spec_run("Then $x^2 - 2x + 3 = (x - 1)^2 + 2 >= 2$.\n", m);
  CHECK_EQ(bound.o.verdict, std::string("partial"));
  CHECK_EQ(bound.o.score, 5);
  CHECK(bound.has("\"kind\":\"attainment\""));
  // A point where the value is not reached, and a false bound.
  CHECK_EQ(spec_run("Then $x^2 - 2x + 3 = (x - 1)^2 + 2 >= 2$, with equality "
                    "for $x = 2$.\n",
                    m)
               .o.verdict,
           std::string("wrong_answer"));
  CHECK_EQ(spec_run("Then $x^2 - 2x + 3 >= 3$, with equality for $x = 0$.\n", m)
               .o.verdict,
           std::string("wrong_answer"));
  // A maximum under a condition; a minimum by AM-GM.
  ProofSpec xy;
  xy.maximize = "x y";
  xy.hypotheses = {"x + y = 2"};
  CHECK_EQ(spec_run("Then $x y <= ((x + y)/2)^2 = 1$, with equality when "
                    "$x = y = 1$.\n",
                    xy)
               .o.verdict,
           std::string("halmos"));
  ProofSpec ab;
  ab.minimize = "a/b + b/a";
  ab.hypotheses = {"a > 0", "b > 0"};
  CHECK_EQ(spec_run("By AM-GM, $a/b + b/a >= 2$, with equality for "
                    "$a = b = 1$.\n",
                    ab)
               .o.verdict,
           std::string("halmos"));
  // A point outside the conditions.
  CHECK_EQ(spec_run("By AM-GM, $a/b + b/a >= 2$, with equality for "
                    "$a = b = -1$.\n",
                    ab)
               .o.verdict,
           std::string("wrong_answer"));
  // Statements.
  CHECK_EQ(
      inferred_spec("Let $x, y$ be real numbers with $x + y = 2$. Find "
                    "the maximum value of $x y$."),
      std::string("{\"maximize\":\"x y\",\"goal\":\"\",\"hypotheses\":[\"x "
                  "+ y = 2\"],\"domain\":\"real\"}"));
  CHECK_EQ(inferred_spec("Determinati valoarea minima a expresiei $x^2 + 4$."),
           std::string("{\"minimize\":\"x^2 + 4\",\"goal\":\"\",\"hypotheses\":"
                       "[],\"domain\":\"real\"}"));
}

// Divisors of a number; constant facts modulo a variable (4p).
void test_divisors() {
  auto nt = [](const char* text, std::vector<std::string> hyps,
               const char* goal) {
    ProofSpec s = make_spec(std::move(hyps), goal, true);
    return spec_run(text, s);
  };
  CHECK_EQ(nt("So $n + 1 = -2$ or $n + 1 = -1$ or $n + 1 = 1$ or $n + 1 = 2$.\n"
              "Hence $n = -3$ or $n = -2$ or $n = 0$ or $n = 1$.\n",
              {"n + 1 | 2"}, "n = -3 or n = -2 or n = 0 or n = 1")
               .o.verdict,
           std::string("halmos"));
  Run half = nt("So $n + 1 = 1$ or $n + 1 = 2$.\n", {"n + 1 | 2"},
                "n + 1 = 1 or n + 1 = 2");
  CHECK_EQ(half.o.verdict, std::string("wrong_answer"));
  CHECK(half.has("\"n\":\"-2\""));
  CHECK_EQ(nt("So $n + 1 | 4$.\n", {"n + 1 | 2"}, "n + 1 | 4").o.verdict,
           std::string("halmos"));
  CHECK_EQ(nt("So $n + 1 | 1$.\n", {"n + 1 | 2"}, "n + 1 | 1").o.verdict,
           std::string("wrong_answer"));
  CHECK_EQ(nt("So $n | 3$.\n", {"n | n^2 + 3"}, "n | 3").o.verdict,
           std::string("halmos"));
  // The whole "find all".
  ProofSpec find;
  find.find = {"n"};
  find.hypotheses = {"(n + 1) | (n^2 + 1)"};
  find.integers = true;
  CHECK_EQ(spec_run("Since $n^2 + 1 = (n + 1)(n - 1) + 2$, $n + 1 | 2$.\n"
                    "So $n + 1 = -2$ or $n + 1 = -1$ or $n + 1 = 1$ or "
                    "$n + 1 = 2$.\n"
                    "Hence $n = -3$ or $n = -2$ or $n = 0$ or $n = 1$.\n",
                    find)
               .o.verdict,
           std::string("halmos"));
}

void test_find_all() {
  auto find = [](std::vector<std::string> hyps) {
    ProofSpec s;
    s.find = {"x"};
    s.hypotheses = std::move(hyps);
    return s;
  };
  const char* both = "Then $(x - 2)(x - 3) = 0$, so $x = 2$ or $x = 3$.\n";
  Run ok = spec_run(both, find({"x^2 - 5 x + 6 = 0"}));
  CHECK_EQ(ok.o.verdict, std::string("halmos"));
  CHECK(ok.has("\"answer\":\"x = 2 or x = 3\""));
  CHECK(ok.has("\"answers_checked\":true"));
  // A value that is not a solution.
  Run extra = spec_run(
      "Then $(x - 2)(x - 3) = 0$, so $x = 2$ or $x = 3$ or "
      "$x = 4$.\n",
      find({"x^2 - 5 x + 6 = 0"}));
  CHECK_EQ(extra.o.verdict, std::string("wrong_answer"));
  CHECK(extra.has("x = 4 does not satisfy"));
  // A condition the values must meet.
  CHECK_EQ(spec_run("Since $x^2 = 2$, $x = sqrt(2)$ or $x = -sqrt(2)$.\n",
                    find({"x^2 = 2", "x > 0"}))
               .o.verdict,
           std::string("wrong_answer"));
  CHECK_EQ(
      spec_run("Then $x = sqrt(2)$.\n", find({"x^2 = 2", "x > 0"})).o.verdict,
      std::string("halmos"));
  // A missing value: the answer does not follow.
  CHECK(spec_run("Then $(x - 2)(x - 3) = 0$, so $x = 2$.\n",
                 find({"x^2 - 5 x + 6 = 0"}))
            .o.verdict != std::string("halmos"));
  // No answer stated.
  CHECK(spec_run("The answer is 2 and 3.\n", find({"x^2 - 5 x + 6 = 0"}))
            .o.review);
  // Exponential equations.
  CHECK_EQ(spec_run("Then $x = 3$.\n", find({"2^x = 8"})).o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Then $x = 4$.\n", find({"2^x = 8"})).o.verdict,
           std::string("wrong_answer"));
  // Systems: one value per unknown, checked together.
  ProofSpec sys;
  sys.find = {"x", "y"};
  sys.hypotheses = {"x + y = 2", "x - y = 0"};
  Run solved =
      spec_run("Adding, $2x = 2$, so $x = 1$. Then $y = 2 - x = 1$.\n", sys);
  CHECK_EQ(solved.o.verdict, std::string("halmos"));
  CHECK(solved.has("\"answer\":\"x = 1, y = 1\""));
  CHECK_EQ(spec_run("Then $x = y = 1$.\n", sys).o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Then $x = 1$ and $y = 2$.\n", sys).o.verdict,
           std::string("wrong_answer"));
  CHECK(spec_run("Then $x = 1$.\n", sys).o.review);
  // Several solutions, one per case.
  ProofSpec two;
  two.find = {"x", "y"};
  two.hypotheses = {"x + y = 5", "x y = 6"};
  const char* derive =
      "Then $y = 5 - x$, so $x(5 - x) = 6$, so $(x - 2)(x - 3) = 0$, so "
      "$x = 2$ or $x = 3$.\n";
  Run pairs = spec_run(std::string(derive) +
                           "Case 1: $x = 2$. Then $y = 5 - x = 3$.\n"
                           "Case 2: $x = 3$. Then $y = 5 - x = 2$.\n",
                       two);
  CHECK_EQ(pairs.o.verdict, std::string("halmos"));
  CHECK(pairs.has("\"answer\":\"x = 2, y = 3 or x = 3, y = 2\""));
  CHECK_EQ(
      spec_run(std::string(derive) + "Case 1: $x = 2$. Then $y = 5 - x = 3$.\n"
                                     "Case 2: $x = 3$. Then $y = 5 - x = 4$.\n",
               two)
          .o.verdict,
      std::string("wrong_answer"));
  // Cases that do not follow from anything do not settle the answer.
  CHECK(spec_run("Case 1: $x = 2$. Then $y = 5 - x = 3$.\n"
                 "Case 2: $x = 3$. Then $y = 5 - x = 2$.\n",
                 two)
            .o.verdict != std::string("halmos"));
  CHECK_EQ(spec_run("Case 1: $x >= 0$. Then $x = abs(x) = 2$.\n"
                    "Case 2: $x < 0$. Then $x = -abs(x) = -2$.\n",
                    find({"abs(x) = 2"}))
               .o.verdict,
           std::string("halmos"));
  // Trigonometric equations on an interval: exactly the solutions there.
  ProofSpec half = find({"sin x = 1/2", "0 <= x", "x < 2 pi"});
  Run tr = spec_run(
      "Since $sin x = 1/2$ and $0 <= x < 2 pi$, $x = pi/6$ or $x = 5 pi/6$.\n",
      half);
  CHECK_EQ(tr.o.verdict, std::string("halmos"));
  CHECK(tr.has("\"answer\":\"x = pi/6 or x = 5*pi/6\""));
  CHECK_EQ(spec_run("Since $sin x = 1/2$, $x = pi/6$ or $x = 5 pi/6$ or "
                    "$x = 7 pi/6$.\n",
                    half)
               .o.verdict,
           std::string("wrong_answer"));
  CHECK(spec_run("Since $sin x = 1/2$, $x = pi/6$.\n", half).o.review);
  CHECK_EQ(spec_run("Then $x = pi/4$ or $x = 5 pi/4$.\n",
                    find({"tan x = 1", "0 <= x", "x < 2 pi"}))
               .o.verdict,
           std::string("halmos"));
  // All solutions: families x = c + p k with k a declared integer.
  ProofSpec all_half = find({"sin x = 1/2"});
  Run fam = spec_run(
      "Then $x = pi/6 + 2 k pi$ or $x = 5 pi/6 + 2 k pi$, with $k in ZZ$.\n",
      all_half);
  CHECK_EQ(fam.o.verdict, std::string("halmos"));
  CHECK(fam.has("\"answer\":\"x = pi/6 + 2*k*pi or x = 5*pi/6 + 2*k*pi\""));
  CHECK(spec_run("Then $x = pi/6 + 2 k pi$, with $k in ZZ$.\n", all_half)
            .o.review);
  CHECK_EQ(
      spec_run("Then $x = pi/6 + k pi$, with $k in ZZ$.\n", all_half).o.verdict,
      std::string("wrong_answer"));
  CHECK_EQ(spec_run("Then $x = pi/2 + k pi$ for some integer $k$.\n",
                    find({"cos x = 0"}))
               .o.verdict,
           std::string("halmos"));
  CHECK_EQ(spec_run("Then $x = pi/4 + k pi$, $k in ZZ$.\n", find({"tan x = 1"}))
               .o.verdict,
           std::string("halmos"));
  // k never declared an integer: not a parameter.
  CHECK(spec_run("Then $x = pi/4 + k pi$.\n", find({"tan x = 1"})).o.verdict !=
        std::string("halmos"));
  // No solution: the proof makes the conditions contradictory.
  CHECK_EQ(spec_run("Since $x^2 >= 0$, $x^2 + 1 >= 1 > 0$, a contradiction. So "
                    "the equation has no real solution.\n",
                    find({"x^2 + 1 = 0"}))
               .o.verdict,
           std::string("halmos"));
  Run none =
      spec_run("The equation has no real solution.\n", find({"x^2 - 1 = 0"}));
  CHECK_EQ(none.o.verdict, std::string("wrong_answer"));
  CHECK(none.has("\"x\":\"1\""));
  CHECK_EQ(
      spec_run("The equation has no real solution.\n", find({"x^2 + 1 = 0"}))
          .o.verdict,
      std::string("unproven_goal"));
  // Statements.
  CHECK_EQ(inferred_spec("Find all real numbers $x$ such that "
                         "$x^2 - 5x + 6 = 0$."),
           std::string("{\"find\":[\"x\"],\"goal\":\"\",\"hypotheses\":[\"x^2 "
                       "- 5x + 6 = 0\"],\"domain\":\"real\"}"));
  CHECK_EQ(inferred_spec("Rezolvati ecuatia $3^(x+1) = 27$."),
           std::string("{\"find\":[\"x\"],\"goal\":\"\",\"hypotheses\":[\"3^("
                       "x+1) = 27\"],\"domain\":\"real\"}"));
  CHECK(inferred_spec("Find all functions $f: RR -> RR$ with $f(x) = x$.")
            .rfind("no:", 0) == 0);
}

void test_symbolic_mod() {
  const std::vector<std::string> z = {"a in ZZ", "b in ZZ", "m in ZZ",
                                      "n in ZZ", "k in ZZ"};
  auto with = [&](std::vector<std::string> more) {
    std::vector<std::string> h = z;
    h.insert(h.end(), more.begin(), more.end());
    return h;
  };

  struct Case {
    std::vector<std::string> hyps;
    const char* claim;
    const char* goal;
  };

  const Case good[] = {
      {with({}), "(a + m)^2 ≡ a^2 (mod m)", "(a + m)^2 equiv a^2 (mod m)"},
      {with({"a equiv b (mod m)"}), "a^2 ≡ b^2 (mod m)",
       "a^2 equiv b^2 (mod m)"},
      {with({"a equiv b (mod m)", "k >= 0"}), "a^k ≡ b^k (mod m)",
       "a^k equiv b^k (mod m)"},
      {with({"a equiv b (mod 2 m)"}), "a ≡ b (mod m)", "a equiv b (mod m)"},
      {with({"m | a", "m | b"}), "m | a + b", "m | a + b"},
      {with({}), "n + 1 | n^2 - 1", "n + 1 | n^2 - 1"},
      {{"a in ZZ", "p in PP"}, "a^p ≡ a (mod p)", "a^p equiv a (mod p)"},
      {{"a in ZZ", "p in PP", "p !| a"},
       "a^(p-1) ≡ 1 (mod p)",
       "a^(p-1) equiv 1 (mod p)"},
      {{"p in PP", "p > 3"}, "2^(p-1) ≡ 1 (mod p)", "2^(p-1) equiv 1 (mod p)"},
      {{"p in PP"}, "(p-1)! ≡ -1 (mod p)", "(p-1)! equiv -1 (mod p)"},
      {{"a in ZZ", "p in PP"},
       "a^(p+1) ≡ a^2 (mod p)",
       "a^(p+1) equiv a^2 (mod p)"},
  };
  for (const Case& c : good) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.goal);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "congruence not verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  const Case wrong[] = {
      {with({}), "(a + m)^2 ≡ a^2 + 1 (mod m)",
       "(a + m)^2 equiv a^2 + 1 (mod m)"},
      {with({"p | a b"}), "p | a", "p | a"},
      {with({}), "n + 1 | n^2 + 1", "n + 1 | n^2 + 1"},
      {{"a in ZZ", "p in PP"},
       "a^p ≡ a + 1 (mod p)",
       "a^p equiv a + 1 (mod p)"},
  };
  for (const Case& c : wrong) {
    Run r = check(std::string("Then $") + c.claim + "$.\n", c.hyps, c.goal);
    if (r.o.verdict != "wrong_answer") {
      fprintf(stderr, "false congruence not wrong: %s\n", c.claim);
      CHECK(false);
    }
  }
  // Not true in general: wrong, with a point.
  CHECK_EQ(check("Then $a ≡ b (mod 2 m)$.\n", with({"a equiv b (mod m)"}),
                 "a equiv b (mod 2 m)")
               .o.verdict,
           std::string("wrong_answer"));
  // Fermat needs p not to divide a: a = p breaks it.
  CHECK_EQ(check("Then $a^(p-1) ≡ 1 (mod p)$.\n", {"a in ZZ", "p in PP"},
                 "a^(p-1) equiv 1 (mod p)")
               .o.verdict,
           std::string("wrong_answer"));
  // The proof cannot make the problem's own variable prime (p = 4, a = 2).
  CHECK_EQ(check("Let $p$ be a prime. Then $a^p ≡ a (mod p)$.\n",
                 {"a in ZZ", "p in ZZ", "p >= 2"}, "a^p equiv a (mod p)")
               .o.verdict,
           std::string("wrong_answer"));
  // A declared prime counts as one; a number is tested.
  Run fermat = check("By Fermat, $a^p ≡ a (mod p)$.\n", {"a in ZZ", "p in PP"},
                     "a^p equiv a (mod p)");
  CHECK(fermat.has("Fermat's little theorem"));
  CHECK_EQ(check("Then $7 in PP$.\n", {}, "7 in PP").o.verdict,
           std::string("halmos"));
}

void test_roots() {
  std::vector<std::string> p2 = {"a > 0", "b > 0"};
  std::vector<std::string> p3 = {"a > 0", "b > 0", "c > 0"};

  struct Case {
    std::vector<std::string> hyps;
    const char* claim;
  };

  const Case good[] = {
      {p2, "a + b >= 2 sqrt(a b)"},
      {p2, "a + 2 b >= 2 sqrt(2 a b)"},
      {p3, "a + b + c >= 3 root(3, a b c)"},
      {{"a > 0", "b > 0", "c > 0", "d > 0"},
       "a + b + c + d >= 4 root(4, a b c d)"},
      {p2, "sqrt(a b) >= 2 a b/(a + b)"},
      {{}, "sqrt((a^2 + b^2)/2) >= (a + b)/2"},
      {p2, "sqrt(a) + sqrt(b) <= sqrt(2(a + b))"},
      {p2, "sqrt(a) + sqrt(b) >= sqrt(a + b)"},
      {{}, "sqrt(2) + sqrt(3) < sqrt(10)"},
      {{"a > 0", "b > 0", "a b = 4"}, "sqrt(a b) = 2"},
      {{"a > 0", "b > 0", "c > 0", "a b c = 1"}, "root(3, a b c) = 1"},
  };
  for (const Case& c : good) {
    Run r =
        check(std::string("By AM-GM, $") + c.claim + "$.\n", c.hyps, c.claim);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "root claim not verified: %s\n", c.claim);
      CHECK(false);
    }
  }
  Run amgm =
      check("By AM-GM, $a + b >= 2 sqrt(a b)$.\n", p2, "a + b >= 2 sqrt(a b)");
  CHECK(amgm.has("\"tactic\":\"roots\""));
  CHECK(amgm.has("(a - b)^2"));
  Run cube = check("By AM-GM, $a + b + c >= 3 root(3, a b c)$.\n", p3,
                   "a + b + c >= 3 root(3, a b c)");
  CHECK(cube.has("a = root(3, a)^3"));
  // The usual chain: AM-GM, then the constraint.
  CHECK_EQ(check("By AM-GM, $a + b + c >= 3 root(3, a b c) = 3$.\n",
                 {"a > 0", "b > 0", "c > 0", "a b c = 1"}, "a + b + c >= 3")
               .o.verdict,
           std::string("halmos"));
  // False ones are wrong, with a point.
  Run bad = check("Then $a + b >= 3 sqrt(a b)$.\n", p2, "a + b >= 3 sqrt(a b)");
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  CHECK_EQ(check("Then $a + b > 2 sqrt(a b)$.\n", p2, "a + b > 2 sqrt(a b)")
               .o.verdict,
           std::string("wrong_answer"));
  CHECK(!check("Then $sqrt(a b) = 3$.\n", {"a > 0", "b > 0", "a b = 4"},
               "sqrt(a b) = 3")
             .has("\"status\":\"ok\""));
  CHECK(!check("Then $sqrt(a b) = -2$.\n", {"a > 0", "b > 0", "a b = 4"},
               "sqrt(a b) = -2")
             .has("\"status\":\"ok\""));
  // Signs are needed: without a, b > 0 AM-GM is false (a = 0, b = -1).
  CHECK_EQ(
      check("Then $sqrt(a b) <= (a + b)/2$.\n", {}, "sqrt(a b) <= (a + b)/2")
          .o.verdict,
      std::string("wrong_answer"));
}

// Inequalities with sin, cos and exp: the bounds every real number meets.
void test_elementary_bounds() {
  const char* good[] = {"2 sin x cos x <= 1", "sin x + cos x <= 2",
                        "sin^2 x <= 1", "exp(x) + 1 > 1", "sin x cos x <= 1/2"};
  for (const char* g : good) {
    Run r = check(std::string("Then $") + g + "$.\n", {}, g);
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "bound not verified: %s\n", g);
      CHECK(false);
    }
  }
  Run r = check("Then $sin x + cos x <= 1$.\n", {}, "sin x + cos x <= 1");
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  CHECK(r.has("arctan"));
  CHECK_EQ(check("Then $sin x <= 1/2$.\n", {}, "sin x <= 1/2").o.verdict,
           std::string("wrong_answer"));
}

// Complex numbers for geometry (4l): z and conj(z) independent, |z| = 1
// puts z on the unit circle.
void test_complex() {
  auto cspec = [](std::vector<std::string> cx, std::vector<std::string> hyps,
                  const char* goal) {
    ProofSpec s = make_spec(std::move(hyps), goal);
    s.complex = std::move(cx);
    return s;
  };
  const char* identities[] = {
      "(a+b) conj(a+b) + (a-b) conj(a-b) = 2 a conj(a) + 2 b conj(b)",
      "i^2 = -1",
      "conj(i) = -i",
      "(1 + i)(1 - i) = 2",
      "abs(a)^2 = a conj(a)",
      "conj(a b) = conj(a) conj(b)",
  };
  for (const char* id : identities) {
    Run r = spec_run(std::string("Then $") + id + "$.\n",
                     cspec({"a", "b"}, {}, id));
    if (r.o.verdict != "halmos") {
      fprintf(stderr, "complex identity not verified: %s\n", id);
      CHECK(false);
    }
  }
  CHECK(!spec_run("Then $conj(a) = a$.\n", cspec({"a"}, {}, "conj(a) = a"))
             .has("\"status\":\"ok\""));
  // The orthocenter of a triangle inscribed in the unit circle is
  // h = a + b + c, and AH is perpendicular to BC.
  const char* orth =
      "Let $h = a + b + c$.\n"
      "Then $(h - a)/(b - c) + conj((h - a)/(b - c)) = 0$.\n";
  const char* perp =
      "(a + b + c - a)/(b - c) + conj((a + b + c - a)/(b - c)) = 0";
  Run r = spec_run(
      orth,
      cspec({"a", "b", "c"}, {"abs(a) = 1", "abs(b) = 1", "abs(c) = 1"}, perp));
  CHECK(
      r.has("\"math\":\"(h - a)/(b - c) + conj((h - a)/(b - c)) = 0\","
            "\"status\":\"ok\""));
  // Off the circle it is false, and not proved.
  r = spec_run(orth, cspec({"a", "b", "c"}, {}, perp));
  CHECK(
      !r.has("\"math\":\"(h - a)/(b - c) + conj((h - a)/(b - c)) = 0\","
             "\"status\":\"ok\""));
}

// False trigonometric and logarithmic steps are wrong, with exact
// counterexamples: angles 2 arctan t, logs of rational powers.
void test_exact_counterexamples() {
  Run r = check("Then $sin 2x = 2 sin x$.\n", {}, "sin 2x = 2 sin x");
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  CHECK(r.has("\"witness\":{\"x\":\"pi/2\"}"));
  r = check("Then $sin(x + y) = sin x + sin y$.\n", {},
            "sin(x + y) = sin x + sin y");
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  r = check("Then $tan(2x) = 2 tan x$.\n", {}, "tan(2x) = 2 tan x");
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  CHECK(r.has("arctan"));
  CHECK_EQ(check("Then $log_2 8 = 4$.\n", {}, "log_2 8 = 4").o.verdict,
           std::string("wrong_answer"));
  CHECK_EQ(check("Then $lg 1000 = 2$.\n", {}, "lg 1000 = 2").o.verdict,
           std::string("wrong_answer"));
  // An angle that is also a number is not a free angle: no counterexample
  // is claimed for it, the step goes to review.
  r = check("Then $sin x = x$.\n", {}, "sin x = x");
  CHECK(r.o.review);
  // True identities stay verified.
  CHECK_EQ(
      check("Then $sin 2x = 2 sin x cos x$.\n", {}, "sin 2x = 2 sin x cos x")
          .o.verdict,
      std::string("halmos"));
}

// Closed forms of sums and products, checked by telescoping (4k).
void test_sums() {
  struct Case {
    const char* claim;
  };

  const char* known[] = {
      "sum_(i=1)^n i^2 = n(n+1)(2n+1)/6",
      "sum_(i=1)^n i^3 = (n(n+1)/2)^2",
      "sum_(i=0)^(n-1) 2^i = 2^n - 1",
      "sum_(i=1)^n 1/(i(i+1)) = 1 - 1/(n+1)",
      "prod_(i=1)^n (1 + 1/i) = n + 1",
      "1 + 3 + ... + (2n - 1) = n^2",
  };
  for (const char* k : known) {
    ProofSpec s = make_spec({"n >= 1"}, "n >= 0", true);
    Run r = spec_run(std::string("Then $") + k + "$.\n", s);
    if (!r.has("\"tactic\":\"telescoping\"")) {
      fprintf(stderr, "closed form not verified: %s\n", k);
      CHECK(false);
    }
  }
  // A false closed form is wrong, with a counterexample.
  ProofSpec s = make_spec({"n >= 1"}, "n >= 0", true);
  CHECK_EQ(spec_run("Then $sum_(i=1)^n i^2 = n^3/3$.\n", s).o.verdict,
           std::string("wrong_answer"));
  // The goal itself, stated as a known formula, is not a proof.
  Run g = spec_run("Then $1 + 2 + ... + n = n(n+1)/2$.\n",
                   make_spec({"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2", true));
  CHECK(g.o.review);
  // Known closed forms combine by rewriting: Nicomachus' theorem.
  Run nic = spec_run(
      "We know $1 + 2 + ... + n = n(n+1)/2$.\n"
      "Also $1^3 + 2^3 + ... + n^3 = (n(n+1)/2)^2$.\n"
      "Hence $1^3 + 2^3 + ... + n^3 = (1 + 2 + ... + n)^2$.\n",
      make_spec({"n >= 1"}, "1^3 + 2^3 + ... + n^3 = (1 + 2 + ... + n)^2",
                true));
  CHECK_EQ(nic.o.verdict, std::string("halmos"));
  CHECK(nic.has("\"tactic\":\"rewrite\",\"from\":[1,2]"));
}

// Existence claims: the proof names witnesses of the right kind and states
// the property.
void test_existence() {
  const char* goal = "exists a, b in ZZ: a^2 + b^2 = 5";
  Run r = check("Take $a = 1$ and $b = 2$.\nThen $a^2 + b^2 = 5$.\n", {}, goal);
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"goal\":{\"reached\":true,\"witnesses\":\"a = 1, b = 2\"}"));
  // Wrong witnesses: the property is wrong for them.
  r = check("Take $a = 1$ and $b = 3$.\nThen $a^2 + b^2 = 5$.\n", {}, goal);
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  // A witness of the wrong kind does not reach the goal.
  r = check("Take $a = 1/2$ and $b = 2$.\nThen $a^2 + b^2 = 17/4$.\n", {},
            "exists a, b in ZZ: a^2 + b^2 = 17/4");
  CHECK_EQ(r.o.verdict, std::string("unproven_goal"));
  CHECK(r.has("a = 1/2 is not shown to be in ZZ"));
  // The witnesses must be named: the property alone is not a proof.
  r = check("Then $a^2 + b^2 = 5$.\n", {}, goal);
  CHECK(r.o.verdict != "halmos");
  // Positive integers, and a witness given by the problem's own variable.
  r = spec_run("Take $m = n + 1$.\nThen $m > n$.\n",
               make_spec({"n >= 0"}, "exists m in NN*: m > n", true));
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  // With n real, n + 1 is not known to be a positive integer.
  r = check("Take $m = n + 1$.\nThen $m > n$.\n", {"n >= 0"},
            "exists m in NN*: m > n");
  CHECK(r.has("m = n + 1 is not shown to be in NN*"));
  CHECK_EQ(
      check("Take $x = sqrt(2)$.\nThen $x^2 = 2$.\n", {}, "exists x: x^2 = 2")
          .o.verdict,
      std::string("halmos"));
  // Malformed existence goals are setup errors.
  CHECK_EQ(check("Then $1 = 1$.\n", {}, "exists a b: a = b").o.verdict,
           std::string("judge_error"));

  // Read from the statement.
  JudgeIn in;
  in.kind = SUB_PROOF;
  in.statement =
      "Prove that there exist integers $a, b$ such that $a^2 + b^2 = 5$.";
  in.payload = "Take $a = 1$ and $b = 2$.\nThen $a^2 + b^2 = 5$.\n";
  JudgeOut o = judge_run(in);
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK(o.details.find("\"goal\":\"exists a, b in ZZ: a^2 + b^2 = 5\"") !=
        std::string::npos);
}

// The built-in grading rules (rules.h), one by one.
void test_rules() {
  // The catalog: unique ids, every deduction capped, valid JSON.
  std::set<std::string> ids;
  for (const Rule& r : rules_all()) {
    CHECK(ids.insert(r.id).second);
    CHECK(r.action != RA_DEDUCT || (r.points > 0 && r.cap >= r.points));
  }
  CHECK(rules_json().find("\"id\":\"lemma_gap\"") != std::string::npos);
  CHECK_EQ(rule("slip").points, 1);

  // A step is a gap only when the judge proves its statement true. A false
  // one is wrong, and what rests on it fails with it, including a
  // conclusion drawn from it that another route could have reached.
  {
    ProofSpec s = make_spec({"3 | n^2"}, "3 | n", true);
    Run f = spec_run(
        "Since $3 | n^2$, we get $9 | n$.\n"
        "So $9 | n + 9$.\n"
        "Hence $3 | n$.\n",
        s);
    CHECK(f.has("\"math\":\"9 | n\",\"status\":\"wrong\""));
    CHECK(f.has("\"witness\":{\"n\":\"3\"}"));
    CHECK(f.has("\"math\":\"9 | n + 9\",\"status\":\"invalid\""));
    CHECK(f.has("\"math\":\"3 | n\",\"status\":\"invalid\""));
    CHECK(f.has("\"goal\":{\"reached\":false}"));
    CHECK_EQ(f.o.verdict, std::string("wrong_answer"));
    Run t = spec_run(
        "Since $3 | n^2$, we get $3 | n$.\n"
        "So $3 | n + 3$.\n"
        "Hence $3 | n$.\n",
        s);
    CHECK(t.has("\"math\":\"3 | n\",\"status\":\"gap\""));
    CHECK(t.has("\"math\":\"3 | n + 3\",\"status\":\"ok\""));
    CHECK_EQ(t.o.score, 5);
  }

  // Slips: 1 point each, at most 2 in all.
  const char* slips =
      "Fie $x$ cu $x^2 - 5x + 6 = 0$.\n"
      "Atunci $x^2 = 5x + 7$.\n"
      "Atunci $x^2 = 5x + 8$.\n"
      "Atunci $x^2 = 5x + 9$.\n"
      "Atunci $(x - 2)(x - 3) = 0$, deci $x = 2$ sau $x = 3$.\n";
  Run r = check(slips, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3");
  CHECK_EQ(r.o.score, 5);
  CHECK(r.has("\"line\":3,\"kind\":\"slip\""));
  CHECK(!r.has("\"line\":4,\"kind\":\"slip\""));

  // Without loss of generality: allowed when the problem is symmetric.
  const char* wlog =
      "Without loss of generality, $a >= b$.\n"
      "Then $a^2 + b^2 - 2ab = (a - b)^2 >= 0$, so $a^2 + b^2 >= 2ab$.\n";
  r = check(wlog, {}, "a^2 + b^2 >= 2ab");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("without loss of generality: the problem is symmetric in a, b"));
  r = check(wlog, {"a >= 0"}, "a^2 + b^2 >= 2ab");
  CHECK(r.o.review);
  CHECK(r.has("assumes something the problem does not give"));

  // Circular: assuming the goal. Assuming something that follows anyway is
  // fine; assuming the goal itself, the steps that need it do not count.
  r = check(
      "Assume $a^2 + b^2 >= 2ab$.\n"
      "Then $a^2 + b^2 - 2ab = (a - b)^2 >= 0$, so $a^2 + b^2 >= 2ab$.\n",
      {}, "a^2 + b^2 >= 2ab");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  r = check(
      "Assume $a^3 + b^3 + c^3 >= 3abc$.\n"
      "So $a^3 + b^3 + c^3 + 3 >= 3abc + 3$.\n"
      "Hence $a^3 + b^3 + c^3 >= 3abc$.\n",
      {"a >= 0", "b >= 0", "c >= 0"}, "a^3 + b^3 + c^3 >= 3abc");
  CHECK(r.has("\"status\":\"circular\""));
  CHECK(r.has("\"status\":\"invalid\",\"needs\":1"));
  CHECK(r.o.verdict != "halmos");

  // Induction without a base case: the base case is true, one point off.
  r = check(
      "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some "
      "$k >= 1$.\n"
      "Then $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.\n"
      "By induction, $1 + 2 + ... + n = n(n+1)/2$ for all $n >= 1$.\n",
      {"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2");
  CHECK_EQ(r.o.score, 0);  // real domain: k is not an integer here
  {
    ProofSpec s = make_spec({"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2", true);
    Run ind = spec_run(
        "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some "
        "$k >= 1$.\n"
        "Then $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.\n"
        "By induction, $1 + 2 + ... + n = n(n+1)/2$ for all $n >= 1$.\n",
        s);
    CHECK_EQ(ind.o.score, 6);
    CHECK(ind.has("\"kind\":\"missing_base_case\""));
    CHECK(ind.has("the base case n = 1 is true but the proof never checks it"));
  }

  // A large inequality step with no reason: one point off; named, none;
  // the goal itself in one step is not a proof.
  const char* ineq =
      "Then $a^3 + b^3 + c^3 >= 3abc$.\n"
      "So $a^3 + b^3 + c^3 + a + b + c >= 3abc$.\n";
  std::vector<std::string> pos = {"a >= 0", "b >= 0", "c >= 0"};
  r = check(ineq, pos, "a^3 + b^3 + c^3 + a + b + c >= 3abc");
  CHECK_EQ(r.o.score, 6);
  CHECK(r.has("\"kind\":\"unexplained_inequality\""));
  std::string named = ineq;
  named.replace(0, 4, "By AM-GM,");
  r = check(named, pos, "a^3 + b^3 + c^3 + a + b + c >= 3abc");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  r = check("Then $a^3 + b^3 + c^3 >= 3abc$.\n", pos,
            "a^3 + b^3 + c^3 >= 3abc");
  CHECK(r.o.review);
}

void test_cascade() {
  // A wrong step taints what needs it; the rest keeps its credit.
  const char* slip =
      "Fie $x$ cu $x^2 - 5x + 6 = 0$.\n"
      "Atunci $(x - 2)(x - 3) = 0$.\n"
      "Atunci $x^2 = 5x + 7$.\n"
      "Deci $x^3 = 5x^2 + 7x$.\n"
      "Cazul 1: $x - 2 = 0$, deci $x = 2$.\n"
      "Cazul 2: $x - 3 = 0$, deci $x = 3$.\n"
      "În ambele cazuri $x = 2$ sau $x = 3$.\n";
  Run r = check(slip, {"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3");
  CHECK(
      r.has("\"line\":3,\"col\":9,\"math\":\"x^2 = 5x + 7\",\"status\":"
            "\"wrong\""));
  CHECK(
      r.has("\"math\":\"x^3 = 5x^2 + 7x\",\"status\":\"invalid\",\"needs\":3"));
  CHECK(r.has("\"math\":\"x = 3\",\"status\":\"ok\""));
  CHECK_EQ(r.o.score, 6);

  // When the goal needs the wrong step, the proof fails, and a milestone
  // stated only through it earns nothing.
  const char* chain =
      "Atunci $x^2 = 5x - 7$.\n"
      "Deci $x^3 = 5x^2 - 7x = 18x - 35$.\n"
      "Deci $x^3 - 18x + 35 = 0$.\n";
  std::vector<ProofMilestone> m = {{1, "x^3 = 5x^2 - 7x", 2},
                                   {2, "x^2 = 5x - 7", 2}};
  r = check(chain, {"x^2 - 5x + 6 = 0"}, "x^3 = 19x - 30", m);
  CHECK_EQ(r.o.verdict, std::string("wrong_answer"));
  CHECK_EQ(r.o.score, 0);
  CHECK(r.has("\"status\":\"invalid\",\"needs\":1"));
  CHECK(!r.has("\"status\":\"unchecked\""));
  CHECK(r.has("\"milestones\":[]"));

  // A contradiction reached through a wrong step proves nothing.
  const char* contra =
      "Suppose, for contradiction, that $x != 2$.\n"
      "Then $x = 3$.\n"
      "So $x^2 = 10$, a contradiction.\n"
      "Hence $x = 2$.\n";
  r = check(contra, {"x^2 - 5x + 6 = 0"}, "x = 2");
  CHECK(r.o.review || r.o.verdict != "halmos");
  CHECK(!r.has("\"tactic\":\"contradiction\",\"from\""));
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
  // (x^3 = 19x - 30 would follow from the hypothesis times x + 5; x^4 needs
  // a multiplier of degree two, so only the cases could give it.)
  Run half = check(
      "Case 1: $x = 2$. Then $x^4 = 16 = 65x - 114$.\n"
      "In all cases $x^4 = 65x - 114$.\n",
      {"x^2 - 5x + 6 = 0"}, "x^4 = 65x - 114");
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

  // A != B is wrong at a point where A = B.
  Run ne = check("Then $x != 1$.\n", {}, "x = x");
  CHECK_EQ(ne.o.verdict, std::string("wrong_answer"));
  CHECK(ne.has("\"witness\":{\"x\":\"1\"}"));
  // A disjunction of inequalities is checked: one alternative, the others
  // negated.
  Run dis = check("Then $x < 1$ or $x > 0$.\n", {}, "x = x");
  CHECK(dis.has("the other alternatives assumed false"));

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
  // (Facts the search cannot evaluate, such as sin x <= 1, do not stop the
  // search for a counterexample.)
  Run later = check("Then $sin(x)^2 < x^2/4$.\nSo $x = 3$.\n", {"x^2 = 4"},
                    "x = 2 or x = -2");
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
  CHECK_EQ(check("$x = 1$\n", {}, "x + 1").o.verdict,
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
  // A step the engine cannot check (sin x as an angle and a number at
  // once) blocks the verdict until a reviewer accepts its line; then the
  // rest is judged as usual.
  ProofCheckIn in;
  in.text = "Then $sin(x)^2 <= x^2$.\nDeci $x = 2$ sau $x = 3$.\n";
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
  in.text = "Then $x < 1$ or $x > 0$.\nDeci $x = 4$.\n";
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
  // A modulus that is not a number is decided by algebra (4n).
  Run sym = nt("Then $n ≡ n + m (mod m)$.\n", {}, "n equiv m (mod 2)");
  CHECK(sym.has("\"tactic\":\"modulo\""));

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
  CHECK(ratfun_of(e, v, {}, f));  // x^n is an atom
  CHECK_EQ(poly_text(f.num, v), std::string("(x)^(n)"));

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

  // Disjunctions of inequalities: one alternative, the others negated.
  Run dis = ord("Then $x > 0$ or $x <= 0$.\n", {}, "x^2 >= 0");
  CHECK(dis.has("the other alternatives assumed false"));
  CHECK_EQ(ord("Since $x^2 >= 1$, $x <= -1$ or $x >= 1$.\n", {"x^2 >= 1"},
               "x^2 >= 1")
               .o.verdict,
           std::string("halmos"));
  CHECK(ord("Since $x^2 >= 1$, $x <= -1$ or $x >= 2$.\n", {"x^2 >= 1"},
            "x^2 >= 1")
            .o.verdict != std::string("halmos"));
  // Dividing by a positive fact: x > 0 and x^2 >= x give x >= 1.
  CHECK_EQ(ord("Since $x > 0$ and $x^2 >= x$, $x >= 1$.\n",
               {"x > 0", "x^2 >= x"}, "x >= 1")
               .o.verdict,
           std::string("halmos"));
  CHECK(ord("Since $x > 0$ and $x^2 >= x$, $x >= 1$.\n", {"x > 0", "x^2 >= x"},
            "x >= 1")
            .has("multiplying by"));

  // max_terms comes from the proof spec.
  ProofSpec s;
  std::string err;
  CHECK(proof_spec_from_json("{\"goal\":\"x >= 0\",\"max_terms\":7}", s, err));
  CHECK_EQ(s.max_terms, 7);
  CHECK(
      !proof_spec_from_json("{\"goal\":\"x >= 0\",\"max_terms\":-1}", s, err));
}

void test_irrational() {
  // The classic: sqrt(2) is irrational, by contradiction and parity.
  const char* sqrt2 =
      "Suppose, for contradiction, that $sqrt(2)$ is rational.\n"
      "Then $sqrt(2) = p/q$ with $p, q in ZZ$, $q > 0$ and $gcd(p, q) = 1$.\n"
      "Squaring, $2 = p^2/q^2$, so $p^2 = 2q^2$.\n"
      "Hence $2 | p^2$, so $2 | p$, since $2$ is prime.\n"
      "Let $p = 2k$. Then $4k^2 = 2q^2$, so $q^2 = 2k^2$.\n"
      "Hence $2 | q^2$, so $2 | q$.\n"
      "This contradicts $gcd(p, q) = 1$.\n"
      "Therefore $sqrt(2)$ is irrational.\n";
  Run r = spec_run(sqrt2, make_spec({}, "sqrt(2) notin QQ"));
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"tactic\":\"rational\""));
  CHECK(
      r.has("\"math\":\"sqrt(2) notin QQ\",\"status\":\"ok\","
            "\"tactic\":\"contradiction\""));
  CHECK(r.has("assumed for contradiction"));
  CHECK(r.has("\"goal\":{\"reached\":true}"));

  // The same in Romanian, with the fraction in lowest terms in prose.
  const char* ro =
      "Presupunem prin absurd că $sqrt(2)$ este rațional.\n"
      "Atunci $sqrt(2) = p/q$, cu $p, q$ numere întregi prime între ele.\n"
      "Rezultă $p^2 = 2 q^2$, deci $2 | p$, deoarece $2$ este prim.\n"
      "Fie $p = 2k$. Atunci $q^2 = 2k^2$, deci $2 | q$, contradicție.\n"
      "Deci $sqrt(2)$ este irațional.\n";
  Run ro_run = spec_run(ro, make_spec({}, "sqrt(2) notin QQ"));
  CHECK_EQ(ro_run.o.verdict, std::string("halmos"));

  // The goal itself is not taken as known: that is circular.
  Run lazy = spec_run("Then $sqrt(2)$ is irrational.\n",
                      make_spec({}, "sqrt(2) notin QQ"));
  CHECK_EQ(lazy.o.verdict, std::string("unproven_goal"));
  CHECK(lazy.has("\"status\":\"circular\""));

  // A block whose facts do not conflict proves nothing yet.
  const char* weak =
      "Suppose, for contradiction, that $sqrt(2)$ is rational.\n"
      "Then $sqrt(2) = p/q$ with $p, q in ZZ$ and $q > 0$.\n"
      "So $p^2 = 2q^2$, a contradiction.\n"
      "Therefore $sqrt(2)$ is irrational.\n";
  Run w = spec_run(weak, make_spec({}, "sqrt(2) notin QQ"));
  CHECK(w.o.review);
  CHECK(w.has("the contradiction is not shown"));

  // sqrt(2) + sqrt(3), from the irrationality of sqrt(6), which is known.
  const char* sum23 =
      "Suppose, for contradiction, that $sqrt(2) + sqrt(3)$ is rational.\n"
      "Let $r = sqrt(2) + sqrt(3)$.\n"
      "Then $r^2 = 5 + 2 sqrt(6)$, so $sqrt(6) = (r^2 - 5)/2$.\n"
      "Since $r$ is rational, $(r^2 - 5)/2$ is rational, so $sqrt(6)$ is "
      "rational.\n"
      "But $sqrt(6)$ is irrational, a contradiction.\n"
      "Hence $sqrt(2) + sqrt(3)$ is irrational.\n";
  Run s = spec_run(sum23, make_spec({}, "sqrt(2) + sqrt(3) notin QQ"));
  CHECK_EQ(s.o.verdict, std::string("halmos"));
  CHECK(s.has("\"tactic\":\"known\""));
  CHECK(s.has("\"tactic\":\"closure\""));

  // Roots behave: sqrt(8) = 2 sqrt(2), and a false root identity is wrong:
  // no rational point refutes it, but 2 sqrt(2) < 3 sqrt(2) does.
  Run eight = spec_run("Then $sqrt(8) = 2 sqrt(2)$.\n",
                       make_spec({}, "sqrt(8) = 2 sqrt(2)"));
  CHECK_EQ(eight.o.verdict, std::string("halmos"));
  Run bad = spec_run("Then $sqrt(8) = 3 sqrt(2)$.\n",
                     make_spec({}, "sqrt(8) = 2 sqrt(2)"));
  CHECK_EQ(bad.o.verdict, std::string("wrong_answer"));
  // sqrt(x^2) is not x: the sign of the root is sampled.
  Run sq = spec_run("Then $sqrt(x^2) = x$.\n", make_spec({}, "x = x"));
  CHECK(!sq.has("\"status\":\"ok\""));
}

void test_not_equal() {
  // != by a strict inequality, by residues, and by contradiction.
  Run pos = spec_run("Then $x^2 + 1 > 0$, so $x^2 + 1 != 0$.\n",
                     make_spec({}, "x^2 + 1 != 0"));
  CHECK_EQ(pos.o.verdict, std::string("halmos"));
  Run res = spec_run("Then $x^2 != 4 y + 3$.\n",
                     make_spec({}, "x^2 != 4y + 3", true));
  CHECK_EQ(res.o.verdict, std::string("halmos"));
  CHECK(res.has("\"tactic\":\"residues\",\"mod\":4"));
  const char* contra =
      "Suppose, for contradiction, that $x^2 + 1 = 0$.\n"
      "Then $x^2 = -1$, which is impossible since $x^2 >= 0$.\n";
  Run c = spec_run(contra, make_spec({}, "x^2 + 1 != 0"));
  CHECK_EQ(c.o.verdict, std::string("halmos"));
  // "Assume the contrary" assumes the negation of the goal.
  const char* contrary =
      "Assume the contrary.\n"
      "Then $x^2 = -1 < 0 <= x^2$, a contradiction.\n";
  Run cc = spec_run(contrary, make_spec({}, "x^2 + 1 != 0"));
  CHECK_EQ(cc.o.verdict, std::string("halmos"));
}

void test_induction() {
  // Gauss's sum, with an ellipsis.
  const char* gauss =
      "We prove the statement by induction on $n$.\n"
      "Base case: $n = 1$: $1 = 1 dot 2 / 2$.\n"
      "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some "
      "$k >= 1$.\n"
      "Then $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.\n"
      "By induction, $1 + 2 + ... + n = n(n+1)/2$ for all $n >= 1$.\n";
  ProofSpec gs = make_spec({"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2", true);
  Run g = spec_run(gauss, gs);
  CHECK_EQ(g.o.verdict, std::string("halmos"));
  CHECK(g.has("\"tactic\":\"induction\""));
  CHECK(g.has("base case n = 1; step from k to k + 1"));
  CHECK(g.has("induction hypothesis"));

  // The step must reach P(k + 1) in a line of its own.
  const char* short_step =
      "Base case: $n = 1$: $1 = 1$.\n"
      "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$.\n";
  Run sh = spec_run(short_step, gs);
  CHECK(sh.o.review);
  CHECK(sh.has("the inductive step does not reach the statement"));

  // A base case that does not hold is not verified.
  Run wb = spec_run(
      "Base case: $n = 1$.\n"
      "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2 + 1$.\n"
      "Then $1 + 2 + ... + (k+1) = (k+1)(k+2)/2 + 1$.\n",
      make_spec({"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2 + 1", true));
  CHECK(wb.o.review);
  CHECK(wb.has("the base case n = 1 is not verified"));

  // Sum notation and odd numbers.
  const char* odd =
      "Induction on $n$.\n"
      "Base case: $n = 1$.\n"
      "Inductive step: suppose $sum_(i=1)^k (2i - 1) = k^2$.\n"
      "Then $sum_(i=1)^(k+1) (2i - 1) = k^2 + 2k + 1 = (k+1)^2$.\n";
  Run od =
      spec_run(odd, make_spec({"n >= 1"}, "sum_(i=1)^n (2i-1) = n^2", true));
  CHECK_EQ(od.o.verdict, std::string("halmos"));

  // Divisibility with powers, from n = 0.
  const char* pow4 =
      "We use induction on $n$.\n"
      "Base case: $n = 0$: $4^0 - 1 = 0$.\n"
      "Inductive step: suppose $3 | 4^k - 1$.\n"
      "Then $4^(k+1) - 1 = 4(4^k - 1) + 3$, so $3 | 4^(k+1) - 1$.\n";
  Run p4 = spec_run(pow4, make_spec({"n >= 0"}, "3 | 4^n - 1", true));
  CHECK_EQ(p4.o.verdict, std::string("halmos"));
  // Starting at n = 1 leaves n = 0 out.
  std::string from1 = pow4;
  from1.replace(from1.find("$n = 0$: $4^0 - 1 = 0$"), 22,
                "$n = 1$: $4^1 - 1 = 3$");
  Run f1 = spec_run(from1, make_spec({"n >= 0"}, "3 | 4^n - 1", true));
  CHECK(f1.o.review);
  CHECK(f1.has("does not exclude smaller values"));

  // A recurrence: a_(m+1) = 2 a_m + 1 for all m, a_1 = 1.
  ProofSpec rs = make_spec({"a_1 = 1", "a_(m+1) = 2 a_m + 1", "n >= 1"},
                           "a_n = 2^n - 1", true);
  rs.functions = {"a"};
  rs.forall = {"m"};
  const char* rec =
      "We prove $a_n = 2^n - 1$ by induction on $n$.\n"
      "Base case: $n = 1$: $a_1 = 1 = 2^1 - 1$.\n"
      "Inductive step: assume $a_k = 2^k - 1$.\n"
      "Then $a_(k+1) = 2 a_k + 1 = 2(2^k - 1) + 1 = 2^(k+1) - 1$.\n";
  Run rr = spec_run(rec, rs);
  CHECK_EQ(rr.o.verdict, std::string("halmos"));
  CHECK(rr.has("uses the hypothesis with m = k"));

  // Inequalities by induction: powers with a symbolic exponent are atoms,
  // 2^(k+1) = 2 * 2^k, and 2^k > 0.
  const char* pow2 =
      "We use induction on $n$.\n"
      "Base case: $n = 0$: $2^0 = 1 >= 1$.\n"
      "Inductive step: assume $2^k >= k + 1$ for some $k >= 0$.\n"
      "Then $2^(k+1) = 2 dot 2^k >= 2(k + 1) >= k + 2$.\n";
  Run p2 = spec_run(pow2, make_spec({"n >= 0"}, "2^n >= n + 1", true));
  CHECK_EQ(p2.o.verdict, std::string("halmos"));
  // Bernoulli: (1 + x)^n >= 1 + n x for x >= -1.
  const char* bern =
      "We use induction on $n$.\n"
      "Base case: $n = 0$: $(1 + x)^0 = 1 >= 1$.\n"
      "Inductive step: assume $(1 + x)^k >= 1 + k x$ for some $k >= 0$.\n"
      "Then $(1 + x)^(k+1) = (1 + x)(1 + x)^k >= (1 + x)(1 + k x)$.\n"
      "So $(1 + x)^(k+1) >= 1 + (k + 1)x + k x^2 >= 1 + (k + 1) x$.\n";
  Run bn =
      spec_run(bern, make_spec({"x >= -1", "n in NN"}, "(1 + x)^n >= 1 + n x"));
  CHECK_EQ(bn.o.verdict, std::string("halmos"));
  // A sum bounded by induction: 1 + 1/4 + ... + 1/n^2 <= 2 - 1/n.
  const char* basel =
      "We use induction on $n$.\n"
      "Base case: $n = 1$: $1 <= 2 - 1$.\n"
      "Inductive step: assume $sum_(i=1)^k 1/i^2 <= 2 - 1/k$ for some "
      "$k >= 1$.\n"
      "Then $sum_(i=1)^(k+1) 1/i^2 <= 2 - 1/k + 1/(k+1)^2$.\n"
      "And $2 - 1/k + 1/(k+1)^2 <= 2 - 1/(k+1)$, since "
      "$1/k - 1/(k+1) - 1/(k+1)^2 = 1/(k (k+1)^2) > 0$.\n"
      "So $sum_(i=1)^(k+1) 1/i^2 <= 2 - 1/(k+1)$.\n";
  Run bs = spec_run(
      basel, make_spec({"n >= 1"}, "sum_(i=1)^n 1/i^2 <= 2 - 1/n", true));
  // The peeled step is verified from the hypothesis, and chaining two
  // bounds with different denominators is their sum.
  CHECK(
      bs.has("\"math\":\"sum_(i=1)^(k+1) 1/i^2 <= 2 - 1/k + 1/(k+1)^2\","
             "\"status\":\"ok\""));
  CHECK(bs.has("\"cert\":\"the claim is 1 * (line 4) + 1 * (line 5)\""));
  CHECK_EQ(bs.o.verdict, std::string("halmos"));
  // A combination needs nonnegative weights: "S <= A" and "B <= A" give
  // nothing about S and B.
  Run neg = check(
      "So $s <= a$.\n"
      "So $b <= a$.\n"
      "Hence $s <= b$.\n",
      {"s <= a", "b <= a"}, "s <= b");
  CHECK(!neg.has("\"math\":\"s <= b\",\"status\":\"ok\""));
  // A strict claim needs a strict fact behind it.
  Run strict = check("Hence $s < b$.\n", {"s <= a", "a <= b"}, "s < b");
  CHECK(!strict.has("\"status\":\"ok\""));
  Run st2 =
      check("Hence $s < b$.\n", {"s <= 1/a", "1/a < b", "a > 0"}, "s < b");
  CHECK_EQ(st2.o.verdict, std::string("halmos"));

  // Factorials and binomials peel like sums: Pascal's rule is an identity.
  Run pascal = spec_run(
      "Then $binom(n+1, k) = binom(n, k) + binom(n, k-1)$.\n",
      make_spec({}, "binom(n+1, k) = binom(n, k) + binom(n, k-1)", true));
  CHECK_EQ(pascal.o.verdict, std::string("halmos"));
  Run fact = spec_run("Then $(n+1)! = (n+1) n!$.\n",
                      make_spec({}, "(n+1)! = (n+1) n!", true));
  CHECK_EQ(fact.o.verdict, std::string("halmos"));
}

void test_functional() {
  // Cauchy's equation: f(0) = 0 and f(-x) = -f(x).
  ProofSpec fe = make_spec({"f(x + y) = f(x) + f(y)"}, "f(-x) = -f(x)");
  fe.functions = {"f"};
  fe.forall = {"x", "y"};
  const char* proof =
      "Setting $x = y = 0$ gives $f(0) = 2 f(0)$, so $f(0) = 0$.\n"
      "Then $f(0) = f(x) + f(-x)$, so $f(-x) = -f(x)$.\n";
  Run r = spec_run(proof, fe);
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("substitutes x = 0, y = 0 into the hypothesis"));
  CHECK(r.has("\"tactic\":\"instance\""));
  // A claim that no instance gives goes to review, never wrong.
  Run w = spec_run("Then $f(1) = 1$.\n", fe);
  CHECK(w.o.review);
  // Declared in the proof instead of the problem.
  ProofSpec fe2 = fe;
  fe2.functions.clear();
  Run d = spec_run("Let $f: RR -> RR$.\n" + std::string(proof), fe2);
  CHECK_EQ(d.o.verdict, std::string("halmos"));

  // A condition on the variables must hold for the substitution.
  ProofSpec g = make_spec({"x f(x) = 1"}, "f(1) = 1");
  g.functions = {"f"};
  g.forall = {"x"};
  g.forall_where = {"x != 0"};
  Run ok = spec_run("Setting $x = 1$ gives $f(1) = 1$.\n", g);
  CHECK_EQ(ok.o.verdict, std::string("halmos"));
  Run zero = spec_run("Setting $x = 0$ gives $0 = 1$.\n", g);
  CHECK(zero.o.review);
  CHECK(zero.has("does not meet the conditions"));

  // Spec JSON: functions are single letters.
  ProofSpec s;
  std::string err;
  CHECK(proof_spec_from_json(
      "{\"goal\":\"f(0) = 0\",\"functions\":[\"f\"],\"forall\":[\"x\"],"
      "\"forall_where\":[\"x > 0\"]}",
      s, err));
  CHECK_EQ(s.functions.size(), (size_t)1);
  CHECK_EQ(s.forall_where[0], std::string("x > 0"));
  CHECK(!proof_spec_from_json("{\"goal\":\"x = 0\",\"functions\":[\"fg\"]}", s,
                              err));
}

void test_residue_soundness() {
  // n(n+1)/2 mod 2 depends on n mod 4: this false claim is not verified.
  Run half =
      nt("Then $n(n+1)/2 equiv n (mod 2)$.\n", {}, "n(n+1)/2 equiv n (mod 2)");
  CHECK(half.o.verdict != "halmos");
  CHECK(half.has("\"status\":\"wrong\""));
  // 2^n mod 3 alternates: 2^n equiv n + 1 (mod 3) fails at n = 2.
  Run pw = nt("Then $2^n equiv n + 1 (mod 3)$.\n", {"n >= 0"},
              "2^n equiv n + 1 (mod 3)");
  CHECK(pw.o.verdict != "halmos");
  // Coprimality: gcd(a, b) = 1 and 2 | a leave b odd.
  Run cop = nt("Then $2 !| b$.\n", {"gcd(a, b) = 1", "2 | a"}, "2 !| b");
  CHECK_EQ(cop.o.verdict, std::string("halmos"));
}

}  // namespace

// A proof written the way people write it in Typst: a heading that restates
// the claim, "assume by contradiction", the fraction's conditions on the
// next line, parity in words and a closing square.
const char* kTypstSqrt2 =
    "= Proof: $sqrt(2)$ is irrational\n"
    "\n"
    "Assume by contradiction that $sqrt(2)$ is rational. Then it can be "
    "written as an irreducible fraction:\n"
    "\n"
    "$ sqrt(2) = a / b $ <eq:rational>\n"
    "\n"
    "where $a, b in ZZ$, $b != 0$, and $gcd(a, b) = 1$.\n"
    "\n"
    "Squaring both sides of @eq:rational gives:\n"
    "$ 2 = a^2 / b^2 => a^2 = 2b^2 $\n"
    "\n"
    "This implies $a^2$ is even, so $a$ must also be even.\n"
    "\n"
    "Let $a = 2k$ for some $k in ZZ$. Substituting this into the equation:\n"
    "$ (2k)^2 = 2b^2 => 4k^2 = 2b^2 => b^2 = 2k^2 $\n"
    "\n"
    "This implies $b^2$ is even, so $b$ must also be even.\n"
    "\n"
    "Since both $a$ and $b$ are even, they share a common factor of $2$, "
    "which contradicts our initial assumption that $gcd(a, b) = 1$.\n"
    "\n"
    "Therefore, **$sqrt(2)$ is irrational**. #h(1fr) $square$\n";

// The same proof with the reason for "a^2 even, so a even" given.
std::string cited_sqrt2() {
  std::string t = kTypstSqrt2;
  std::string from = "so $a$ must also be even.";
  t.replace(t.find(from), from.size(),
            "so $a$ must also be even, since $2$ is prime.");
  return t;
}

void test_written_proofs() {
  // Every line reads, but "a^2 is even, so a is even" is Euclid's lemma
  // with no reason given: the rubric takes 2 points, once for a and b.
  Run r = check(kTypstSqrt2, {}, "sqrt(2) notin QQ");
  CHECK_EQ(r.o.verdict, std::string("partial"));
  CHECK_EQ(r.o.score, 5);
  CHECK(r.has("\"math\":\"2 | (a)\",\"status\":\"gap\""));
  // A gap is not an error: the steps built on it stay verified.
  CHECK(r.has("\"math\":\"a = 2k\",\"status\":\"ok\""));
  CHECK(r.has("\"math\":\"b^2 = 2k^2 \",\"status\":\"ok\""));
  CHECK(r.has("\"math\":\"sqrt(2) notin QQ\",\"status\":\"ok\""));
  CHECK(!r.has("\"status\":\"invalid\""));
  CHECK(r.has("A gap, not an error: later steps may use it (-2 points)"));
  CHECK(r.has("A gap, not an error: later steps may use it (already counted)"));
  CHECK(
      r.has("\"deductions\":[{\"line\":12,\"kind\":\"lemma_gap\",\"title\":"
            "\"A known lemma used without its reason\",\"points\":2}]"));
  CHECK(r.has("\"first_issue\":null"));
  CHECK(r.has("concludes 2 | a from a power of a without saying why"));
  CHECK(r.has("concludes 2 | b from a power of b without saying why"));
  CHECK(r.has("the denominator of fraction a/b is not zero"));
  CHECK(!r.has("square"));
  CHECK(!r.has("\"parse\""));

  // On appeal a reviewer may waive the gap: the line counts as verified.
  ProofCheckIn appeal;
  appeal.text = kTypstSqrt2;
  appeal.spec = make_spec({}, "sqrt(2) notin QQ");
  appeal.accepted_lines = {12, 17};
  appeal.seed = 3;
  CHECK_EQ(proof_check(appeal).verdict, std::string("halmos"));

  // Citing it once covers the second use.
  r = check(cited_sqrt2(), {}, "sqrt(2) notin QQ");
  CHECK_EQ(r.o.verdict, std::string("halmos"));
  CHECK(r.has("\"first_issue\":null"));
  CHECK(r.has("\"math\":\"2 | (b)\",\"status\":\"ok\""));

  // So does proving it: "if p were odd, p^2 would be odd".
  r = check(
      "Suppose, for contradiction, that $sqrt(2)$ is rational.\n"
      "Then $sqrt(2) = p/q$ with $p, q in ZZ$, $q > 0$ and $gcd(p, q) = 1$.\n"
      "So $p^2 = 2q^2$.\n"
      "Suppose, for contradiction, that $p$ is odd, $p = 2m + 1$.\n"
      "Then $p^2 = 4m^2 + 4m + 1 = 2(2m^2 + 2m) + 1$, so $p^2$ is odd, "
      "which contradicts $p^2 = 2q^2$.\n"
      "So $p$ is even.\n"
      "Let $p = 2k$. Then $q^2 = 2k^2$, so $q$ is even too.\n"
      "This contradicts $gcd(p, q) = 1$.\n"
      "Therefore $sqrt(2)$ is irrational.\n",
      {}, "sqrt(2) notin QQ");
  CHECK_EQ(r.o.verdict, std::string("halmos"));

  // Forward steps need no reason: a = 2k, so 2 | a; 2 | a, so 2 | a^2.
  r = check("Then $2 | a$, so $2 | a^2$.\n", {"a = 2k", "a in ZZ", "k in ZZ"},
            "2 | a^2");
  CHECK_EQ(r.o.verdict, std::string("halmos"));

  // "We argue by contradiction." on its own line opens the block at the
  // next assumption; "by contradiction" in a conclusion opens nothing.
  r = check(
      "We argue by contradiction.\n"
      "Suppose $sqrt(2) = p/q$ with $p, q in ZZ$, $q > 0$ and "
      "$gcd(p, q) = 1$.\n"
      "Then $p^2 = 2q^2$, so $2 | p^2$, so $2 | p$ by Euclid's lemma.\n"
      "Let $p = 2k$. Then $q^2 = 2k^2$, so $2 | q$.\n"
      "This contradicts $gcd(p, q) = 1$.\n"
      "So, by contradiction, $sqrt(2)$ is irrational.\n",
      {}, "sqrt(2) notin QQ");
  CHECK_EQ(r.o.verdict, std::string("halmos"));

  // Divisibility in words, in the statement and in the proof.
  JudgeIn in;
  in.kind = SUB_PROOF;
  in.statement =
      "Show that $n^3 - n$ is divisible by $6$ for every integer $n$.";
  in.payload =
      "$n^3 - n = (n - 1) n (n + 1)$.\n"
      "So $n^3 - n$ is divisible by $6$.\n";
  JudgeOut o = judge_run(in);
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK(o.details.find("\"math\":\"(6) | (n^3 - n)\",\"status\":\"ok\"") !=
        std::string::npos);
}

std::string inferred(const std::string& statement) {
  ProofSpec s;
  std::string why;
  return proof_spec_infer(statement, s, why) ? proof_spec_json(s)
                                             : "no: " + why;
}

void test_statement_goals() {
  // A prime p is a hypothesis (4n); "primes" in general are not modelled.
  CHECK_EQ(inferred("Let $p$ be a prime and let $a$ be an integer. Prove "
                    "that $a^p - a$ is divisible by $p$."),
           std::string("{\"goal\":\"(p) | (a^p - a)\",\"hypotheses\":[\"p in "
                       "PP\"],\"domain\":\"integer\"}"));
  CHECK_EQ(inferred("Fie $p$ un numar prim si $a$ un numar intreg. Aratati "
                    "ca $p | a^p - a$."),
           std::string("{\"goal\":\"p | a^p - a\",\"hypotheses\":[\"p in "
                       "PP\"],\"domain\":\"integer\"}"));
  CHECK(inferred("Prove that there are infinitely many primes.")
            .rfind("no:", 0) == 0);
  // Logarithms too.
  CHECK_EQ(inferred("Prove that $log_2 8 = 3$."),
           std::string("{\"goal\":\"log_2 8 = 3\",\"hypotheses\":[],"
                       "\"domain\":\"real\"}"));
  // Trigonometry is modelled, so trig statements are read.
  CHECK_EQ(inferred("Prove that $sin 3x = 3 sin x - 4 sin^3 x$."),
           std::string("{\"goal\":\"sin 3x = 3 sin x - 4 sin^3 x\","
                       "\"hypotheses\":[],\"domain\":\"real\"}"));
  CHECK_EQ(inferred("Prove that $sqrt(2)$ is irrational."),
           std::string("{\"goal\":\"(sqrt(2)) notin QQ\",\"hypotheses\":[],"
                       "\"domain\":\"real\"}"));
  CHECK_EQ(inferred("Let $a, b, c$ be positive real numbers such that "
                    "$abc = 1$. Prove that $a + b + c >= 3$."),
           std::string("{\"goal\":\"a + b + c >= 3\",\"hypotheses\":[\"abc = "
                       "1\",\"a > 0\",\"b > 0\",\"c > 0\"],\"domain\":"
                       "\"real\"}"));
  CHECK_EQ(inferred("Fie $a, b, c > 0$ cu $abc = 1$. Arătați că "
                    "$a + b + c >= 3$."),
           std::string("{\"goal\":\"a + b + c >= 3\",\"hypotheses\":[\"a > "
                       "0\",\"b > 0\",\"c > 0\",\"abc = 1\"],\"domain\":"
                       "\"real\"}"));
  CHECK_EQ(inferred("Prove that for every positive integer $n$, "
                    "$1 + 2 + ... + n = n(n+1)/2$."),
           std::string("{\"goal\":\"1 + 2 + ... + n = n(n+1)/2\","
                       "\"hypotheses\":[\"n >= 1\"],\"domain\":\"integer\"}"));
  CHECK_EQ(inferred("Prove that if $x > 0$, then $x + 1/x >= 2$."),
           std::string("{\"goal\":\"x + 1/x >= 2\",\"hypotheses\":[\"x > "
                       "0\"],\"domain\":\"real\"}"));
  CHECK_EQ(inferred("Show that $n^3 - n$ is divisible by $6$ for every "
                    "integer $n$."),
           std::string("{\"goal\":\"(6) | (n^3 - n)\",\"hypotheses\":[],"
                       "\"domain\":\"integer\"}"));
  CHECK_EQ(inferred("Arătați că există numerele naturale $m, n$ astfel încât "
                    "$m^2 - n^2 = 7$."),
           std::string("{\"goal\":\"exists m, n in NN: m^2 - n^2 = 7\","
                       "\"hypotheses\":[],\"domain\":\"real\"}"));
  CHECK_EQ(inferred("Show that there is a positive integer $n$ with "
                    "$n^2 - 1 = 24$."),
           std::string("{\"goal\":\"exists n in NN*: n^2 - 1 = 24\","
                       "\"hypotheses\":[],\"domain\":\"real\"}"));
  // A natural n next to a real x: x stays real, n says it is natural.
  CHECK_EQ(inferred("Let $x >= -1$ and let $n$ be a natural number. Prove "
                    "that $(1 + x)^n >= 1 + n x$."),
           std::string("{\"goal\":\"(1 + x)^n >= 1 + n x\",\"hypotheses\":"
                       "[\"x >= -1\",\"n >= 0\",\"n in NN\"],\"domain\":"
                       "\"real\"}"));

  // Statements that are not one closed claim stay with a person.
  const char* refused[] = {
      "Find all functions $f: RR -> RR$ with $f(x + y) = f(x) + f(y)$.",
      "a) Prove that $x^2 >= 0$. b) Prove that $x^2 + 1 > 0$.",
      "Prove that there are infinitely many primes.",
      "Prove that there exist integers $a, b$ such that $a > 0$ and $b > 0$.",
      "Let $n$ be an integer and $x$ a real number. Prove that "
      "$x^2 + n^2 >= 0$.",
      "Prove that $x > 0$ and $y > 0$.",
      "Prove that $x^2 >= 0$. Hint: $x^2 = x x$.",
      "Compute $1 + 2 + ... + 100$.",
      "Prove that $p^2 - 1$ is divisible by $24$ for every prime $p > 3$.",
      "Prove it.",
      "",
  };
  for (const char* s : refused) {
    if (inferred(s).compare(0, 4, "no: ") != 0) {
      fprintf(stderr, "read a spec from: %s\n", s);
      CHECK(false);
    }
  }

  // The judge reads the statement when no spec is configured, and says so.
  JudgeIn in;
  in.kind = SUB_PROOF;
  std::string cited = cited_sqrt2();
  in.payload = cited;
  in.statement = "Prove that $sqrt(2)$ is irrational.";
  JudgeOut o = judge_run(in);
  CHECK(!o.review);
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK(o.details.find("\"spec_from_statement\":{\"goal\":\"(sqrt(2)) notin "
                       "QQ\"") != std::string::npos);
  in.statement = "Prove that there are infinitely many primes.";
  o = judge_run(in);
  CHECK(o.review);
  CHECK(o.details.find("no automatic proof checking") != std::string::npos);
}

void test_check() {
  test_written_proofs();
  test_cascade();
  test_rules();
  test_variable_roots();
  test_existence();
  test_trig();
  test_logs();
  test_sums();
  test_exact_counterexamples();
  test_complex();
  test_elementary_bounds();
  test_roots();
  test_log_abs();
  test_floor_max();
  test_symbolic_mod();
  test_find_all();
  test_divisors();
  test_monotone();
  test_extremum();
  test_gcd();
  test_binomial();
  test_nt_more();
  test_poly_strong();
  test_geometry();
  test_hints();
  test_reader();
  test_romanian();
  test_minimal();
  test_prime_goals();
  test_no_prime();
  test_vieta();
  test_schur();
  test_nt_notation();
  test_recurrence();
  test_counting();
  test_statement_goals();
  test_irrational();
  test_not_equal();
  test_induction();
  test_functional();
  test_residue_soundness();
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
