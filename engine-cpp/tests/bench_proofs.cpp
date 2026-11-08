// Proof checker benchmark: the heaviest proofs of the test suite, each
// checked several times. Prints the time per check and a fingerprint of
// every report, so an optimization can show that it changed no verdict.
//
//   cmake --build build --target halmos_bench && build/halmos_bench [rounds]

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "proof_check.h"

using namespace hm;

namespace {

struct Case {
  const char* name;
  const char* text;
  ProofSpec spec;
};

ProofSpec spec(std::vector<std::string> hyps, const char* goal,
               bool integers = false, int max_terms = 4) {
  ProofSpec s;
  s.hypotheses = std::move(hyps);
  s.goal = goal;
  s.integers = integers;
  s.max_terms = max_terms;
  return s;
}

ProofSpec functional(std::vector<std::string> hyps, const char* goal,
                     std::vector<std::string> funcs,
                     std::vector<std::string> forall, bool integers = false) {
  ProofSpec s = spec(std::move(hyps), goal, integers);
  s.functions = std::move(funcs);
  s.forall = std::move(forall);
  return s;
}

std::vector<Case> cases() {
  return {
      {"quadratic cases",
       "Fie $x$ cu $x^2 - 5x + 6 = 0$.\n"
       "Atunci $(x - 2)(x - 3) = 0$.\n"
       "Cazul 1: $x - 2 = 0$, deci $x = 2$.\n"
       "Cazul 2: $x - 3 = 0$, deci $x = 3$.\n"
       "In ambele cazuri $x = 2$ sau $x = 3$.\n",
       spec({"x^2 - 5x + 6 = 0"}, "x = 2 or x = 3")},
      {"sqrt(2) irrational",
       "Suppose, for contradiction, that $sqrt(2)$ is rational.\n"
       "Then $sqrt(2) = p/q$ with $p, q in ZZ$, $q > 0$ and $gcd(p, q) = 1$.\n"
       "Squaring, $2 = p^2/q^2$, so $p^2 = 2q^2$.\n"
       "Hence $2 | p^2$, so $2 | p$, since $2$ is prime.\n"
       "Let $p = 2k$. Then $4k^2 = 2q^2$, so $q^2 = 2k^2$.\n"
       "Hence $2 | q^2$, so $2 | q$.\n"
       "This contradicts $gcd(p, q) = 1$.\n"
       "Therefore $sqrt(2)$ is irrational.\n",
       spec({}, "sqrt(2) notin QQ")},
      {"sqrt(2) + sqrt(3)",
       "Suppose, for contradiction, that $sqrt(2) + sqrt(3)$ is rational.\n"
       "Let $r = sqrt(2) + sqrt(3)$.\n"
       "Then $r^2 = 5 + 2 sqrt(6)$, so $sqrt(6) = (r^2 - 5)/2$.\n"
       "Since $r$ is rational, $(r^2 - 5)/2$ is rational, so $sqrt(6)$ is "
       "rational.\n"
       "But $sqrt(6)$ is irrational, a contradiction.\n"
       "Hence $sqrt(2) + sqrt(3)$ is irrational.\n",
       spec({}, "sqrt(2) + sqrt(3) notin QQ")},
      {"Gauss induction",
       "We prove the statement by induction on $n$.\n"
       "Base case: $n = 1$: $1 = 1 dot 2 / 2$.\n"
       "Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some "
       "$k >= 1$.\n"
       "Then $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.\n"
       "By induction, $1 + 2 + ... + n = n(n+1)/2$ for all $n >= 1$.\n",
       spec({"n >= 1"}, "1 + 2 + ... + n = n(n+1)/2", true)},
      {"Bernoulli induction",
       "We use induction on $n$.\n"
       "Base case: $n = 0$: $(1 + x)^0 = 1 >= 1$.\n"
       "Inductive step: assume $(1 + x)^k >= 1 + k x$ for some $k >= 0$.\n"
       "Then $(1 + x)^(k+1) = (1 + x)(1 + x)^k >= (1 + x)(1 + k x)$.\n"
       "So $(1 + x)^(k+1) >= 1 + (k + 1)x + k x^2 >= 1 + (k + 1) x$.\n",
       spec({"x >= -1", "n in NN"}, "(1 + x)^n >= 1 + n x")},
      {"recurrence induction",
       "We prove $a_n = 2^n - 1$ by induction on $n$.\n"
       "Base case: $n = 1$: $a_1 = 1 = 2^1 - 1$.\n"
       "Inductive step: assume $a_k = 2^k - 1$.\n"
       "Then $a_(k+1) = 2 a_k + 1 = 2(2^k - 1) + 1 = 2^(k+1) - 1$.\n",
       functional({"a_1 = 1", "a_(m+1) = 2 a_m + 1", "n >= 1"}, "a_n = 2^n - 1",
                  {"a"}, {"m"}, true)},
      {"Cauchy functional equation",
       "Setting $x = y = 0$ gives $f(0) = 2 f(0)$, so $f(0) = 0$.\n"
       "Then $f(0) = f(x) + f(-x)$, so $f(-x) = -f(x)$.\n",
       functional({"f(x + y) = f(x) + f(y)"}, "f(-x) = -f(x)", {"f"},
                  {"x", "y"})},
      {"functional, review", "Then $f(1) = 1$.\n",
       functional({"f(x + y) = f(x) + f(y)"}, "f(-x) = -f(x)", {"f"},
                  {"x", "y"})},
      {"Pascal's rule", "Then $binom(n+1, k) = binom(n, k) + binom(n, k-1)$.\n",
       spec({}, "binom(n+1, k) = binom(n, k) + binom(n, k-1)", true)},
      {"Cauchy-Schwarz, 3 terms",
       "Then $(a^2+b^2+c^2)(x^2+y^2+z^2) >= (ax+by+cz)^2$.\n",
       spec({}, "(a^2+b^2+c^2)(x^2+y^2+z^2) >= (ax+by+cz)^2")},
      {"AM-GM, 3 terms", "By AM-GM, $a^3 + b^3 + c^3 >= 3abc$.\n",
       spec({"a >= 0", "b >= 0", "c >= 0"}, "a^3 + b^3 + c^3 >= 3abc")},
      {"AM-GM with roots", "By AM-GM, $a + b + c >= 3 root(3, a b c) = 3$.\n",
       spec({"a > 0", "b > 0", "c > 0", "a b c = 1"}, "a + b + c >= 3")},
      {"x^4 - 4x + 3", "Then $x^4 - 4x + 3 >= 0$.\n",
       spec({}, "x^4 - 4x + 3 >= 0")},
      {"wrong inequality", "Then $a^2 >= a$.\n", spec({}, "a^2 >= a")},
      {"residues mod 6", "$n^3 - n = (n - 1) n (n + 1)$.\nSo $6 | n^3 - n$.\n",
       spec({}, "6 | n^3 - n", true)},
      {"power residues",
       "We use induction on $n$.\n"
       "Base case: $n = 0$: $4^0 - 1 = 0$.\n"
       "Inductive step: suppose $3 | 4^k - 1$.\n"
       "Then $4^(k+1) - 1 = 4(4^k - 1) + 3$, so $3 | 4^(k+1) - 1$.\n",
       spec({"n >= 0"}, "3 | 4^n - 1", true)},
      {"sum bound induction",
       "We use induction on $n$.\n"
       "Base case: $n = 1$: $1 <= 2 - 1$.\n"
       "Inductive step: assume $sum_(i=1)^k 1/i^2 <= 2 - 1/k$ for some "
       "$k >= 1$.\n"
       "Then $sum_(i=1)^(k+1) 1/i^2 <= 2 - 1/k + 1/(k+1)^2$.\n"
       "And $2 - 1/k + 1/(k+1)^2 <= 2 - 1/(k+1)$, since "
       "$1/k - 1/(k+1) - 1/(k+1)^2 = 1/(k (k+1)^2) > 0$.\n"
       "So $sum_(i=1)^(k+1) 1/i^2 <= 2 - 1/(k+1)$.\n",
       spec({"n >= 1"}, "sum_(i=1)^n 1/i^2 <= 2 - 1/n", true)},
  };
}

// FNV-1a of the report without its evaluation count (a cost, not a
// verdict): equal fingerprints, equal reports.
uint64_t fingerprint(const std::string& report) {
  std::string s = report;
  size_t at = s.find("\"evaluations\":");
  if (at != std::string::npos) {
    size_t end = s.find_first_of(",}", at);
    s.erase(at, end - at);
  }
  uint64_t h = 1469598103934665603ULL;
  for (char c : s) {
    h ^= (unsigned char)c;
    h *= 1099511628211ULL;
  }
  return h;
}

}  // namespace

int main(int argc, char** argv) {
  int rounds = argc > 1 ? std::atoi(argv[1]) : 5;
  double total = 0;
  uint64_t all = 1469598103934665603ULL;
  for (const Case& c : cases()) {
    ProofCheckIn in;
    in.text = c.text;
    in.spec = c.spec;
    in.seed = 7;
    ProofCheckOut o;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; i++) {
      o = proof_check(in);
    }
    double us = std::chrono::duration<double, std::micro>(
                    std::chrono::steady_clock::now() - t0)
                    .count() /
                rounds;
    total += us;
    uint64_t fp = fingerprint(o.report);
    all = (all ^ fp) * 1099511628211ULL;
    std::printf("%-28s %10.0f us  %-14s %016llx\n", c.name, us,
                o.review ? "review" : o.verdict.c_str(),
                (unsigned long long)fp);
  }
  std::printf("%-28s %10.0f us  %-14s %016llx\n", "total", total, "",
              (unsigned long long)all);
  return 0;
}
