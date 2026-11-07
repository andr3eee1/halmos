#include "check.h"
#include "expr.h"
#include "proof_parse.h"

using namespace hm;

// Statement summary: "chain[(- x 2)|=|0]", "or" between disjuncts.
static std::string st(const char* src) {
  Statement s;
  ExprErr err;
  if (!stmt_parse(src, s, err)) {
    return "ERR@" + std::to_string(err.pos) + ":" + err.msg;
  }
  if (s.kind == S_EXPR) {
    return "expr[" + expr_sexpr(s.expr) + "]";
  }
  if (s.kind == S_DECL) {
    std::string o = "decl[";
    for (auto& v : s.vars) {
      o += v + ",";
    }
    return o + (s.set.empty() ? "-" : s.set) + "]";
  }
  std::string o;
  for (size_t k = 0; k < s.any.size(); k++) {
    o += k ? " or " : "";
    o += "chain[";
    for (size_t i = 0; i < s.any[k].terms.size(); i++) {
      if (i) {
        o += std::string("|") + rel_op_text(s.any[k].ops[i - 1]) + "|";
      }
      o += expr_sexpr(s.any[k].terms[i]);
    }
    o += "]";
  }
  return o;
}

static std::string closure(const char* src) {
  Statement s;
  ExprErr err;
  RelAtom a;
  if (!stmt_parse(src, s, err) || s.kind != S_CHAIN ||
      !chain_closure(s.any[0], a)) {
    return "none";
  }
  return std::to_string(a.lhs) + rel_op_text(a.op) + std::to_string(a.rhs);
}

// One line per claim: "L<line> <role> b<branch> <math>".
static std::string claims(const ProofGraph& g) {
  std::string o;
  for (auto& c : g.claims) {
    o += "L" + std::to_string(c.line) + " " + proof_role_text(c.role) + " b" +
         std::to_string(c.branch) + " " + c.math;
    if (!c.cite.empty()) {
      o += " [" + c.cite + "]";
    }
    if (c.via_arrow) {
      o += " (=>)";
    }
    o += "\n";
  }
  return o;
}

static void test_statements() {
  CHECK_EQ(st("x - 2 = 0"), std::string("chain[(- x 2)|=|0]"));
  CHECK_EQ(st("a = b >= c = d > 0"), std::string("chain[a|=|b|>=|c|=|d|>|0]"));
  CHECK_EQ(st("x != 0"), std::string("chain[x|!=|0]"));
  CHECK_EQ(st("x <= 1 < y"), std::string("chain[x|<=|1|<|y]"));
  CHECK_EQ(st("x = 2 or x = 3"), std::string("chain[x|=|2] or chain[x|=|3]"));
  CHECK_EQ(st("x = 2 sau x = -3"),
           std::string("chain[x|=|2] or chain[x|=|(neg 3)]"));
  CHECK_EQ(st("x = 2 \"or\" x = 3"),
           std::string("chain[x|=|2] or chain[x|=|3]"));
  CHECK_EQ(st("(x - 2)(x - 3) = 0"),
           std::string("chain[(* (- x 2) (- x 3))|=|0]"));
  CHECK_EQ(st("frac(1, x) = y"), std::string("chain[(/ 1 x)|=|y]"));
  CHECK_EQ(st("x, y in RR"), std::string("decl[x,y,RR]"));
  CHECK_EQ(st("n in NN"), std::string("decl[n,NN]"));
  CHECK_EQ(st("a, b"), std::string("decl[a,b,-]"));
  CHECK_EQ(st("x^2 + 1"), std::string("expr[(+ (^ x 2) 1)]"));
  // "or" and "in" only as whole words; "orx" is o*r*x.
  CHECK_EQ(st("orx = 1"), std::string("chain[(* o r x)|=|1]"));

  CHECK_EQ(st("= 1"), std::string("ERR@0:missing expression before '='"));
  CHECK_EQ(st("x ="), std::string("ERR@3:missing expression after '='"));
  CHECK_EQ(st("x = = 1"), std::string("ERR@4:missing expression before '='"));
  CHECK_EQ(st("x = 2 or 3"),
           std::string("ERR@9:each side of 'or' must be a relation, such "
                       "as x = 2"));
  CHECK_EQ(st("x ? 1"), std::string("ERR@2:unexpected character '?'"));
  CHECK_EQ(st("x = \"and\" y"),
           std::string("ERR@4:unexpected text \"and\" in math"));
  CHECK_EQ(st("x in RR = 1"),
           std::string("ERR@2:'in' cannot be combined with a relation"));
  CHECK_EQ(st("x, 2"), std::string("ERR@3:expected a variable name"));
  CHECK_EQ(st(""), std::string("ERR@0:empty math"));

  CHECK_EQ(closure("a = b = c"), std::string("0=2"));
  CHECK_EQ(closure("a = b >= c = d > 0"), std::string("0>4"));
  CHECK_EQ(closure("a <= b = c"), std::string("0<=2"));
  CHECK_EQ(closure("a <= b >= c"), std::string("none"));
  CHECK_EQ(closure("a = b != c"), std::string("none"));
  CHECK_EQ(closure("a = b"), std::string("none"));
}

