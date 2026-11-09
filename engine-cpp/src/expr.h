// Closed-form expression parser and F_p evaluator.
//
// Grammar (ASCII):
//   expr   := term (('+'|'-') term)*
//             1 + 2 + ... + n (an ellipsis sum, see below)
//   term   := unary (('*'|'/'|'dot'|'times'|<implicit>) unary)*
//             2n, n(n+1), (a+b)(a-b), a dot b; 1 * 2 * ... * n
//   unary  := ('+'|'-') unary | power
//   power  := atom '!'* (('^'|'**') unary)?        right-associative
//   atom   := NUMBER | IDENT | '(' expr ')' | CALL | BIG
//   CALL   := 'frac' '(' expr ',' expr ')'
//           | 'sqrt' '(' expr ')' | 'sqrt' atom     sqrt(2), sqrt 2
//           | 'root' '(' expr ',' expr ')'          root(3, 2): cube root
//           | ('gcd'|'lcm') '(' expr (',' expr)+ ')'
//           | 'abs' '(' expr ')' | 'binom' '(' expr ',' expr ')'
//           | FUNC '(' expr (',' expr)* ')'         declared functions
//           | FUNC '_' atom                         sequences: a_n, a_(n+1)
//   BIG    := ('sum'|'prod') '_(' IDENT '=' expr ')' '^' atom term
//             sum_(i=1)^n i^2
//   NUMBER := digits ('.' digits)?
//   IDENT  := letter (digits | '_' alnum+)?
//             "ab" is a*b; "x2" and "a_1" are names
//
// The words frac, dot, times, sqrt, root, gcd, lcm, abs, binom, sum and
// prod are recognised only as whole words. Declared function names (single
// letters, ParseOpts::funcs) turn f(x) into a call instead of f*x.
//
// An ellipsis "t1 + t2 + ... + L" is a sum whose summand is inferred: L with
// one of its variables u replaced by the index, running from the value
// matching t1 up to u (1 + 3 + ... + (2n - 1)), or the index itself running
// up to L (1 + 2 + ... + n^2). Terms after L are added as written. n! is
// prod_(i=1)^n i and binom(n, k) is n!/(k!(n-k)!).
//
// Statements (stmt_parse) add relations on top, for proofs:
//   stmt   := chain ('or' chain)* | decl | mem | fdecl | expr
//   chain  := expr (REL expr)+ (('in'|'notin') SET)?
//                                                  A = B = C, x != 0
//   REL    := '=' | '!=' | '<' | '<=' | '>' | '>=' | 'equiv' | '|' | '!|'
//   a congruence chain ends with its modulus: A equiv B (mod m), or "mod m";
//   'divides' is '|' (m | n: m divides n)
//   decl   := IDENT (',' IDENT)* ('in' SET)?       x, y in RR
//   mem    := expr ('in'|'notin') SET              sqrt(2) notin QQ
//   fdecl  := IDENT ':' ... ('->'|'to') ...        f: RR -> RR
//   SET    := 'RR' | 'ZZ' | 'NN' | 'QQ' | 'CC'
// 'or' may also be written 'sau', or quoted as in Typst ("or").
//
// Values: variables range over integers sampled in [0, p-2]. A power b^e is
// evaluated in F_p when e is an exact integer literal, otherwise with e
// reduced in Z_(p-1) (Fermat), which requires e to be integer-valued: no
// division, decimals or symbolic nested powers inside a symbolic exponent.
// b^(p/q) with integer literals is root(q, b)^p.
//
// Functions, roots and sums in F_p (EvalCtx, docs/proof-engine.md 4d):
//   - a declared function, gcd and lcm take a pseudo-random value determined
//     by the point's salt and the values of their arguments, so equal
//     arguments give equal values (an arbitrary function);
//   - sqrt and even roots take one of the square roots of their argument,
//     chosen by the salt; a constant radicand is split into primes first,
//     since sqrt(ab) = sqrt(a) sqrt(b) for a, b > 0. A value with no root
//     makes the point degenerate;
//   - odd roots are the unique root when gcd(k, p - 1) = 1;
//   - a sum or product whose bounds are small integers is computed; one with
//     a symbolic upper bound u = base + c (c a small integer constant) is a
//     pseudo-random value of (summand, base) plus or minus the c terms at the
//     end, so S(n + 1) = S(n) + f(n + 1) holds exactly.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "rat.h"

