#include "check.h"
#include "expr.h"
#include "ted.h"

using namespace hm;

static int dist(const char* a, const char* b) {
  Tree x, y;
  std::string err;
  if (!tree_from_sexpr(a, x, err) || !tree_from_sexpr(b, y, err)) {
    return -1;
  }
  return ted_distance(x, y);
}

static std::string sx(const char* s) {
  Expr e;
  ExprErr err;
  expr_parse(s, e, err);
  return expr_sexpr(e);
}

void test_ted() {
  Tree t;
  std::string err;
  CHECK(tree_from_sexpr("(f (d a (c b)) e)", t, err));
  CHECK_EQ(tree_size(t), 6);
  // Postorder: a b c d e f; leftmost leaves 1 2 2 1 5 1; keyroots c e f.
  CHECK_EQ(t.lab[1], std::string("a"));
  CHECK_EQ(t.lab[6], std::string("f"));
  CHECK_EQ(t.lml[3], 2);
  CHECK_EQ(t.lml[4], 1);
  CHECK_EQ(t.kr.size(), (size_t)3);
  CHECK_EQ(t.kr[0], 3);
  CHECK_EQ(t.kr[2], 6);

  // Zhang & Shasha (1989) worked example.
  CHECK_EQ(dist("(f (d a (c b)) e)", "(f (c (d a b)) e)"), 2);
  CHECK_EQ(dist("(f (d a (c b)) e)", "(f (d a (c b)) e)"), 0);
  CHECK_EQ(dist("a", "b"), 1);
  CHECK_EQ(dist("a", "(a b)"), 1);
  CHECK_EQ(dist("(a b c)", "(a c)"), 1);
  CHECK_EQ(dist("(a (b c d))", "(a c d)"), 1);
  CHECK_EQ(dist("(+ x y)", "(* y x)"), 3);
  // Symmetry.
  CHECK_EQ(dist("(f (c (d a b)) e)", "(f (d a (c b)) e)"), 2);

  CHECK(!tree_from_sexpr("(a", t, err));
  CHECK(!tree_from_sexpr("a)", t, err));
  CHECK(!tree_from_sexpr("()", t, err));
  CHECK(!tree_from_sexpr("", t, err));

  // Expression trees: a renamed variable is one relabel; reordering costs more.
  std::string base = sx("n(n+1)(2n+1)/6");
  CHECK_EQ(dist(base.c_str(), sx("m(m+1)(2m+1)/6").c_str()),
           3);  // n occurs three times
  CHECK_EQ(dist(base.c_str(), base.c_str()), 0);
  CHECK(dist(base.c_str(), sx("(2n^3+3n^2+n)/6").c_str()) > 4);
  CHECK(ted_similarity(0, 10, 10) == 1.0);
  CHECK(ted_similarity(5, 10, 4) == 0.5);
  CHECK(ted_similarity(20, 10, 10) == 0.0);
}
