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

void test_expr() {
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
  // Only whole words: "fracx" is still f*r*a*c*x, "dots" is d*o*t*s.
  CHECK_EQ(sx("fracx"), std::string("(* f r a c x)"));
  CHECK_EQ(sx("dots"), std::string("(* d o t s)"));
  CHECK_EQ(err_pos("frac(1)"), 6);
  CHECK_EQ(err_pos("frac(1, 2, 3)"), 9);
  CHECK_EQ(err_pos("1, 2"), 1);
  // Relations belong to statements, not expressions.
  CHECK_EQ(err_pos("x = 1"), 2);
}
