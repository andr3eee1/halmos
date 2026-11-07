// Closed-form expression parser and F_p evaluator.
//
// Grammar (ASCII):
//   expr   := term (('+'|'-') term)*
//   term   := unary (('*'|'/'|'dot'|'times'|<implicit>) unary)*
//             2n, n(n+1), (a+b)(a-b), a dot b
//   unary  := ('+'|'-') unary | power
//   power  := atom (('^'|'**') unary)?             right-associative
//   atom   := NUMBER | IDENT | '(' expr ')' | 'frac' '(' expr ',' expr ')'
//   NUMBER := digits ('.' digits)?
//   IDENT  := letter (digits | '_' alnum+)?
//             "ab" is a*b; "x2" and "a_1" are names
//
// The words frac, dot and times (Typst math) are recognised only as whole
// words; frac must be followed by '('.
//
// Statements (stmt_parse) add relations on top, for proofs:
//   stmt   := chain ('or' chain)* | decl | expr
//   chain  := expr (REL expr)+                     A = B = C, x != 0
//   REL    := '=' | '!=' | '<' | '<=' | '>' | '>=' | 'equiv' | '|' | '!|'
//   a congruence chain ends with its modulus: A equiv B (mod m), or "mod m";
//   'divides' is '|' (m | n: m divides n)
//   decl   := IDENT (',' IDENT)* ('in' SET)?       x, y in RR
//   SET    := 'RR' | 'ZZ' | 'NN' | 'QQ' | 'CC'
// 'or' may also be written 'sau', or quoted as in Typst ("or").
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
// The same in F_p for any prime p < 2^32; VarVal::f is taken mod p and
// VarVal::x mod p-1. expr_eval is expr_eval_mod with p = 1e9+7.
bool expr_eval_mod(const Expr& e, const std::vector<VarVal>& vals, uint64_t p,
                   uint64_t& out, bool& degenerate, std::string& err);

// ------------------------------------------------------------- statements

// R_CONG: A ≡ B (mod m), modulus in Chain::modulus. R_DIV: A | B (A divides
// B). R_NDIV: A ∤ B.
enum RelOp { R_EQ, R_NE, R_LT, R_LE, R_GT, R_GE, R_CONG, R_DIV, R_NDIV };

// terms[0] ops[0] terms[1] ops[1] terms[2] ...
struct Chain {
  std::vector<Expr> terms;
  std::vector<int> ops;
  std::vector<int> term_pos;  // source offset of each term
  bool has_mod = false;       // congruence chains: the shared (mod m)
  Expr modulus;
};

// One binary relation between two terms of a chain.
struct RelAtom {
  int lhs;
  int rhs;
  int op;
};

enum StmtKind { S_EXPR, S_CHAIN, S_DECL };

struct Statement {
  int kind = S_EXPR;
  Expr expr;                      // S_EXPR
  std::vector<Chain> any;         // S_CHAIN: disjunction of chains
  std::vector<std::string> vars;  // S_DECL
  std::string set;                // S_DECL: "RR", "ZZ", ... or empty
};

bool stmt_parse(const std::string& src, Statement& s, ExprErr& err);
const char* rel_op_text(int op);
// Consecutive links: A = B = C gives (0,1,=) and (1,2,=).
std::vector<RelAtom> chain_links(const Chain& c);
// The relation between the first and last term implied by transitivity, for
// chains of three or more terms. False when the chain does not combine
// (it contains != or mixes < with >).
bool chain_closure(const Chain& c, RelAtom& out);

}  // namespace hm
