#include "check.h"
#include "equiv.h"
#include "expr.h"
#include "field.h"

using namespace hm;

static std::string sx(const char* s) {
  Expr e;
  ExprErr err;
  if (!expr_parse(s, e, err)) {
    return "ERR@" + std::to_string(err.pos) + ":" + err.msg;
  }
  return expr_sexpr(e);
}

static int err_pos(const char* s) {
  Expr e;
  ExprErr err;
  return expr_parse(s, e, err) ? -1 : err.pos;
}

static uint64_t val(const char* s, std::vector<VarVal> v = {}) {
  Expr e;
  ExprErr err;
  if (!expr_parse(s, e, err)) {
    return (uint64_t)-1;
  }
  uint64_t out;
  bool deg;
  std::string msg;
  if (!expr_eval(e, v, out, deg, msg) || deg) {
    return (uint64_t)-2;
  }
  return out;
}

static int eq(const char* m, const char* c, std::vector<std::string> vars,
              std::vector<Binding> params = {}) {
  Expr a, b;
  ExprErr err;
  if (!expr_parse(m, a, err) || !expr_parse(c, b, err)) {
    return -1;
  }
  return equiv_check(a, b, vars, params, 12345, 24, 0).status;
}

static void test_beyond_algebra() {
  // Functions, roots and sums.
  CHECK_EQ(sx("sqrt(2) + sqrt x"), std::string("(+ (sqrt 2) (sqrt x))"));
  CHECK_EQ(sx("root(3, 2)"), std::string("(root 3 2)"));
  CHECK_EQ(sx("gcd(a, b)"), std::string("(gcd a b)"));
  CHECK_EQ(sx("sum_(i=1)^n i^2"), std::string("(sum i 1 n (^ i 2))"));
  CHECK_EQ(sx("n!"), std::string("(prod #f 1 n #f)"));
  // Ellipses: the summand is inferred from the terms.
  CHECK_EQ(sx("1 + 2 + ... + n"), std::string("(sum #k 1 n #k)"));
  CHECK_EQ(sx("1 + 3 + ... + (2n - 1)"),
           std::string("(sum #k 1 n (- (* 2 #k) 1))"));
  CHECK_EQ(sx("1 + 2 + ... + n^2"), std::string("(sum #k 1 (^ n 2) #k)"));
  CHECK_EQ(sx("x + x^2 + dots + x^n"), std::string("(sum #k 1 n (^ x #k))"));
  CHECK_EQ(sx("1 * 2 * ... * n"), std::string("(prod #k 1 n #k)"));
  CHECK_EQ(sx("1 + 2 + ... + k + (k+1)"),
           std::string("(+ (sum #k 1 k #k) (+ k 1))"));
  CHECK(sx("1 + 5 + ... + n").find("cannot tell the pattern") !=
        std::string::npos);
  // Values: sums with known bounds are computed, roots are roots.
  CHECK_EQ(val("1 + 2 + ... + 10"), (uint64_t)55);
  CHECK_EQ(val("5!"), (uint64_t)120);
  CHECK_EQ(val("binom(5, 2)"), (uint64_t)10);
  CHECK_EQ(val("sqrt(4)"), (uint64_t)2);
  CHECK_EQ(val("sqrt(2)^2"), (uint64_t)2);
  CHECK_EQ(val("root(3, 8)"), (uint64_t)2);
  CHECK_EQ(val("4^(1/2)"), (uint64_t)2);
  Expr e;
  ExprErr pe;
  CHECK(expr_parse("sum_(i=1)^n i", e, pe));
  CHECK_EQ(expr_vars(e).size(), (size_t)1);  // i is bound
  Rat r;
  CHECK(expr_parse("sqrt(9/4) + gcd(12, 18) + abs(-3)", e, pe));
  CHECK_EQ(expr_rat(e, {}, r), 1);
  CHECK_EQ(rat_text(r), std::string("21/2"));
  CHECK(expr_parse("sqrt(2)", e, pe));
  CHECK_EQ(expr_rat(e, {}, r), -1);  // not rational
  // Declared functions and sequences.
  ParseOpts o;
  o.funcs = {"f", "a"};
  CHECK(expr_parse("f(x + y) + a_(n+1) + a_n", e, pe, &o));
  CHECK_EQ(expr_sexpr(e), std::string("(+ (f (+ x y)) (a (+ n 1)) (a n))"));
  CHECK(expr_parse("f(x)", e, pe));
  CHECK_EQ(expr_sexpr(e), std::string("(* f x)"));  // not declared
}