static void test_romanian_proof() {
  // The worked example of docs/proof-engine.md, with diacritics.
  const char* proof =
      "Fie $x$ cu $x^2 - 5x + 6 = 0$.\n"
      "Atunci $(x - 2)(x - 3) = 0$.\n"
      "Cazul 1: $x - 2 = 0$, deci $x = 2$.\n"
      "Cazul 2: $x - 3 = 0$, deci $x = 3$.\n"
      "În ambele cazuri $x = 2$ sau $x = 3$. ∎\n";
  ProofGraph g;
  CHECK(proof_parse(proof, g));
  CHECK_EQ(claims(g), std::string("L1 assume b0 x\n"
                                  "L1 assume b0 x^2 - 5x + 6 = 0\n"
                                  "L2 derive b0 (x - 2)(x - 3) = 0\n"
                                  "L3 case b1 x - 2 = 0\n"
                                  "L3 derive b1 x = 2\n"
                                  "L4 case b2 x - 3 = 0\n"
                                  "L4 derive b2 x = 3\n"
                                  "L5 derive b0 x = 2 or x = 3\n"));
  CHECK_EQ(g.branches.size(), (size_t)3);
  CHECK_EQ(g.branches[1].label, std::string("1"));
  CHECK_EQ(g.branches[2].parent, 0);
  CHECK_EQ(g.groups.size(), (size_t)1);
  CHECK_EQ(g.groups[0].branches.size(), (size_t)2);
  CHECK_EQ(g.groups[0].close_line, 5);
  CHECK_EQ(g.qed_line, 5);
  CHECK_EQ(g.claims[0].stmt.kind, (int)S_EXPR);
  CHECK_EQ(g.claims[7].stmt.any.size(), (size_t)2);
  // Columns count characters, not bytes: "În ambele cazuri " is 17.
  CHECK_EQ(g.claims[7].col, 19);
}

static void test_english_proof() {
  const char* proof =
      "Let $t = x + 1/x$, where $x != 0$.\n"
      "Then $t^2 = x^2 + 2 + 1/x^2$ by expanding.\n"
      "So $x^2 + 1/x^2 = t^2 - 2 => x^2 + 1/x^2 + 2 = t^2$.\n"
      "By AM-GM we get $t^2 >= 4$.\n"
      "Case 1: $x > 0$.\n"
      "Case 1.1: $x = 1$, hence $t = 2$.\n"
      "Case 1.2: $x != 1$.\n"
      "Case 2: $x < 0$.\n"
      "If $x = -1$ then $t = -2$.\n"
      "Q.E.D.\n";
  ProofGraph g;
  CHECK(proof_parse(proof, g));
  CHECK_EQ(claims(g), std::string("L1 assume b0 t = x + 1/x\n"
                                  "L1 assume b0 x != 0\n"
                                  "L2 derive b0 t^2 = x^2 + 2 + 1/x^2\n"
                                  "L3 derive b0 x^2 + 1/x^2 = t^2 - 2 \n"
                                  "L3 derive b0 x^2 + 1/x^2 + 2 = t^2 (=>)\n"
                                  "L4 derive b0 t^2 >= 4 [am-gm]\n"
                                  "L5 case b1 x > 0\n"
                                  "L6 case b2 x = 1\n"
                                  "L6 derive b2 t = 2\n"
                                  "L7 case b3 x != 1\n"
                                  "L8 case b4 x < 0\n"
                                  "L9 case b5 x = -1\n"
                                  "L9 derive b5 t = -2\n"));
  // 1.1 and 1.2 split case 1; "Case 2" closes that group implicitly and
  // joins case 1's group; the unnumbered "If" is another sibling.
  CHECK_EQ(g.branches[2].parent, 1);
  CHECK_EQ(g.branches[3].group, g.branches[2].group);
  CHECK_EQ(g.branches[4].parent, 0);
  CHECK_EQ(g.branches[4].group, g.branches[1].group);
  CHECK_EQ(g.branches[5].group, g.branches[1].group);
  CHECK_EQ(g.groups.size(), (size_t)2);
  CHECK_EQ(g.groups[0].branches.size(), (size_t)3);
  CHECK_EQ(g.groups[1].close_line, 0);
  CHECK_EQ(g.qed_line, 10);
}