namespace hm {

// N_CALL: text is the function name, kids its arguments. N_SUM, N_PROD:
// text is the index variable, kids are {lower, upper, summand}.
enum NKind {
  N_NUM,
  N_VAR,
  N_ADD,
  N_SUB,
  N_MUL,
  N_DIV,
  N_NEG,
  N_POW,
  N_CALL,
  N_SUM,
  N_PROD
};

// What evaluation learns about a node that does not depend on the point:
// the factored constant under a square root, a sum's summand key. Filled on
// first use; a node copied with new children (expr_subst) starts empty.
struct NodeCache;

struct Node {
  Node() = default;

  Node(int kind, std::string t, std::vector<int> children)
      : k(kind), text(std::move(t)), kids(std::move(children)) {}

  int k = N_NUM;
  std::string text;  // N_NUM literal, N_VAR name, N_CALL name, N_SUM index
  std::vector<int> kids;
  // N_VAR: where the binding was found last time in the values, tried first.
  mutable int hint = -1;
  mutable std::shared_ptr<NodeCache> cache;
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

struct ParseOpts {
  // Declared functions and sequences, as single letters: f(x), a_n.
  std::vector<std::string> funcs;
  // A geometry problem: capitals are points, AB a length, angle ABC an
  // angle, and the geometry functions of geometry.h are known.
  bool geometry = false;
  // The geometry functions are known (set on the rewritten text).
  bool geometry_funcs = false;
};

struct EvalCtx {
  uint64_t salt = 0;  // per point: picks roots and function values
  // Per summand key (expr_sum_key): the lower bound sums are rebased to.
  const std::map<uint64_t, int64_t>* lowers = nullptr;
  // Variables known to be >= 0 that the point sampled as squares, x = s^2,
  // with s here: a root of c * x1^e1 * ... is sqrt(c) * s1^e1 * ..., so
  // sqrt(ab) = sqrt(a) sqrt(b) and sqrt(4a) = 2 sqrt(a).
  const std::map<std::string, uint64_t>* sqrts = nullptr;
  // Trigonometry (docs/proof-engine.md, section 4i). With omega set, an
  // angle A = sum c_v v + r pi + s (AngleForm) has
  //   e^(iA) = prod w_v^(c_v L) * omega^(r N / 2) * unit^(s L)
  // with w_v from angles, omega a primitive N-th root of unity (trig_n = N,
  // trig_l = L), and sin A = (E - 1/E) / 2i, cos A = (E + 1/E) / 2 with
  // i = omega^(N/4). Other angles take values of an arbitrary function.
  const std::map<std::string, uint64_t>* angles = nullptr;
  uint64_t omega = 0;
  int64_t trig_n = 0;
  int64_t trig_l = 1;
  uint64_t unit = 1;
  // Square roots of primes fixed by the roots of unity (sqrt 2 = z8 + 1/z8,
  // sqrt 3 = z12 + 1/z12, sqrt 5 = 1 + 2 (z5 + 1/z5)), so that
  // sin(pi/4) = sqrt(2)/2 holds with the right sign.
  const std::map<uint64_t, uint64_t>* const_roots = nullptr;
  // Logarithms (docs/proof-engine.md, section 4j): ln of a monomial
  // c * x1^e1 * ... in variables known to be positive is
  // e1 ln x1 + ... + ln c, with ln x from logs and ln of each prime of c a
  // value of its own; exp of a combination of variables, ln's and integers
  // is the matching product, with e^v from exps and e from euler. Anything
  // else is a value of an arbitrary function.
  // Complex numbers (docs/proof-engine.md, section 4l): inside conj(...),
  // a variable listed here takes this value instead (its conjugate,
  // sampled on its own, or r^2/z on a circle |z| = r), and "i" its negative.
  const std::map<std::string, uint64_t>* conjs = nullptr;
  const std::map<std::string, uint64_t>* logs = nullptr;
  const std::map<std::string, uint64_t>* exps = nullptr;
  uint64_t euler = 0;
};

// sum c_v v + r pi + s, with rational coefficients: sin(2x - pi/3).
struct AngleForm {
  std::vector<std::pair<std::string, Rat>> vars;
  Rat pi{0, 1};
  Rat c{0, 1};
};

// The angle form of the subtree at id; false when it is not linear in
// variables and pi (sin(x^2)).
bool expr_angle(const Expr& e, int id, AngleForm& out);
// sin, cos, tan, cot, sec, csc.
bool is_trig_call(const std::string& name);
// ln, log (with its base first), exp.
bool is_log_call(const std::string& name);
// For exact counterexamples with trigonometry: while set, the rational value
// t of each of these variables in expr_rat stands for the angle 2 arctan t,
// so that sin = 2t/(1+t^2) and cos = (1-t^2)/(1+t^2) are exact. Only for
// variables that appear nowhere but inside sin, cos, ... (thread-local).
void expr_half_angles(const std::set<std::string>* vars);

const int EXPR_MAX_LEN = 4096;
const int EXPR_MAX_NODES = 4096;
const int EXPR_MAX_DEPTH = 200;

bool expr_parse(const std::string& src, Expr& e, ExprErr& err,
                const ParseOpts* opts = nullptr);
// Surface tree as an S-expression, e.g. "(+ (* 2 n) 1)". Input to Zhang-Shasha.
std::string expr_sexpr(const Expr& e);
// Sorted, de-duplicated free variable names (sum indices are bound).
std::vector<std::string> expr_vars(const Expr& e);
// Free variables of the subtree at id.
void expr_free_vars(const Expr& e, int id, std::set<std::string>& out);
// Rejects exponents that are not evaluable in Z_(p-1).
bool expr_check_exponents(const Expr& e, std::string& err);
// Evaluates at one point. degenerate=true means undefined there (x/0, 0^(-k)).
bool expr_eval(const Expr& e, const std::vector<VarVal>& vals, uint64_t& out,
               bool& degenerate, std::string& err);
// The same in F_p for any prime p < 2^32; VarVal::f is taken mod p and
// VarVal::x mod p-1. expr_eval is expr_eval_mod with p = 1e9+7.
bool expr_eval_mod(const Expr& e, const std::vector<VarVal>& vals, uint64_t p,
                   uint64_t& out, bool& degenerate, std::string& err,
                   const EvalCtx* ctx = nullptr);

// Exact rational value. 1 = value, 0 = undefined at this point (x/0), -1 =
// overflow, not an exact rational (sqrt(2)), or not computable (a declared
// function, a sum with symbolic bounds): the point is skipped.
using RatVals = std::vector<std::pair<std::string, Rat>>;
int expr_rat(const Expr& e, const RatVals& v, Rat& out);
int expr_rat_at(const Expr& e, int id, const RatVals& v, Rat& out);

// e with free variables replaced (sum indices are left alone).
Expr expr_subst(const Expr& e, const std::map<std::string, const Expr*>& sub);
// The subtree at id as a standalone expression.
Expr expr_sub(const Expr& e, int id);
// Whether the subtree contains a node of the given kind (N_CALL, N_SUM, ...),
// or a call to the named function when name is given.
bool expr_has(const Expr& e, int id, int kind, const char* name = nullptr);
// Summand key of an N_SUM or N_PROD node: equal for summands that agree as
// functions of the index and the other variables.
uint64_t expr_sum_key(const Expr& e, int id);
// Records, per summand key, the largest constant lower bound in e.
void expr_sum_lowers(const Expr& e, std::map<uint64_t, int64_t>& lowers);

// ------------------------------------------------------------- statements

// R_CONG: A ≡ B (mod m), modulus in Chain::modulus. R_DIV: A | B (A divides
// B). R_NDIV: A ∤ B.
enum RelOp {
  R_EQ,
  R_NE,
  R_LT,
  R_LE,
  R_GT,
  R_GE,
  R_CONG,
  R_DIV,
  R_NDIV,
  R_NCONG,  // A ≢ B (mod m), "nequiv"
};

// terms[0] ops[0] terms[1] ops[1] terms[2] ...
struct Chain {
  std::vector<Expr> terms;
  std::vector<int> ops;
  std::vector<int> term_pos;  // source offset of each term
  bool has_mod = false;       // congruence chains: the shared (mod m)
  Expr modulus;
  // "A = B in QQ": the last term belongs to mem_set (or not, if mem_neg).
  std::string mem_set;
  bool mem_neg = false;
};

// One binary relation between two terms of a chain.
struct RelAtom {
  int lhs;
  int rhs;
  int op;
};

// S_MEM: expr in set (notin when negated). S_DECL with set "->" declares
// functions (f: RR -> RR).
enum StmtKind { S_EXPR, S_CHAIN, S_DECL, S_MEM };

struct Statement {
  int kind = S_EXPR;
  Expr expr;                      // S_EXPR, S_MEM
  std::vector<Chain> any;         // S_CHAIN: disjunction of chains
  std::vector<std::string> vars;  // S_DECL
  std::string set;                // S_DECL, S_MEM: "RR", "ZZ", ... or empty
  bool negated = false;           // S_MEM: notin
};

bool stmt_parse(const std::string& src, Statement& s, ExprErr& err,
                const ParseOpts* opts = nullptr);
const char* rel_op_text(int op);
// Consecutive links: A = B = C gives (0,1,=) and (1,2,=).
std::vector<RelAtom> chain_links(const Chain& c);
// The relation between the first and last term implied by transitivity, for
// chains of three or more terms. False when the chain does not combine
// (it contains != or mixes < with >).
bool chain_closure(const Chain& c, RelAtom& out);

}  // namespace hm