void test_expr() {
  test_beyond_algebra();
  CHECK_EQ(sx("2n+1"), std::string("(+ (* 2 n) 1)"));
  CHECK_EQ(sx("a-b+c"), std::string("(+ (- a b) c)"));
  CHECK_EQ(sx("a+b+c+d"), std::string("(+ a b c d)"));
  CHECK_EQ(sx("(a+b)+c"), std::string("(+ (+ a b) c)"));
  CHECK_EQ(sx("-x^2"), std::string("(neg (^ x 2))"));
  CHECK_EQ(sx("2^3^2"), std::string("(^ 2 (^ 3 2))"));
  CHECK_EQ(sx("2**-1"), std::string("(^ 2 (neg 1))"));
  CHECK_EQ(sx("(n+1)(n+2)"), std::string("(* (+ n 1) (+ n 2))"));
  CHECK_EQ(sx("ab"), std::string("(* a b)"));
  CHECK_EQ(sx("x2 + a_1 + a_bc"), std::string("(+ x2 a_1 a_bc)"));
  CHECK_EQ(sx("a*b/c*d"), std::string("(* (/ (* a b) c) d)"));
  CHECK_EQ(sx("n(n+1)/2"), std::string("(/ (* n (+ n 1)) 2)"));
  CHECK_EQ(sx("+3"), std::string("3"));
  CHECK_EQ(sx("1.25x"), std::string("(* 1.25 x)"));

  CHECK_EQ(err_pos("2+"), 2);
  CHECK_EQ(err_pos("(n"), 2);
  CHECK_EQ(err_pos("n)"), 1);
  CHECK_EQ(err_pos(""), 0);
  CHECK_EQ(err_pos("2 $ 3"), 2);
  CHECK_EQ(err_pos("1."), 1);
  CHECK_EQ(err_pos("\xce\xb1+1"), 0);
  CHECK(err_pos(std::string(300, '(')
                    .append("1")
                    .append(std::string(300, ')'))
                    .c_str()) >= 0);
  CHECK(err_pos(std::string(5000, '1').c_str()) >= 0);

  CHECK_EQ(val("2^3^2"), (uint64_t)512);
  CHECK_EQ(val("-7"), P - 7);
  CHECK_EQ(val("1/2+1/2"), (uint64_t)1);
  CHECK_EQ(val("0.5*4"), (uint64_t)2);
  CHECK_EQ(val("2^-1*2"), (uint64_t)1);
  CHECK_EQ(val("1/0"), (uint64_t)-2);
  CHECK_EQ(val("0^-1"), (uint64_t)-2);
  CHECK_EQ(val("0^0"), (uint64_t)1);
  CHECK_EQ(val("2^n", {{"n", 10, 10}}), (uint64_t)1024);
  CHECK_EQ(val("2^(n+1)", {{"n", 10, 10}}), (uint64_t)2048);
  // A symbolic exponent uses the Z_(p-1) residue: n = p-1 has residue 0.
  CHECK_EQ(val("3^n", {{"n", Q, 0}}), (uint64_t)1);
  // Literals longer than 64 bits are reduced digit by digit.
  CHECK_EQ(val("10000000000000000000000"), val("10^22"));

  std::string msg;
  Expr e;
  ExprErr pe;
  CHECK(expr_parse("4^(n/2)", e, pe));
  CHECK(!expr_check_exponents(e, msg));
  CHECK(expr_parse("x^0.5", e, pe));
  CHECK(!expr_check_exponents(e, msg));
  CHECK(expr_parse("2^(n^2+1)", e, pe));
  CHECK(expr_check_exponents(e, msg));
  CHECK(expr_parse("2^(2^n)", e, pe));
  CHECK(!expr_check_exponents(e, msg));
  CHECK(expr_parse("x^(1/2)", e, pe));
  CHECK(expr_check_exponents(e, msg));  // a root: sqrt(x)
  CHECK(expr_parse("x^(1/n)", e, pe));
  CHECK(!expr_check_exponents(e, msg));
  CHECK(expr_parse("(n^2+n)/2 + x*y", e, pe));
  std::vector<std::string> vs = expr_vars(e);
  CHECK_EQ(vs.size(), (size_t)3);
  CHECK_EQ(vs[0], std::string("n"));

  // Schwartz-Zippel equivalence.
  CHECK_EQ(eq("n(n+1)/2", "(n^2+n)/2", {"n"}), (int)EQ_SAME);
  CHECK_EQ(eq("n(n+1)/2", "0.5n^2+0.5n", {"n"}), (int)EQ_SAME);
  CHECK_EQ(eq("n(n+1)/2", "n*(n+1)*2^-1", {"n"}), (int)EQ_SAME);
  CHECK_EQ(eq("n(n+1)/2", "n^2/2", {"n"}), (int)EQ_DIFF);
  CHECK_EQ(eq("(x+y)^2", "x^2+2xy+y^2", {"x", "y"}), (int)EQ_SAME);
  CHECK_EQ(eq("(x+y)^2", "x^2+y^2", {"x", "y"}), (int)EQ_DIFF);
  CHECK_EQ(eq("(x^2-1)/(x-1)", "x+1", {"x"}), (int)EQ_SAME);
  CHECK_EQ(eq("x+1", "(x^2-1)/(x-1)", {"x"}), (int)EQ_SAME);
  CHECK_EQ(eq("n", "1/(n-n)", {"n"}), (int)EQ_UNDEF);
  CHECK_EQ(eq("1/(n-n)", "n", {"n"}), (int)EQ_ERROR);
  CHECK_EQ(eq("2^(n+1)", "2*2^n", {"n"}), (int)EQ_SAME);
  CHECK_EQ(eq("2^(2n)", "4^n", {"n"}), (int)EQ_SAME);
  CHECK_EQ(eq("2^(n+1)", "2^n+2", {"n"}), (int)EQ_DIFF);
  CHECK_EQ(eq("3/4", "0.75", {}), (int)EQ_SAME);
  CHECK_EQ(eq("3/4", "6/8", {}), (int)EQ_SAME);
  CHECK_EQ(eq("3/4", "0.7500001", {}), (int)EQ_DIFF);
  // Template parameters a=7, b=3 substituted into the master expression.
  CHECK_EQ(eq("a^n-b", "7^n-3", {"n"}, {{"a", 7}, {"b", 3}}), (int)EQ_SAME);
  CHECK_EQ(eq("a^n-b", "7^(n+1)-3", {"n"}, {{"a", 7}, {"b", 3}}), (int)EQ_DIFF);
  CHECK_EQ(eq("a*n/p", "7n/1009", {"n"}, {{"a", 7}, {"p", 1009}}),
           (int)EQ_SAME);
  // A degree-50 polynomial differing only in the top coefficient.
  CHECK_EQ(eq("(x+1)^50", "(x+1)^50+x^50", {"x"}), (int)EQ_DIFF);

  // Determinism: same seed, same witness.
  Expr a, b;
  expr_parse("n^2", a, pe);
  expr_parse("n^2+1", b, pe);
  EquivRes r1 = equiv_check(a, b, {"n"}, {}, 99, 24, 0),
           r2 = equiv_check(a, b, {"n"}, {}, 99, 24, 0);
  CHECK_EQ(r1.status, (int)EQ_DIFF);
  CHECK_EQ(r1.witness.size(), (size_t)1);
  CHECK_EQ(r1.witness[0].second, r2.witness[0].second);
  CHECK_EQ(fsub(r1.got, r1.want), (uint64_t)1);

  // Typst spellings: frac(a, b), dot and times.
  CHECK_EQ(sx("frac(n(n+1), 2)"), std::string("(/ (* n (+ n 1)) 2)"));
  CHECK_EQ(sx("frac (1, x) + 1"), std::string("(+ (/ 1 x) 1)"));
  CHECK_EQ(sx("2frac(1,2)"), std::string("(* 2 (/ 1 2))"));
  CHECK_EQ(sx("a dot b times c"), std::string("(* a b c)"));
  CHECK_EQ(eq("frac(n(n+1), 2)", "n(n+1)/2", {"n"}), (int)EQ_SAME);
  // Only whole words: "fracx" is still f*r*a*c*x, "dotsx" is d*o*t*s*x.
  CHECK_EQ(sx("fracx"), std::string("(* f r a c x)"));
  CHECK_EQ(sx("dotsx"), std::string("(* d o t s x)"));
  CHECK_EQ(err_pos("frac(1)"), 6);
  CHECK_EQ(err_pos("frac(1, 2, 3)"), 12);
  CHECK_EQ(err_pos("1, 2"), 1);
  // Relations belong to statements, not expressions.
  CHECK_EQ(err_pos("x = 1"), 2);
}