static void test_connectors() {
  ProofGraph g;
  // A line of bare math is a claim; an arrow at the start of math derives.
  CHECK(proof_parse("$x^2 = 4$\n$=> x = 2 \"or\" x = -2$\n", g));
  CHECK_EQ(claims(g), std::string("L1 derive b0 x^2 = 4\n"
                                  "L2 derive b0 x = 2 \"or\" x = -2 (=>)\n"));
  // Arrows and connectors in prose; Romanian without diacritics.
  CHECK(
      proof_parse("Presupunem ca $a = b$. => $a - b = 0$.\n"
                  "Notam $s = a + b$; rezulta $s = 2a$.\n",
                  g));
  CHECK_EQ(claims(g), std::string("L1 assume b0 a = b\n"
                                  "L1 derive b0 a - b = 0\n"
                                  "L2 assume b0 s = a + b\n"
                                  "L2 derive b0 s = 2a\n"));
  // Unicode symbols typed on a phone.
  CHECK(proof_parse("Then $x² − 1 ≥ 0 ⇒ x ≠ 0$.\n", g));
  CHECK_EQ(claims(g), std::string("L1 derive b0 x^2 - 1 >= 0 \n"
                                  "L1 derive b0 x != 0 (=>)\n"));
  CHECK_EQ(g.claims[0].stmt.any[0].ops[0], (int)R_GE);
  // "Fie x ∈ ℝ" declares a real variable.
  CHECK(proof_parse("Fie $x ∈ ℝ$.\n", g));
  CHECK_EQ(g.claims[0].stmt.kind, (int)S_DECL);
  CHECK_EQ(g.claims[0].stmt.set, std::string("RR"));
  // A literal dollar sign and prose-only lines are ignored.
  CHECK(proof_parse("It costs \\$5.\n\nNo math here.\n", g));
  CHECK_EQ(g.claims.size(), (size_t)0);
}

static void test_errors() {
  ProofGraph g;
  CHECK(!proof_parse("Then $x = 1.\n", g));
  CHECK_EQ(g.errors.size(), (size_t)1);
  CHECK_EQ(g.errors[0].line, 1);
  CHECK_EQ(g.errors[0].col, 6);
  CHECK_EQ(g.errors[0].msg,
           std::string("unclosed '$': math must end with a second '$'"));

  // The column points into the original line, past multi-byte characters.
  CHECK(!proof_parse("Deci ă $x = = 1$\n", g));
  CHECK_EQ(g.errors[0].col, 13);
  CHECK_EQ(g.errors[0].msg, std::string("missing expression before '='"));

  // Other lines still parse, so every problem can be shown at once.
  CHECK(!proof_parse("$x = 1$\n$y = $\n$z = 3$\n", g));
  CHECK_EQ(g.claims.size(), (size_t)2);
  CHECK_EQ(g.errors.size(), (size_t)1);
  CHECK_EQ(g.errors[0].line, 2);

  CHECK(!proof_parse("In both cases $x = 1$.\n", g));
  CHECK_EQ(g.errors[0].msg, std::string("nothing to close: no case is open"));
  CHECK_EQ(g.claims.size(), (size_t)1);

  CHECK(!proof_parse("Case 1.1: $x = 1$.\n", g));
  CHECK_EQ(g.errors[0].msg, std::string("case 1.1 has no enclosing case 1"));

  CHECK(!proof_parse("$x = 1 =>$\n", g));
  CHECK_EQ(g.errors[0].msg, std::string("missing math after the arrow"));

  std::string big(PROOF_MAX_BYTES + 1, 'a');
  CHECK(!proof_parse(big, g));
  CHECK_EQ(g.errors.size(), (size_t)1);
}

static void test_json() {
  ProofGraph g;
  proof_parse("Case 1: $x = 1$.\nIn all cases $x != 2$.\n", g);
  std::string j = proof_graph_json(g);
  CHECK(j.find("\"groups\":[{\"id\":0,\"kind\":0,\"parent\":0,\"branches\":[1],"
               "\"close_line\":2}]") != std::string::npos);
  CHECK(j.find("\"role\":\"case\"") != std::string::npos);
  CHECK(j.find("\"links\":[[0,1,\"!=\"]],\"closure\":null") !=
        std::string::npos);
  CHECK(j.find("\"errors\":[]") != std::string::npos);
}

