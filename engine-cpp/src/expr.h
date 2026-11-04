// Closed-form expression parser and F_p evaluator.
//
// Grammar (ASCII):
//   expr  := term (('+'|'-') term)*
//   term  := unary (('*'|'/'|<implicit>) unary)*     2n, n(n+1), (a+b)(a-b)
//   unary := ('+'|'-') unary | power
//   power := atom (('^'|'**') unary)?               right-associative
//   atom  := NUMBER | IDENT | '(' expr ')'
//   NUMBER := digits ('.' digits)?
//   IDENT  := letter (digits | '_' alnum+)?        "ab" is a*b, "x2" and "a_1"
//   are names
//
// Values: variables range over integers sampled in [0, p-2]. A power b^e is
// evaluated in F_p when e is an exact integer literal, otherwise with e
// reduced in Z_(p-1) (Fermat), which requires e to be integer-valued: no
// division, decimals or symbolic nested powers inside a symbolic exponent.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace hm {

enum NKind { N_NUM, N_VAR, N_ADD, N_SUB, N_MUL, N_DIV, N_NEG, N_POW };

struct Node {
  int k;
  std::string text;  // N_NUM literal, N_VAR name
  std::vector<int> kids;
};

struct Expr {
  std::vector<Node> n;
  int root = -1;
};

struct ExprErr {
  int pos = -1;
  std::string msg;
};

struct VarVal {
  std::string name;
  uint64_t f;  // value in F_p
  uint64_t x;  // value in Z_(p-1)
};

const int EXPR_MAX_LEN = 4096;
const int EXPR_MAX_NODES = 4096;
const int EXPR_MAX_DEPTH = 200;

bool expr_parse(const std::string& src, Expr& e, ExprErr& err);
// Surface tree as an S-expression, e.g. "(+ (* 2 n) 1)". Input to Zhang-Shasha.
std::string expr_sexpr(const Expr& e);
// Sorted, de-duplicated variable names.
std::vector<std::string> expr_vars(const Expr& e);
// Rejects exponents that are not evaluable in Z_(p-1).
bool expr_check_exponents(const Expr& e, std::string& err);
// Evaluates at one point. degenerate=true means undefined there (x/0, 0^(-k)).
bool expr_eval(const Expr& e, const std::vector<VarVal>& vals, uint64_t& out,
               bool& degenerate, std::string& err);

}  // namespace hm