static void test_congruences() {
  CHECK_EQ(st("n^2 equiv 1 (mod 8)"), std::string("chain[(^ n 2)|equiv|1]"));
  CHECK_EQ(st("a equiv b equiv c mod 5"),
           std::string("chain[a|equiv|b|equiv|c]"));
  CHECK_EQ(closure("a equiv b = c (mod 5)"), std::string("0equiv2"));
  CHECK_EQ(st("3 | n^3 - n"), std::string("chain[3|||(- (^ n 3) n)]"));
  CHECK_EQ(st("3 divides n"), std::string("chain[3|||n]"));
  CHECK_EQ(st("3 !| 3n + 1"), std::string("chain[3|!||(+ (* 3 n) 1)]"));
  Statement s;
  ExprErr err;
  CHECK(stmt_parse("n equiv 2 (mod a + 1)", s, err));
  CHECK(s.any[0].has_mod);
  CHECK_EQ(expr_sexpr(s.any[0].modulus), std::string("(+ a 1)"));

  CHECK_EQ(st("a equiv b"),
           std::string("ERR@9:a congruence needs its modulus: a equiv b "
                       "(mod m)"));
  CHECK_EQ(st("a = b (mod 3)"),
           std::string("ERR@0:(mod m) only follows a congruence (equiv)"));
  CHECK_EQ(st("n (mod 3)"),
           std::string("ERR@0:(mod m) only follows a congruence (equiv)"));
  CHECK_EQ(st("2 | n | m"),
           std::string("ERR@0:a divisibility claim relates two "
                       "expressions, such as 3 | n^3 - n"));
  CHECK_EQ(st("(mod 3)"), std::string("ERR@1:missing congruence before 'mod'"));
  CHECK_EQ(st("a equiv b (mod 2) (mod 3)").substr(0, 4), std::string("ERR@"));

  // Typed symbols.
  ProofGraph g;
  CHECK(proof_parse("Then $n^2 ≡ 1 (mod 8)$ and $3 ∣ n^3 - n$ but $3 ∤ 7$.\n",
                    g));
  CHECK_EQ(g.claims.size(), (size_t)3);
  CHECK_EQ(g.claims[0].stmt.any[0].ops[0], (int)R_CONG);
  CHECK_EQ(g.claims[1].stmt.any[0].ops[0], (int)R_DIV);
  CHECK_EQ(g.claims[2].stmt.any[0].ops[0], (int)R_NDIV);
  CHECK(proof_graph_json(g).find("\"modulus\":\"8\"") != std::string::npos);
}

static void test_blocks() {
  // Memberships and prose predicates.
  Statement s;
  ExprErr err;
  CHECK(stmt_parse("sqrt(2) notin QQ", s, err));
  CHECK_EQ(s.kind, (int)S_MEM);
  CHECK(s.negated);
  CHECK(stmt_parse("x = p/q in QQ", s, err));
  CHECK_EQ(s.any[0].mem_set, std::string("QQ"));
  CHECK(stmt_parse("f: RR -> RR", s, err));
  CHECK_EQ(s.set, std::string("->"));
  ProofGraph g;
  CHECK(proof_parse("Then $sqrt(2)$ is irrational and $n$ is even.\n", g));
  CHECK_EQ(g.claims[0].math, std::string("(sqrt(2)) notin QQ"));
  CHECK_EQ(g.claims[1].math, std::string("2 | (n)"));
  // A contradiction block runs to the line that states the contradiction.
  CHECK(
      proof_parse("Suppose, for contradiction, that $x = 1$.\n"
                  "Then $x^2 = 1$, a contradiction.\n"
                  "So $x != 1$.\n",
                  g));
  CHECK_EQ(g.groups.size(), (size_t)1);
  CHECK_EQ(g.groups[0].kind, (int)G_CONTRA);
  CHECK_EQ(g.groups[0].close_line, 2);
  CHECK_EQ(g.claims[0].role, (int)PR_CASE);
  CHECK_EQ(g.claims[1].branch, 1);
  CHECK_EQ(g.claims[2].branch, 0);
  // "On the contrary" is just prose.
  CHECK(proof_parse("On the contrary, $x = 1$.\n", g));
  CHECK(g.groups.empty());
  // An induction: its statement, base case and step.
  CHECK(
      proof_parse("We prove $P = 1$ by induction on $n$.\n"
                  "Base case: $n = 1$.\n"
                  "Inductive step: assume $k = k$.\n"
                  "Case 1: $k = 0$.\n"
                  "By induction, $P = 1$.\n",
                  g));
  CHECK_EQ(g.groups[0].kind, (int)G_INDUCTION);
  CHECK_EQ(g.groups[0].branches.size(), (size_t)2);
  CHECK_EQ(g.branches[1].kind, (int)B_BASE);
  CHECK_EQ(g.branches[2].kind, (int)B_STEP);
  CHECK(g.claims[0].marker);
  CHECK_EQ(g.claims[4].branch, 3);  // the case nests inside the step
  CHECK_EQ(g.groups[0].close_line, 5);
  CHECK_EQ(g.claims[5].branch, 0);
}

void test_proof() {
  test_blocks();
  test_congruences();
  test_statements();
  test_romanian_proof();
  test_english_proof();
  test_connectors();
  test_errors();
  test_json();
}
