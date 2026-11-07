#include "proof_check.h"

#include <algorithm>
#include <climits>
#include <deque>
#include <set>
#include <tuple>

#include "expr.h"
#include "field.h"
#include "json.h"
#include "proof_parse.h"
#include "ted.h"

namespace hm {

namespace {

__extension__ typedef __int128 i128;

// ------------------------------------------------------------------ facts

// The zero form l - r of an equation (or of a nonzero / ordered fact).
struct Form {
  const Expr* l = nullptr;
  const Expr* r = nullptr;
};

// F_CONG: l ≡ r (mod *mod); F_NCONG: l ≢ r (mod *mod). Divisibility m | a is
// stored as a ≡ 0 (mod m).
enum FactKind { F_EQ, F_NE, F_ORD, F_OR, F_CONG, F_NCONG };

struct Fact {
  int kind = F_EQ;
  std::vector<Form> forms;  // F_OR: the disjuncts; otherwise exactly one
  int op = R_EQ;            // F_ORD: the relation
  int line = 0;
  const Expr* mod = nullptr;  // F_CONG, F_NCONG
};

// var = def, substituted before evaluation.
struct Bind {
  std::string var;
  const Expr* def = nullptr;
};

struct BranchState {
  bool ready = false;
  bool contradictory = false;
  std::vector<Fact> facts;
  std::vector<Bind> binds;
};

// A value to evaluate at a point: the product of the zero forms, times mul.
struct Term {
  std::vector<Form> factors;
  const Expr* mul = nullptr;
};

struct Scope {
  std::vector<const Bind*> binds;  // oldest first
  std::vector<const Fact*> facts;  // oldest first
  std::vector<std::string> free;   // variables that are neither bound nor
                                   // parameters
};

enum Tactic {
  T_NONE,
  T_IDENTITY,
  T_REWRITE,
  T_COMBINATION,
  T_MULTIPLY,
  T_DIVIDE,
  T_ZERO_PRODUCT,
  T_FACT,
  T_CASES,
  T_CONTRADICTION,
  T_ACCEPTED,
  T_RESIDUES,
  T_WRITE,
};

const char* tactic_text(int t) {
  static const char* n[] = {
      "none",     "identity",     "rewrite", "combination", "multiply",
      "divide",   "zero_product", "fact",    "cases",       "contradiction",
      "accepted", "residues",     "write_as"};
  return n[t];
}

// Result of trying to verify one claim (or one link of a chain).
struct Check {
  int tactic = T_NONE;
  std::vector<int> from;  // lines of the facts used
  int size = -1;          // step size, for identity and rewrite
  // T_DIVIDE: the divisor, and whether it is known to be nonzero.
  const Expr* divisor = nullptr;
  bool divisor_ok = false;
  // Why a case split could not be used, if one was tried.
  std::string cases_note;
};

enum StepStatus {
  ST_OK,
  ST_CASE,
  ST_NOTE,
  ST_WRONG,
  ST_DOMAIN,
  ST_REVIEW,
  ST_PARSE,
  ST_UNCHECKED,
};

const char* status_text(int s) {
  static const char* n[] = {"ok",     "case",   "note",  "wrong",
                            "domain", "review", "parse", "unchecked"};
  return n[s];
}

struct Step {
  int claim = -1;
  int line = 0;
  int col = 0;
  std::string math;
  int status = ST_UNCHECKED;
  int tactic = T_NONE;
  std::vector<int> from;
  int size = -1;
  std::string link;     // the failing link of a chain
  std::string witness;  // JSON object
  std::string lhs, rhs;
  std::string reason;
  std::vector<Form> proven;  // equations established by this step
  int role = PR_DERIVE;
  int64_t mod = 0;                // residues: the modulus checked
  std::vector<Fact> proven_cong;  // congruences established by this step
};

// ------------------------------------------------------- exact arithmetic

struct Rat {
  int64_t n = 0;
  int64_t d = 1;
};

const i128 kRatLimit = (i128)1 << 62;

i128 gcd128(i128 a, i128 b) {
  if (a < 0) {
    a = -a;
  }
  if (b < 0) {
    b = -b;
  }
  while (b != 0) {
    i128 t = a % b;
    a = b;
    b = t;
  }
  return a;
}

bool rat_make(i128 n, i128 d, Rat& out) {
  if (d == 0) {
    return false;
  }
  if (d < 0) {
    n = -n;
    d = -d;
  }
  i128 g = gcd128(n, d);
  if (g > 1) {
    n /= g;
    d /= g;
  }
  if (n >= kRatLimit || n <= -kRatLimit || d >= kRatLimit) {
    return false;
  }
  out.n = (int64_t)n;
  out.d = (int64_t)d;
  return true;
}

bool rat_add(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.d + (i128)b.n * a.d, (i128)a.d * b.d, o);
}

bool rat_sub(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.d - (i128)b.n * a.d, (i128)a.d * b.d, o);
}

bool rat_mul(Rat a, Rat b, Rat& o) {
  return rat_make((i128)a.n * b.n, (i128)a.d * b.d, o);
}

int rat_cmp(Rat a, Rat b) {
  i128 x = (i128)a.n * b.d, y = (i128)b.n * a.d;
  return x < y ? -1 : (x > y ? 1 : 0);
}

std::string rat_text(Rat a) {
  std::string s = std::to_string(a.n);
  if (a.d != 1) {
    s += "/" + std::to_string(a.d);
  }
  return s;
}

using RatVals = std::vector<std::pair<std::string, Rat>>;

// 1 = value, 0 = undefined at this point (x/0), -1 = overflow or not an
// exact rational (non-integer exponent): the point is skipped.
int rat_eval(const Expr& e, int id, const RatVals& v, Rat& out) {
  const Node& x = e.n[id];
  switch (x.k) {
    case N_NUM: {
      if (x.text.size() > 18) {
        return -1;
      }
      i128 n = 0, d = 1;
      bool frac = false;
      for (char c : x.text) {
        if (c == '.') {
          frac = true;
          continue;
        }
        n = n * 10 + (c - '0');
        if (frac) {
          d *= 10;
        }
      }
      return rat_make(n, d, out) ? 1 : -1;
    }
    case N_VAR:
      for (auto& p : v) {
        if (p.first == x.text) {
          out = p.second;
          return 1;
        }
      }
      return -1;
    case N_ADD:
    case N_MUL: {
      Rat acc{x.k == N_ADD ? 0 : 1, 1};
      for (int k : x.kids) {
        Rat t;
        int r = rat_eval(e, k, v, t);
        if (r <= 0) {
          return r;
        }
        bool ok = x.k == N_ADD ? rat_add(acc, t, acc) : rat_mul(acc, t, acc);
        if (!ok) {
          return -1;
        }
      }
      out = acc;
      return 1;
    }
    case N_SUB:
    case N_DIV: {
      Rat a, b;
      int r = rat_eval(e, x.kids[0], v, a);
      if (r <= 0) {
        return r;
      }
      r = rat_eval(e, x.kids[1], v, b);
      if (r <= 0) {
        return r;
      }
      if (x.k == N_SUB) {
        return rat_sub(a, b, out) ? 1 : -1;
      }
      if (b.n == 0) {
        return 0;
      }
      return rat_mul(a, Rat{b.d, b.n}, out) ? 1 : -1;
    }
    case N_NEG: {
      Rat a;
      int r = rat_eval(e, x.kids[0], v, a);
      if (r <= 0) {
        return r;
      }
      out = Rat{-a.n, a.d};
      return 1;
    }
    case N_POW: {
      Rat b, k;
      int r = rat_eval(e, x.kids[0], v, b);
      if (r <= 0) {
        return r;
      }
      r = rat_eval(e, x.kids[1], v, k);
      if (r <= 0) {
        return r;
      }
      if (k.d != 1 || k.n > 64 || k.n < -64) {
        return -1;
      }
      if (b.n == 0 && k.n < 0) {
        return 0;
      }
      Rat acc{1, 1};
      for (int64_t i = 0; i < (k.n < 0 ? -k.n : k.n); i++) {
        if (!rat_mul(acc, b, acc)) {
          return -1;
        }
      }
      if (k.n < 0) {
        if (!rat_make(acc.d, acc.n, acc)) {
          return -1;
        }
      }
      out = acc;
      return 1;
    }
  }
  return -1;
}

int rat_eval(const Expr& e, const RatVals& v, Rat& out) {
  return e.root < 0 ? -1 : rat_eval(e, e.root, v, out);
}

// ---------------------------------------------------------- expr helpers

bool literal_int(const Expr& e, int id) {
  const Node& x = e.n[id];
  if (x.k == N_NEG) {
    return literal_int(e, x.kids[0]);
  }
  return x.k == N_NUM && x.text.find('.') == std::string::npos;
}

void vars_rec(const Expr& e, int id, std::set<std::string>& out) {
  const Node& x = e.n[id];
  if (x.k == N_VAR) {
    out.insert(x.text);
  }
  for (int k : x.kids) {
    vars_rec(e, k, out);
  }
}

// Variables inside symbolic exponents (2^n): only their value mod p-1 is
// meaningful, so they are never replaced by a definition.
void exp_vars_rec(const Expr& e, int id, std::set<std::string>& out) {
  const Node& x = e.n[id];
  if (x.k == N_POW && !literal_int(e, x.kids[1])) {
    vars_rec(e, x.kids[1], out);
  }
  for (int k : x.kids) {
    exp_vars_rec(e, k, out);
  }
}

// Copies the subtree at id into a standalone expression.
int copy_rec(const Expr& e, int id, Expr& out) {
  Node n = e.n[id];
  std::vector<int> kids;
  for (int k : n.kids) {
    kids.push_back(copy_rec(e, k, out));
  }
  n.kids = kids;
  out.n.push_back(n);
  return (int)out.n.size() - 1;
}

Expr subexpr(const Expr& e, int id) {
  Expr out;
  out.root = copy_rec(e, id, out);
  return out;
}

// a + b as a new expression.
Expr sum_of(const Expr& a, const Expr& b) {
  Expr out;
  int x = copy_rec(a, a.root, out);
  int y = copy_rec(b, b.root, out);
  out.n.push_back(Node{N_ADD, "", {x, y}});
  out.root = (int)out.n.size() - 1;
  return out;
}

// Canonical S-expression: children of sums and products sorted, so the step
// size ignores the order of terms.
std::string canon_rec(const Expr& e, int id) {
  const Node& x = e.n[id];
  if (x.k == N_NUM || x.k == N_VAR) {
    return x.text;
  }
  static const char* lab[] = {"", "", "+", "-", "*", "/", "neg", "^"};
  std::vector<std::string> kids;
  for (int k : x.kids) {
    kids.push_back(canon_rec(e, k));
  }
  if (x.k == N_ADD || x.k == N_MUL) {
    std::sort(kids.begin(), kids.end());
  }
  std::string o = std::string("(") + lab[x.k];
  for (auto& k : kids) {
    o += " " + k;
  }
  return o + ")";
}

int ted_of(const std::string& a, const std::string& b) {
  Tree ta, tb;
  std::string err;
  if (!tree_from_sexpr(a, ta, err) || !tree_from_sexpr(b, tb, err)) {
    return -1;
  }
  return ted_distance(ta, tb);
}

std::string form_text(const Form& f) {
  return canon_rec(*f.l, f.l->root) + " = " + canon_rec(*f.r, f.r->root);
}

// ------------------------------------------------------------- the checker

struct Checker {
  const ProofCheckIn& in;
  ProofGraph g;
  std::vector<BranchState> br;
  std::deque<Expr> owned;             // expressions built by the checker
  std::vector<std::string> all_vars;  // every variable, minus parameters
  std::set<std::string> params;
  std::set<std::string> exp_vars;
  std::set<std::string> allowed;  // variables a claim may use so far
  std::set<std::string> ints;     // variables known to be integers
  // A goal that is a congruence or divisibility claim.
  bool goal_is_cong = false;
  Fact goal_cong;
  const Expr* zero = nullptr;                  // the expression 0
  std::vector<std::vector<int>> branch_conds;  // CASE claims per branch
  uint64_t rng;
  int64_t evals = 0;
  bool over_budget = false;
  // Every variable free, no facts: compares statements as written.
  Scope raw;

  explicit Checker(const ProofCheckIn& input) : in(input), rng(input.seed) {
    Expr z;
    ExprErr ze;
    expr_parse("0", z, ze);
    zero = own(z);
    for (auto& b : in.params) {
      params.insert(b.name);
    }
  }

  const Expr* own(Expr e) {
    owned.push_back(std::move(e));
    return &owned.back();
  }

  bool spend(int64_t n) {
    evals += n;
    if (evals > in.budget) {
      over_budget = true;
    }
    return !over_budget;
  }

  // ------------------------------------------------------------ scopes

  BranchState& state(int b) {
    if (!br[b].ready) {
      init_branch(b);
    }
    return br[b];
  }

  Scope scope(int b, int before_line = INT_MAX) {
    std::vector<int> chain;
    for (int x = b; x >= 0; x = g.branches[x].parent) {
      chain.push_back(x);
    }
    std::reverse(chain.begin(), chain.end());
    Scope s;
    std::set<std::string> bound;
    for (int x : chain) {
      BranchState& st = state(x);
      for (auto& bd : st.binds) {
        s.binds.push_back(&bd);
        bound.insert(bd.var);
      }
      for (auto& f : st.facts) {
        if (f.line < before_line) {
          s.facts.push_back(&f);
        }
      }
    }
    for (auto& v : all_vars) {
      if (!bound.count(v)) {
        s.free.push_back(v);
      }
    }
    return s;
  }

  // -------------------------------------------------------- evaluation

  bool point(const Scope& s, uint64_t p, std::vector<VarVal>& vals) {
    vals.clear();
    for (auto& b : in.params) {
      vals.push_back({b.name, mred(b.v, p), mred(b.v, p - 1)});
    }
    for (auto& v : s.free) {
      uint64_t x = splitmix64(rng) % (p - 1);
      vals.push_back({v, x, x});
    }
    for (auto* bd : s.binds) {
      uint64_t f;
      bool deg;
      std::string err;
      spend(1);
      if (!expr_eval_mod(*bd->def, vals, p, f, deg, err) || deg) {
        return false;
      }
      vals.push_back({bd->var, f, 0});
    }
    return true;
  }

  bool term_at(const Term& t, const std::vector<VarVal>& vals, uint64_t p,
               uint64_t& out) {
    uint64_t acc = 1;
    std::string err;
    for (auto& f : t.factors) {
      uint64_t a, b;
      bool d1, d2;
      spend(2);
      if (!expr_eval_mod(*f.l, vals, p, a, d1, err) || d1 ||
          !expr_eval_mod(*f.r, vals, p, b, d2, err) || d2) {
        return false;
      }
      acc = mmul(acc, msub(a, b, p), p);
    }
    if (t.mul) {
      uint64_t m;
      bool d;
      spend(1);
      if (!expr_eval_mod(*t.mul, vals, p, m, d, err) || d) {
        return false;
      }
      acc = mmul(acc, m, p);
    }
    out = acc;
    return true;
  }

  // rows[i][j]: terms[j] at point i. False if the terms are undefined at
  // almost every point, or the budget ran out.
  bool table(const Scope& s, uint64_t p, const std::vector<Term>& terms, int m,
             std::vector<std::vector<uint64_t>>& rows) {
    rows.clear();
    std::vector<VarVal> vals;
    int attempts = 0;
    while ((int)rows.size() < m) {
      if (++attempts > 4 * m + 16 || over_budget) {
        return false;
      }
      if (!point(s, p, vals)) {
        continue;
      }
      std::vector<uint64_t> row(terms.size());
      bool ok = true;
      for (size_t j = 0; j < terms.size() && ok; j++) {
        ok = term_at(terms[j], vals, p, row[j]);
      }
      if (ok) {
        rows.push_back(std::move(row));
      }
    }
    return true;
  }

  // Facts usable as premises: equations that are defined at most points.
  std::vector<const Fact*> premises(const Scope& s, uint64_t p, size_t limit) {
    std::vector<const Fact*> out;
    for (auto it = s.facts.rbegin(); it != s.facts.rend(); ++it) {
      if ((*it)->kind != F_EQ || out.size() >= limit) {
        continue;
      }
      std::vector<std::vector<uint64_t>> rows;
      if (table(s, p, {Term{(*it)->forms, nullptr}}, 3, rows)) {
        out.push_back(*it);
      }
    }
    std::reverse(out.begin(), out.end());
    return out;
  }

  // 1: target is identically zero. 2: target is a constant combination of
  // premises (coef says which). 0: neither. -1: undefined or out of budget.
  int span(const Scope& s, uint64_t p, const Term& target,
           std::vector<const Fact*>& used) {
    used.clear();
    std::vector<const Fact*> facts = premises(s, p, 40);
    std::vector<Term> terms;
    for (auto* f : facts) {
      terms.push_back(Term{f->forms, nullptr});
    }
    terms.push_back(target);
    size_t n = facts.size();
    int m = std::max<int>(24, (int)n + 13);
    std::vector<std::vector<uint64_t>> a;
    if (!table(s, p, terms, m, a)) {
      return -1;
    }
    bool identity = true;
    for (auto& row : a) {
      identity &= row[n] == 0;
    }
    if (identity) {
      return 1;
    }
    // Gauss-Jordan on the premise columns; the target column rides along.
    std::vector<int> pivot_col;
    size_t r = 0;
    for (size_t c = 0; c < n && r < a.size(); c++) {
      size_t piv = r;
      while (piv < a.size() && a[piv][c] == 0) {
        piv++;
      }
      if (piv == a.size()) {
        continue;
      }
      std::swap(a[piv], a[r]);
      uint64_t inv = minv(a[r][c], p);
      for (auto& v : a[r]) {
        v = mmul(v, inv, p);
      }
      for (size_t i = 0; i < a.size(); i++) {
        if (i != r && a[i][c] != 0) {
          uint64_t f = a[i][c];
          for (size_t j = 0; j <= n; j++) {
            a[i][j] = msub(a[i][j], mmul(f, a[r][j], p), p);
          }
        }
      }
      pivot_col.push_back((int)c);
      r++;
    }
    for (size_t i = r; i < a.size(); i++) {
      if (a[i][n] != 0) {
        return 0;
      }
    }
    for (size_t i = 0; i < pivot_col.size(); i++) {
      if (a[i][n] != 0) {
        used.push_back(facts[pivot_col[i]]);
      }
    }
    return 2;
  }

  // a = c * b for a nonzero constant c, and a is not identically zero.
  // 1 yes, 0 no, -1 undefined.
  int proportional(const Scope& s, uint64_t p, const Term& a, const Term& b) {
    std::vector<std::vector<uint64_t>> rows;
    if (!table(s, p, {a, b}, 24, rows)) {
      return -1;
    }
    uint64_t c = 0;
    bool have = false;
    for (auto& row : rows) {
      if (!have) {
        if (row[0] == 0 && row[1] == 0) {
          continue;
        }
        if (row[0] == 0 || row[1] == 0) {
          return 0;
        }
        c = mmul(row[0], minv(row[1], p), p);
        have = true;
      } else if (row[0] != mmul(c, row[1], p)) {
        return 0;
      }
    }
    return have ? 1 : 0;
  }

  // The term takes one nonzero constant value at every point.
  bool nonzero_constant(const Scope& s, uint64_t p, const Term& t) {
    std::vector<std::vector<uint64_t>> rows;
    if (!table(s, p, {t}, 24, rows)) {
      return false;
    }
    for (auto& row : rows) {
      if (row[0] == 0 || row[0] != rows[0][0]) {
        return false;
      }
    }
    return true;
  }

  bool proportional2(const Scope& s, const Term& a, const Term& b) {
    return proportional(s, P, a, b) == 1 && proportional(s, P2, a, b) == 1;
  }

  bool nonzero_constant2(const Scope& s, const Term& t) {
    return nonzero_constant(s, P, t) && nonzero_constant(s, P2, t);
  }

  // ------------------------------------------------------- facts, binds

  void add_fact(int b, Fact f) {
    BranchState& st = state(b);
    bool bound = f.kind == F_EQ && try_bind(b, f.forms[0]);
    st.facts.push_back(std::move(f));
    // A new substitution changes every fact; otherwise only the new one
    // can create a contradiction.
    check_contradiction(b, bound ? nullptr : &st.facts.back());
  }

  // "v = E" with v a lone variable not in E becomes a substitution.
  bool try_bind(int b, const Form& f) {
    for (int side = 0; side < 2; side++) {
      const Expr* v = side == 0 ? f.l : f.r;
      const Expr* def = side == 0 ? f.r : f.l;
      if (v->n[v->root].k != N_VAR) {
        continue;
      }
      const std::string& name = v->n[v->root].text;
      if (params.count(name) || exp_vars.count(name)) {
        continue;
      }
      std::set<std::string> dv;
      vars_rec(*def, def->root, dv);
      if (dv.count(name)) {
        continue;
      }
      Scope s = scope(b);
      bool clash = false;
      for (auto* bd : s.binds) {
        std::set<std::string> uv;
        vars_rec(*bd->def, bd->def->root, uv);
        clash |= bd->var == name || uv.count(name) > 0;
      }
      if (clash) {
        continue;
      }
      state(b).binds.push_back({name, def});
      return true;
    }
    return false;
  }

  // A branch whose facts force a nonzero constant to be zero, or g = 0 next
  // to g != 0, cannot happen; every claim in it holds vacuously. With
  // `added`, only pairs involving that fact are checked.
  void check_contradiction(int b, const Fact* added) {
    BranchState& st = state(b);
    if (st.contradictory) {
      return;
    }
    Scope s = scope(b);
    for (auto* f : s.facts) {
      if (f->kind != F_EQ) {
        continue;
      }
      Term t{f->forms, nullptr};
      if ((!added || f == added) && nonzero_constant2(s, t)) {
        st.contradictory = true;
        return;
      }
      for (auto* n : s.facts) {
        if (n->kind == F_NE && (!added || f == added || n == added) &&
            proportional2(s, t, Term{n->forms, nullptr})) {
          st.contradictory = true;
          return;
        }
      }
    }
  }

  void init_branch(int b) {
    br[b].ready = true;
    const ProofBranch& pb = g.branches[b];
    if (pb.parent < 0 || !branch_conds[b].empty()) {
      return;
    }
    // "Otherwise": the complement of the single sibling's condition.
    const ProofGroup& gr = g.groups[pb.group];
    if (gr.branches.size() != 2) {
      return;
    }
    int sib = gr.branches[0] == b ? gr.branches[1] : gr.branches[0];
    if (branch_conds[sib].size() != 1) {
      return;
    }
    const Statement& st = g.claims[branch_conds[sib][0]].stmt;
    if (st.kind != S_CHAIN || st.any.size() != 1 ||
        st.any[0].terms.size() != 2) {
      return;
    }
    int op = st.any[0].ops[0];
    if (op != R_EQ && op != R_NE) {
      return;
    }
    Fact f;
    f.kind = op == R_EQ ? F_NE : F_EQ;
    f.forms = {Form{&st.any[0].terms[0], &st.any[0].terms[1]}};
    f.line = pb.line;
    br[b].facts.push_back(f);
  }

  // Facts stated by one claim (a case condition or a verified claim).
  std::vector<Fact> facts_of(const Statement& st, int line) {
    std::vector<Fact> out;
    if (st.kind != S_CHAIN) {
      return out;
    }
    if (st.any.size() > 1) {
      Fact f;
      f.kind = F_OR;
      f.line = line;
      for (auto& c : st.any) {
        if (c.terms.size() != 2 || c.ops[0] != R_EQ) {
          return out;
        }
        f.forms.push_back(Form{&c.terms[0], &c.terms[1]});
      }
      out.push_back(f);
      return out;
    }
    const Chain& c = st.any[0];
    for (auto& a : chain_links(c)) {
      out.push_back(link_fact(c, a, line));
    }
    RelAtom cl;
    if (chain_closure(c, cl)) {
      out.push_back(link_fact(c, cl, line));
    }
    return out;
  }

  Fact link_fact(const Chain& c, const RelAtom& a, int line) {
    Fact f;
    f.forms = {Form{&c.terms[a.lhs], &c.terms[a.rhs]}};
    f.line = line;
    f.op = a.op;
    switch (a.op) {
      case R_EQ:
        f.kind = F_EQ;
        break;
      case R_NE:
        f.kind = F_NE;
        break;
      case R_CONG:
        f.kind = F_CONG;
        f.mod = &c.modulus;
        break;
      case R_DIV:
      case R_NDIV:
        // m | a is a ≡ 0 (mod m).
        f.kind = a.op == R_DIV ? F_CONG : F_NCONG;
        f.forms = {Form{&c.terms[a.rhs], zero}};
        f.mod = &c.terms[a.lhs];
        break;
      default:
        f.kind = F_ORD;
    }
    return f;
  }

  // ----------------------------------------------------------- tactics

  void step_size(Check& c, const Form& target, const Fact* premise) {
    if (c.tactic == T_IDENTITY) {
      c.size = ted_of(canon_rec(*target.l, target.l->root),
                      canon_rec(*target.r, target.r->root));
      return;
    }
    if (c.tactic == T_REWRITE && premise) {
      const Form& f = premise->forms[0];
      std::string t = "(= " + canon_rec(*target.l, target.l->root) + " " +
                      canon_rec(*target.r, target.r->root) + ")";
      std::string a = "(= " + canon_rec(*f.l, f.l->root) + " " +
                      canon_rec(*f.r, f.r->root) + ")";
      std::string b = "(= " + canon_rec(*f.r, f.r->root) + " " +
                      canon_rec(*f.l, f.l->root) + ")";
      int x = ted_of(t, a), y = ted_of(t, b);
      c.size = x < 0 ? y : (y < 0 ? x : std::min(x, y));
    }
  }

  // Structural factors of an expression: the expression itself, the
  // factors of a product and the base of a power with a literal exponent.
  void factors_of(const Expr& e, std::vector<const Expr*>& out) {
    out.push_back(&e);
    const Node& r = e.n[e.root];
    if (r.k == N_MUL) {
      for (int k : r.kids) {
        out.push_back(own(subexpr(e, k)));
      }
    } else if (r.k == N_POW && literal_int(e, r.kids[1])) {
      out.push_back(own(subexpr(e, r.kids[0])));
    }
  }

  void denominators_of(const Expr& e, int id, std::vector<const Expr*>& out) {
    const Node& x = e.n[id];
    if (x.k == N_DIV) {
      out.push_back(own(subexpr(e, x.kids[1])));
    }
    for (int k : x.kids) {
      denominators_of(e, k, out);
    }
  }

  bool known_nonzero(const Scope& s, const Expr* gx) {
    Term t{{}, gx};
    if (nonzero_constant2(s, t)) {
      return true;
    }
    for (auto* f : s.facts) {
      if (f->kind == F_NE && proportional2(s, t, Term{f->forms, nullptr})) {
        return true;
      }
    }
    return false;
  }

  // Multiply or divide a known equation by an expression.
  bool scale(int b, const Form& target, Check& out) {
    Scope s = scope(b);
    int seen = 0;
    for (auto it = s.facts.rbegin(); it != s.facts.rend() && seen < 20; ++it) {
      const Fact* f = *it;
      if (f->kind != F_EQ) {
        continue;
      }
      seen++;
      Term tf{f->forms, nullptr};
      // Clearing denominators, multiplying by a factor of the claim, or
      // squaring both sides (L^2 - R^2 = (L + R)(L - R)).
      std::vector<const Expr*> mult;
      mult.push_back(own(sum_of(*f->forms[0].l, *f->forms[0].r)));
      denominators_of(*f->forms[0].l, f->forms[0].l->root, mult);
      denominators_of(*f->forms[0].r, f->forms[0].r->root, mult);
      factors_of(*target.l, mult);
      factors_of(*target.r, mult);
      for (auto* m : mult) {
        if (proportional2(s, Term{{target}, nullptr}, Term{f->forms, m})) {
          out.tactic = T_MULTIPLY;
          out.from = {f->line};
          return true;
        }
      }
      std::vector<const Expr*> divs;
      factors_of(*f->forms[0].l, divs);
      factors_of(*f->forms[0].r, divs);
      for (auto* d : divs) {
        if (proportional2(s, Term{{target}, d}, tf)) {
          out.tactic = T_DIVIDE;
          out.from = {f->line};
          out.divisor = d;
          out.divisor_ok = known_nonzero(s, d);
          return true;
        }
      }
    }
    return false;
  }

  bool identically_zero(const Scope& s, const Term& t) {
    for (uint64_t p : {P, P2}) {
      std::vector<std::vector<uint64_t>> rows;
      if (!table(s, p, {t}, 24, rows)) {
        return false;
      }
      for (auto& row : rows) {
        if (row[0] != 0) {
          return false;
        }
      }
    }
    return true;
  }

  // Two equations say the same thing as written: one is a nonzero constant
  // multiple of the other in zero form, or (for identities, whose zero form
  // vanishes) their sides agree as functions, in either order.
  bool same_statement(const Form& a, const Form& b) {
    if (proportional2(raw, Term{{a}, nullptr}, Term{{b}, nullptr})) {
      return true;
    }
    auto same = [&](const Expr* x, const Expr* y) {
      return identically_zero(raw, Term{{Form{x, y}}, nullptr});
    };
    return (same(a.l, b.l) && same(a.r, b.r)) ||
           (same(a.l, b.r) && same(a.r, b.l));
  }

  // The proof states the goal (or one of its disjuncts) in branch b, or
  // every case of an exhaustive split under b does. Statements are compared
  // as written, up to term order, sides and constant factors; the engine
  // being able to derive the goal is not enough.
  // Values agree, or are opposite, at every point (both primes).
  bool same_or_negated(const Term& a, const Term& b) {
    for (uint64_t p : {P, P2}) {
      std::vector<std::vector<uint64_t>> rows;
      if (!table(raw, p, {a, b}, 24, rows)) {
        return false;
      }
      bool same = true, neg = true;
      for (auto& r : rows) {
        same = same && r[0] == r[1];
        neg = neg && r[0] == msub(0, r[1], p);
      }
      if (!same && !neg) {
        return false;
      }
    }
    return true;
  }

  // Two congruences say the same thing: same modulus, and the same
  // difference l - r up to sign.
  bool same_congruence(const Fact& a, const Fact& b) {
    int64_t ma = const_int(a.mod);
    return ma != 0 && ma == const_int(b.mod) &&
           same_or_negated(Term{a.forms, nullptr}, Term{b.forms, nullptr});
  }

  bool goal_stated(int b, const std::vector<Form>& goal) {
    if (state(b).contradictory) {
      return true;
    }
    Scope s = scope(b);
    for (auto* f : s.facts) {
      if (f->line == 0) {
        continue;  // a hypothesis, not something the proof wrote
      }
      if (f->kind == F_EQ) {
        for (auto& gf : goal) {
          if (same_statement(f->forms[0], gf)) {
            return true;
          }
        }
      } else if (f->kind == F_OR && disjunction_covers(raw, *f, goal)) {
        return true;
      } else if (goal_is_cong && f->kind == F_CONG &&
                 same_congruence(*f, goal_cong)) {
        return true;
      }
    }
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      if (g.groups[gid].parent != b) {
        continue;
      }
      bool all = true;
      for (int child : g.groups[gid].branches) {
        if (!goal_stated(child, goal)) {
          all = false;
          break;
        }
      }
      std::string why;
      if (all && exhaustive(gid, why)) {
        return true;
      }
    }
    return false;
  }

  bool exhaustive(int gid, std::string& why) {
    const ProofGroup& gr = g.groups[gid];
    int open_line = g.branches[gr.branches[0]].line;
    Scope ps = scope(gr.parent, open_line);
    // Complementary pair: g = 0 and g != 0 ("otherwise" counts).
    if (gr.branches.size() == 2) {
      int a = gr.branches[0], b = gr.branches[1];
      if (branch_conds[a].size() == 1 && branch_conds[b].empty()) {
        return true;
      }
      if (branch_conds[b].size() == 1 && branch_conds[a].empty()) {
        return true;
      }
      if (branch_conds[a].size() == 1 && branch_conds[b].size() == 1) {
        const Statement& x = g.claims[branch_conds[a][0]].stmt;
        const Statement& y = g.claims[branch_conds[b][0]].stmt;
        auto single = [](const Statement& st, int& op) {
          if (st.kind != S_CHAIN || st.any.size() != 1 ||
              st.any[0].terms.size() != 2) {
            return false;
          }
          op = st.any[0].ops[0];
          return true;
        };
        int ox, oy;
        if (single(x, ox) && single(y, oy) &&
            ((ox == R_EQ && oy == R_NE) || (ox == R_NE && oy == R_EQ))) {
          Term tx{{Form{&x.any[0].terms[0], &x.any[0].terms[1]}}, nullptr};
          Term ty{{Form{&y.any[0].terms[0], &y.any[0].terms[1]}}, nullptr};
          if (proportional2(ps, tx, ty)) {
            return true;
          }
        }
      }
    }
    // Residue split: every case is congruences ("n ≡ 1 (mod 3)"), and every
    // residue assignment allowed by the parent's facts satisfies some case.
    {
      std::vector<std::vector<Fact>> conds;
      std::vector<const Expr*> exprs;
      int64_t w = 1;
      bool residue_cases = true;
      for (int b : gr.branches) {
        conds.push_back({});
        for (int ci : branch_conds[b]) {
          for (auto& f : facts_of(g.claims[ci].stmt, g.claims[ci].line)) {
            int64_t m =
                f.kind == F_CONG || f.kind == F_NCONG ? const_int(f.mod) : 0;
            if (m == 0) {
              residue_cases = false;
              break;
            }
            w = lcm_of(w, m);
            exprs.push_back(f.forms[0].l);
            exprs.push_back(f.forms[0].r);
            conds.back().push_back(f);
          }
        }
        residue_cases = residue_cases && !conds.back().empty() && w <= 100000;
      }
      if (residue_cases) {
        std::string why2;
        int r = all_residues(
            ps, exprs, w,
            [&](const RatVals& v) {
              for (auto& cs : conds) {
                bool all = true;
                for (auto& f : cs) {
                  int64_t m = const_int(f.mod);
                  int64_t rr = residue(f.forms[0], v, m);
                  if (rr < 0) {
                    return -1;
                  }
                  all = all && (f.kind == F_CONG ? rr == 0 : rr != 0);
                }
                if (all) {
                  return 1;
                }
              }
              return 0;
            },
            why2);
        if (r == 1) {
          return true;
        }
        why = r == 0 ? "the cases miss some residues" : why2;
        return false;
      }
    }
    // Zero-product split: the case equations multiply to a known fact.
    Term prod;
    for (int b : gr.branches) {
      if (branch_conds[b].size() != 1) {
        why = "each case must start with a single condition";
        return false;
      }
      const Statement& st = g.claims[branch_conds[b][0]].stmt;
      if (st.kind != S_CHAIN || st.any.size() != 1 ||
          st.any[0].terms.size() != 2 || st.any[0].ops[0] != R_EQ) {
        why = "the cases are not equations that split a known product";
        return false;
      }
      prod.factors.push_back(Form{&st.any[0].terms[0], &st.any[0].terms[1]});
    }
    std::vector<const Fact*> used;
    if (span(ps, P, prod, used) > 0 && span(ps, P2, prod, used) > 0) {
      return true;
    }
    for (auto* f : ps.facts) {
      if (f->kind == F_OR && disjunction_covers(ps, *f, prod.factors)) {
        return true;
      }
    }
    why = "the cases do not visibly cover every possibility";
    return false;
  }

  // Every disjunct of fact f is proportional to one of the claimed forms:
  // then f implies the claimed disjunction.
  bool disjunction_covers(const Scope& s, const Fact& f,
                          const std::vector<Form>& claim) {
    for (auto& d : f.forms) {
      bool hit = false;
      for (auto& c : claim) {
        if (proportional2(s, Term{{d}, nullptr}, Term{{c}, nullptr})) {
          hit = true;
          break;
        }
      }
      if (!hit) {
        return false;
      }
    }
    return true;
  }

  // Tries every tactic for "one of these equations holds" in branch b.
  Check verify(int b, const std::vector<Form>& forms, int line) {
    Check c;
    if (state(b).contradictory) {
      c.tactic = T_CONTRADICTION;
      return c;
    }
    Scope s = scope(b);
    std::vector<const Fact*> u1, u2;
    // A single disjunct: identity, rewrite or combination.
    for (auto& f : forms) {
      Term t{{f}, nullptr};
      int r1 = span(s, P, t, u1);
      if (r1 > 0 && span(s, P2, t, u2) > 0) {
        c.tactic =
            r1 == 1 ? T_IDENTITY : (u1.size() == 1 ? T_REWRITE : T_COMBINATION);
        for (auto* x : u1) {
          c.from.push_back(x->line);
        }
        if (forms.size() == 1) {
          step_size(c, f, u1.size() == 1 ? u1[0] : nullptr);
        }
        return c;
      }
      if (over_budget) {
        return c;
      }
    }
    if (forms.size() > 1) {
      Term prod{forms, nullptr};
      int r1 = span(s, P, prod, u1);
      if (r1 > 0 && span(s, P2, prod, u2) > 0) {
        c.tactic = T_ZERO_PRODUCT;
        for (auto* x : u1) {
          c.from.push_back(x->line);
        }
        return c;
      }
      for (auto* f : s.facts) {
        if (f->kind == F_OR && disjunction_covers(s, *f, forms)) {
          c.tactic = T_FACT;
          c.from = {f->line};
          return c;
        }
      }
    } else if (scale(b, forms[0], c)) {
      return c;
    }
    // By cases: every case of an exhaustive split under b proves it.
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.parent != b || g.branches[gr.branches[0]].line >= line) {
        continue;
      }
      bool all = true;
      for (int child : gr.branches) {
        Check cc = verify(child, forms, line);
        if (cc.tactic == T_NONE || cc.tactic == T_DIVIDE) {
          all = false;
          break;
        }
      }
      if (!all) {
        continue;
      }
      std::string why;
      if (exhaustive(gid, why)) {
        c.tactic = T_CASES;
        for (int child : gr.branches) {
          c.from.push_back(g.branches[child].line);
        }
        return c;
      }
      c.cases_note = why;
    }
    return c;
  }

  // ----------------------------------------------------- counterexamples

  // Small integer points satisfying every fact of the branch at which `bad`
  // holds. Free variables range over [-r, r], smallest values first.
  template <typename F>
  bool search(int b, F bad, RatVals& found) {
    Scope s = scope(b);
    size_t k = s.free.size();
    if (k > 8) {
      return false;
    }
    static const int radius[] = {0, 20, 20, 12, 6, 3, 2, 2, 2};
    int r = radius[k];
    std::vector<std::vector<int>> pts;
    std::vector<int> cur(k, -r);
    for (;;) {
      pts.push_back(cur);
      size_t i = 0;
      while (i < k && cur[i] == r) {
        cur[i] = -r;
        i++;
      }
      if (i == k) {
        break;
      }
      cur[i]++;
    }
    auto key = [](const std::vector<int>& v) {
      int mx = 0, sum = 0, neg = 0;
      for (int x : v) {
        mx = std::max(mx, x < 0 ? -x : x);
        sum += x < 0 ? -x : x;
        neg += x < 0;
      }
      return std::make_tuple(mx, sum, neg);
    };
    std::stable_sort(pts.begin(), pts.end(),
                     [&](const std::vector<int>& a, const std::vector<int>& c) {
                       return key(a) < key(c);
                     });
    int64_t work = 0;
    for (auto& pt : pts) {
      if (work > 300000 || over_budget) {
        return false;
      }
      int64_t work0 = work;
      RatVals v;
      for (auto& p : in.params) {
        v.push_back({p.name, Rat{p.v, 1}});
      }
      for (size_t i = 0; i < k; i++) {
        v.push_back({s.free[i], Rat{pt[i], 1}});
      }
      bool ok = true;
      for (auto* bd : s.binds) {
        Rat x;
        work++;
        if (rat_eval(*bd->def, v, x) != 1) {
          ok = false;
          break;
        }
        v.push_back({bd->var, x});
      }
      for (size_t i = 0; ok && i < s.facts.size(); i++) {
        const Fact* f = s.facts[i];
        bool any = false;
        for (auto& fm : f->forms) {
          Rat a, c;
          work += 2;
          if (rat_eval(*fm.l, v, a) != 1 || rat_eval(*fm.r, v, c) != 1) {
            ok = false;
            break;
          }
          int cmp = rat_cmp(a, c);
          switch (f->kind) {
            case F_EQ:
            case F_OR:
              any |= cmp == 0;
              break;
            case F_NE:
              any |= cmp != 0;
              break;
            case F_CONG:
            case F_NCONG: {
              // An integer point: l - r must be an integer, and so must
              // the modulus.
              Rat d, m;
              int div = -1;
              if (rat_sub(a, c, d) && rat_eval(*f->mod, v, m) == 1 &&
                  d.d == 1 && m.d == 1 && m.n != 0) {
                div = (int)(d.n % m.n == 0);
              }
              if (div < 0) {
                ok = false;
              } else {
                any |= f->kind == F_CONG ? div == 1 : div == 0;
              }
              break;
            }
            default:
              any |= (f->op == R_LT && cmp < 0) ||
                     (f->op == R_LE && cmp <= 0) ||
                     (f->op == R_GT && cmp > 0) || (f->op == R_GE && cmp >= 0);
          }
        }
        ok = ok && any;
      }
      spend(work - work0);
      if (ok && bad(v)) {
        found = v;
        return true;
      }
    }
    return false;
  }

  std::string vals_json(const RatVals& v) {
    std::string o = "{";
    bool first = true;
    for (auto& p : v) {
      if (params.count(p.first)) {
        continue;
      }
      o += (first ? "" : ",") + json_quote(p.first) + ":" +
           json_quote(rat_text(p.second));
      first = false;
    }
    return o + "}";
  }

  // A point where every disjunct is defined and false.
  bool counterexample(int b, const std::vector<Form>& forms, Step& st) {
    RatVals v;
    Rat lhs, rhs;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          for (auto& f : forms) {
            Rat a, c;
            if (rat_eval(*f.l, vals, a) != 1 || rat_eval(*f.r, vals, c) != 1 ||
                rat_cmp(a, c) == 0) {
              return false;
            }
            lhs = a;
            rhs = c;
          }
          return true;
        },
        v);
    if (found) {
      st.witness = vals_json(v);
      if (forms.size() == 1) {
        st.lhs = rat_text(lhs);
        st.rhs = rat_text(rhs);
      }
    }
    return found;
  }

  // A point where the divisor is zero.
  bool divisor_zero(int b, const Expr* d, Step& st) {
    RatVals v;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          Rat x;
          return rat_eval(*d, vals, x) == 1 && x.n == 0;
        },
        v);
    if (found) {
      st.witness = vals_json(v);
    }
    return found;
  }

  // ----------------------------------------------------------- residues
  //
  // Number theory (docs/proof-engine.md, section 4b). A polynomial with
  // integer coefficients takes, modulo m, a value that depends only on the
  // residues of its variables mod m. So a congruence claim about integer
  // variables is decided exactly by trying every residue assignment that is
  // consistent with the known facts.

  // The value of e with only parameters substituted, as a positive integer;
  // 0 if it is not a nonzero integer constant.
  int64_t const_int(const Expr* e) {
    RatVals v;
    for (auto& p : in.params) {
      v.push_back({p.name, Rat{p.v, 1}});
    }
    Rat x;
    if (rat_eval(*e, v, x) != 1 || x.d != 1 || x.n == 0) {
      return 0;
    }
    return x.n < 0 ? -x.n : x.n;
  }

  static int64_t lcm_of(int64_t a, int64_t b) {
    int64_t x = a, y = b;
    while (y != 0) {
      int64_t t = x % y;
      x = y;
      y = t;
    }
    return a / x * b;
  }

  // (l - r) mod m in [0, m), or -1 if it is not an integer at this point.
  static int64_t residue(const Form& f, const RatVals& v, int64_t m) {
    Rat a, b, d;
    if (rat_eval(*f.l, v, a) != 1 || rat_eval(*f.r, v, b) != 1 ||
        !rat_sub(a, b, d) || d.d != 1) {
      return -1;
    }
    return ((d.n % m) + m) % m;
  }

  static void vars_of(const Form& f, std::set<std::string>& out) {
    vars_rec(*f.l, f.l->root, out);
    vars_rec(*f.r, f.r->root, out);
  }

  // Calls pred on every assignment of residues mod w to the integer
  // variables of `exprs` (and of the substitutions they rely on) that is
  // consistent with the scope's facts, as far as residues mod w decide them.
  // pred returns 1 (holds), 0 (fails) or -1 (cannot tell). The result is 1
  // if pred held everywhere, 0 if it failed somewhere, -1 if the question
  // cannot be decided this way (`why` says why).
  template <typename P>
  int all_residues(const Scope& s, const std::vector<const Expr*>& exprs,
                   int64_t w, P pred, std::string& why) {
    std::set<std::string> need;
    for (auto* e : exprs) {
      vars_rec(*e, e->root, need);
    }
    // A bound variable needs the variables of its definition.
    for (size_t round = 0; round <= s.binds.size(); round++) {
      for (auto it = s.binds.rbegin(); it != s.binds.rend(); ++it) {
        if (need.count((*it)->var)) {
          vars_rec(*(*it)->def, (*it)->def->root, need);
        }
      }
    }
    std::vector<std::string> free;
    for (auto& v : s.free) {
      if (!need.count(v)) {
        continue;
      }
      if (!ints.count(v)) {
        why = "congruences need integer variables; '" + v +
              "' is not known to be an integer (declare it: Let $" + v +
              " in ZZ$)";
        return -1;
      }
      free.push_back(v);
    }
    double space = 1;
    for (size_t i = 0; i < free.size(); i++) {
      space *= (double)w;
    }
    if (space > 1e6) {
      why = "too many residues to check (mod " + std::to_string(w) + ")";
      return -1;
    }

    // Facts usable mod w: equations, disjunctions of equations, and
    // congruences whose modulus divides w, over variables we enumerate.
    struct Use {
      const Fact* f;
      int64_t m;
    };

    std::vector<Use> uses;
    for (auto* f : s.facts) {
      int64_t m = w;
      if (f->kind == F_CONG || f->kind == F_NCONG) {
        m = const_int(f->mod);
        if (m == 0 || w % m != 0) {
          continue;
        }
      } else if (f->kind != F_EQ && f->kind != F_OR) {
        continue;
      }
      std::set<std::string> fv;
      for (auto& fm : f->forms) {
        vars_of(fm, fv);
      }
      bool covered = true;
      for (auto& v : fv) {
        covered = covered && (need.count(v) > 0 || params.count(v) > 0);
      }
      if (covered) {
        uses.push_back({f, m});
      }
    }
    std::vector<int64_t> cur(free.size(), 0);
    for (;;) {
      if (over_budget) {
        why = "the proof is too large to check automatically";
        return -1;
      }
      RatVals v;
      for (auto& p : in.params) {
        v.push_back({p.name, Rat{p.v, 1}});
      }
      for (size_t i = 0; i < free.size(); i++) {
        v.push_back({free[i], Rat{cur[i], 1}});
      }
      for (auto* bd : s.binds) {
        if (!need.count(bd->var)) {
          continue;
        }
        Rat x;
        spend(1);
        if (rat_eval(*bd->def, v, x) != 1 || x.d != 1) {
          why = "the substitution for '" + bd->var +
                "' is not an integer polynomial";
          return -1;
        }
        v.push_back({bd->var, x});
      }
      bool ok = true;
      for (auto& u : uses) {
        bool any = false;
        for (auto& fm : u.f->forms) {
          spend(2);
          int64_t r = residue(fm, v, u.m);
          // Not an integer here: the fact cannot rule this point out.
          any = any || r < 0 || (u.f->kind == F_NCONG ? r != 0 : r == 0);
        }
        ok = ok && any;
      }
      if (ok) {
        int r = pred(v);
        if (r < 0) {
          why = "a term is not an integer at some residue";
          return -1;
        }
        if (r == 0) {
          return 0;
        }
      }
      size_t i = 0;
      while (i < cur.size() && cur[i] == w - 1) {
        cur[i] = 0;
        i++;
      }
      if (i == cur.size()) {
        return 1;
      }
      cur[i]++;
    }
  }

  // The working modulus: m, enlarged by the moduli of known congruences so
  // they constrain the residues too, while the search stays small.
  int64_t working_modulus(const Scope& s, int64_t m, size_t nvars) {
    int64_t w = m;
    for (auto* f : s.facts) {
      if (f->kind != F_CONG && f->kind != F_NCONG) {
        continue;
      }
      int64_t fm = const_int(f->mod);
      if (fm == 0) {
        continue;
      }
      int64_t l = lcm_of(w, fm);
      double space = 1;
      for (size_t i = 0; i < nvars; i++) {
        space *= (double)l;
      }
      if (l <= 100000 && space <= 1e6) {
        w = l;
      }
    }
    return w;
  }

  // Checks l ≡ r (mod m), or l ≢ r when negated, in branch b: 1 verified,
  // 0 refuted on residues, -1 undecided (`why` says why).
  int congruence(int b, const Form& f, const Expr* mod, bool negated,
                 int64_t& m, std::string& why) {
    m = const_int(mod);
    if (m == 0) {
      why = "the modulus must be a nonzero integer constant";
      return -1;
    }
    if (state(b).contradictory) {
      return 1;
    }
    Scope s = scope(b);
    std::set<std::string> fv;
    vars_of(f, fv);
    int64_t w = working_modulus(s, m, fv.size());
    int64_t mm = m;
    return all_residues(
        s, {f.l, f.r}, w,
        [&](const RatVals& v) {
          int64_t r = residue(f, v, mm);
          if (r < 0) {
            return -1;
          }
          return (int)(negated ? r != 0 : r == 0);
        },
        why);
  }

  // An integer counterexample to a congruence claim: every fact holds, the
  // claim does not.
  bool congruence_counterexample(int b, const Form& f, int64_t m, bool negated,
                                 Step& st) {
    RatVals v;
    int64_t got = 0;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          int64_t r = residue(f, vals, m);
          if (r < 0 || (negated ? r != 0 : r == 0)) {
            return false;
          }
          got = r;
          return true;
        },
        v);
    if (found) {
      st.witness = vals_json(v);
      st.lhs = std::to_string(got);
      st.rhs = negated ? "a nonzero residue" : "0";
    }
    return found;
  }

  // A claim with congruences or divisibility. '=' links in a congruence
  // chain must hold as equations.
  void number_claim(int b, const ProofClaim& cl, Step& st) {
    const Chain& ch = cl.stmt.any[0];
    std::vector<Fact> facts = facts_of(cl.stmt, cl.line);
    for (size_t i = 0; i < ch.ops.size(); i++) {
      const Fact& lf = facts[i];
      if (lf.kind == F_EQ) {
        Check c = verify(b, {lf.forms[0]}, cl.line);
        if (c.tactic == T_NONE || c.tactic == T_DIVIDE) {
          st.link = form_text(lf.forms[0]);
          fail(b, {lf.forms[0]}, c, st);
          return;
        }
        verified(st, c);
        add_fact(b, lf);
        continue;
      }
      int64_t m = 0;
      std::string why;
      bool negated = lf.kind == F_NCONG;
      int r = congruence(b, lf.forms[0], lf.mod, negated, m, why);
      if (r == 1) {
        st.status = ST_OK;
        st.tactic = T_RESIDUES;
        st.mod = std::max(st.mod, m);
        add_fact(b, lf);
        st.proven_cong.push_back(lf);
        continue;
      }
      if (ch.ops.size() > 1) {
        st.link = form_text(lf.forms[0]) + " (mod " + std::to_string(m) + ")";
      }
      if (m > 0 && congruence_counterexample(b, lf.forms[0], m, negated, st)) {
        st.status = ST_WRONG;
        st.mod = m;
        return;
      }
      st.status = ST_REVIEW;
      st.reason = r == 0 ? "could not verify this congruence from the facts "
                           "known here"
                         : why;
      return;
    }
    for (size_t i = ch.ops.size(); i < facts.size(); i++) {
      add_fact(b, facts[i]);
    }
  }

  // "Let n = 3k + 1": a new integer k is legitimate when the branch proves
  // n ≡ 1 (mod 3). Returns true if the claim was handled this way.
  bool write_as(int b, const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_EQ) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr& v = sm.any[0].terms[side];
      const Expr& e = sm.any[0].terms[1 - side];
      if (v.n[v.root].k != N_VAR || !ints.count(v.n[v.root].text)) {
        continue;
      }
      std::set<std::string> ev;
      vars_rec(e, e.root, ev);
      std::string k;
      bool other = false;
      for (auto& x : ev) {
        if (params.count(x)) {
          continue;
        }
        if (allowed.count(x) || !k.empty()) {
          other = true;
          break;
        }
        k = x;
      }
      if (other || k.empty()) {
        continue;
      }
      // e must be c*k + d with integer constants c != 0 and d.
      auto at = [&](int64_t kv, Rat& out) {
        RatVals vals;
        for (auto& p : in.params) {
          vals.push_back({p.name, Rat{p.v, 1}});
        }
        vals.push_back({k, Rat{kv, 1}});
        return rat_eval(e, vals, out) == 1 && out.d == 1;
      };
      Rat e0, e1, e2;
      if (!at(0, e0) || !at(1, e1) || !at(2, e2) ||
          e2.n - e1.n != e1.n - e0.n || e1.n == e0.n) {
        continue;
      }
      int64_t c = e1.n - e0.n;
      ints.insert(k);
      allowed.insert(k);
      // n ≡ c*k + d (mod |c|) for every integer k is n ≡ d (mod c).
      Expr cexpr;
      ExprErr pe;
      expr_parse(std::to_string(c < 0 ? -c : c), cexpr, pe);
      const Expr* cm = own(cexpr);
      int64_t m = 0;
      std::string why;
      if (congruence(b, Form{&v, &e}, cm, false, m, why) != 1) {
        // The pattern is right but not justified here: a reviewer decides,
        // and k stays usable for the rest of the proof.
        st.status = ST_REVIEW;
        st.reason = "writes " + v.n[v.root].text + " with a new integer " + k +
                    ", but " + v.n[v.root].text + " ≡ " +
                    std::to_string(((e0.n % c) + c) % c) + " (mod " +
                    std::to_string(c < 0 ? -c : c) + ") is not shown";
        return true;
      }
      for (auto& f : facts_of(sm, cl.line)) {
        add_fact(b, f);
      }
      st.status = ST_OK;
      st.tactic = T_WRITE;
      st.mod = m;
      st.reason = "writes " + v.n[v.root].text + " with a new integer " + k;
      return true;
    }
    return false;
  }

  // ------------------------------------------------------- claim handling

  bool uses_known_vars(const Statement& stmt, std::string& bad) {
    std::set<std::string> vs;
    if (stmt.kind == S_EXPR) {
      vars_rec(stmt.expr, stmt.expr.root, vs);
    } else if (stmt.kind == S_CHAIN) {
      for (auto& c : stmt.any) {
        for (auto& t : c.terms) {
          vars_rec(t, t.root, vs);
        }
      }
    }
    for (auto& v : vs) {
      if (!allowed.count(v) && !params.count(v)) {
        bad = v;
        return false;
      }
    }
    return true;
  }

  bool exponents_ok(const Statement& stmt, std::string& err) {
    if (stmt.kind == S_EXPR) {
      return expr_check_exponents(stmt.expr, err);
    }
    for (auto& c : stmt.any) {
      for (auto& t : c.terms) {
        if (!expr_check_exponents(t, err)) {
          return false;
        }
      }
    }
    return true;
  }

  // "Let t = E" with t new: a definition.
  bool definition(const Statement& st, std::string& var) {
    if (st.kind != S_CHAIN || st.any.size() != 1 ||
        st.any[0].terms.size() != 2 || st.any[0].ops[0] != R_EQ) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr& v = st.any[0].terms[side];
      const Expr& def = st.any[0].terms[1 - side];
      if (v.n[v.root].k != N_VAR) {
        continue;
      }
      const std::string& name = v.n[v.root].text;
      std::set<std::string> dv;
      vars_rec(def, def.root, dv);
      if (allowed.count(name) || params.count(name) || dv.count(name)) {
        continue;
      }
      var = name;
      return true;
    }
    return false;
  }

  void verified(Step& st, const Check& c) {
    st.status = ST_OK;
    st.tactic = c.tactic;
    st.from = c.from;
    st.size = std::max(st.size, c.size);
  }

  // Verifies a derived (or restated) statement; on success its facts join
  // branch b. Returns the step status.
  void derive(int b, const ProofClaim& cl, Step& st) {
    const Statement& stmt = cl.stmt;
    if (stmt.kind != S_CHAIN) {
      st.status = ST_NOTE;
      return;
    }
    for (int op : stmt.any[0].ops) {
      if (op == R_CONG || op == R_DIV || op == R_NDIV) {
        number_claim(b, cl, st);
        return;
      }
    }
    // "x != 0" restating a known nonzero fact.
    if (stmt.any.size() == 1 && stmt.any[0].terms.size() == 2 &&
        stmt.any[0].ops[0] == R_NE) {
      Scope s = scope(b);
      Term t{{Form{&stmt.any[0].terms[0], &stmt.any[0].terms[1]}}, nullptr};
      for (auto* f : s.facts) {
        if (f->kind == F_NE && proportional2(s, t, Term{f->forms, nullptr})) {
          st.status = ST_OK;
          st.tactic = T_FACT;
          st.from = {f->line};
          return;
        }
      }
    }
    for (auto& ch : stmt.any) {
      for (int op : ch.ops) {
        if (op != R_EQ) {
          st.status = ST_REVIEW;
          st.reason = op == R_NE
                          ? "claims of the form A != B are not checked "
                            "automatically yet"
                          : "inequalities are not checked automatically yet";
          return;
        }
      }
    }
    if (stmt.any.size() > 1) {
      std::vector<Form> forms;
      for (auto& ch : stmt.any) {
        if (ch.terms.size() != 2) {
          st.status = ST_REVIEW;
          st.reason = "a disjunction of chains is not checked automatically";
          return;
        }
        forms.push_back(Form{&ch.terms[0], &ch.terms[1]});
      }
      Check c = verify(b, forms, cl.line);
      if (c.tactic != T_NONE && c.tactic != T_DIVIDE) {
        verified(st, c);
        for (auto& f : facts_of(stmt, cl.line)) {
          add_fact(b, f);
        }
        return;
      }
      fail(b, forms, c, st);
      return;
    }
    // A chain: every link in turn; each verified link is a fact for the next.
    const Chain& ch = stmt.any[0];
    std::vector<Fact> links = facts_of(stmt, cl.line);
    for (size_t i = 0; i < ch.ops.size(); i++) {
      Form f = links[i].forms[0];
      Check c = verify(b, {f}, cl.line);
      if (c.tactic == T_DIVIDE && !c.divisor_ok) {
        st.link = form_text(f);
        if (divisor_zero(b, c.divisor, st)) {
          st.status = ST_DOMAIN;
          st.reason = "divides by " + canon_rec(*c.divisor, c.divisor->root) +
                      ", which can be zero here";
        } else {
          st.status = ST_REVIEW;
          st.reason = "divides by " + canon_rec(*c.divisor, c.divisor->root) +
                      ", which is not shown to be nonzero";
        }
        return;
      }
      if (c.tactic == T_NONE) {
        st.link = ch.ops.size() > 1 ? form_text(f) : "";
        fail(b, {f}, c, st);
        return;
      }
      verified(st, c);
      if (in.spec.max_step > 0 && c.size > in.spec.max_step) {
        st.status = ST_REVIEW;
        st.link = ch.ops.size() > 1 ? form_text(f) : "";
        st.reason = "step too large: size " + std::to_string(c.size) +
                    ", the limit is " + std::to_string(in.spec.max_step) +
                    "; add an intermediate step";
        return;
      }
      add_fact(b, links[i]);
      st.proven.push_back(f);
    }
    for (size_t i = ch.ops.size(); i < links.size(); i++) {
      add_fact(b, links[i]);
      st.proven.push_back(links[i].forms[0]);
    }
  }

  void fail(int b, const std::vector<Form>& forms, const Check& c, Step& st) {
    if (over_budget) {
      st.status = ST_REVIEW;
      st.reason = "the proof is too large to check automatically";
      return;
    }
    if (counterexample(b, forms, st)) {
      st.status = ST_WRONG;
      return;
    }
    st.status = ST_REVIEW;
    st.reason = c.cases_note.empty()
                    ? "could not verify this step automatically"
                    : "could not verify this step: " + c.cases_note;
  }

  void handle(int ci, Step& st) {
    const ProofClaim& cl = g.claims[ci];
    int b = cl.branch;
    state(b);
    std::string bad, err;
    if (!exponents_ok(cl.stmt, err)) {
      st.status = ST_PARSE;
      st.reason = err;
      return;
    }
    if (cl.role == PR_ASSUME) {
      if (cl.stmt.kind == S_DECL || cl.stmt.kind == S_EXPR) {
        std::set<std::string> vs(cl.stmt.vars.begin(), cl.stmt.vars.end());
        if (cl.stmt.kind == S_EXPR) {
          vars_rec(cl.stmt.expr, cl.stmt.expr.root, vs);
        }
        allowed.insert(vs.begin(), vs.end());
        if (cl.stmt.set == "ZZ" || cl.stmt.set == "NN") {
          ints.insert(vs.begin(), vs.end());
        }
        st.status = ST_NOTE;
        return;
      }
      if (write_as(b, cl, st)) {
        return;
      }
      std::string var;
      if (definition(cl.stmt, var)) {
        allowed.insert(var);
        if (!uses_known_vars(cl.stmt, bad)) {
          st.status = ST_PARSE;
          st.reason = "unknown variable '" + bad + "'";
          return;
        }
        for (auto& f : facts_of(cl.stmt, cl.line)) {
          add_fact(b, f);
        }
        st.status = ST_OK;
        st.reason = "definition of " + var;
        return;
      }
    }
    if (!uses_known_vars(cl.stmt, bad)) {
      st.status = ST_PARSE;
      st.reason = "unknown variable '" + bad +
                  "'; introduce it first, for example \"Let " + bad +
                  " = ...\"";
      return;
    }
    if (cl.role == PR_CASE) {
      for (auto& f : facts_of(cl.stmt, cl.line)) {
        add_fact(b, f);
      }
      st.status = ST_CASE;
      return;
    }
    derive(b, cl, st);
    if (cl.role == PR_ASSUME && st.status != ST_OK && st.status != ST_NOTE) {
      // An assumption that does not follow from what is known.
      st.status = ST_REVIEW;
      st.reason = "assumes something the problem does not give";
      st.witness.clear();
      st.lhs.clear();
      st.rhs.clear();
    }
  }

  // ------------------------------------------------------------ the run

  bool parse_spec(const std::string& src, const char* what, Statement& st,
                  std::string& err) {
    ExprErr pe;
    if (!stmt_parse(src, st, pe)) {
      err = std::string(what) + " '" + src + "': " + pe.msg;
      return false;
    }
    return true;
  }

  // A single congruence or divisibility claim (a goal or a milestone).
  static bool is_congruence(const Statement& st) {
    return st.kind == S_CHAIN && st.any.size() == 1 &&
           st.any[0].terms.size() == 2 &&
           (st.any[0].ops[0] == R_CONG || st.any[0].ops[0] == R_DIV);
  }

  static bool equations_only(const Statement& st) {
    if (st.kind != S_CHAIN) {
      return false;
    }
    for (auto& c : st.any) {
      if (c.terms.size() != 2 || c.ops[0] != R_EQ) {
        return false;
      }
    }
    return true;
  }

  ProofCheckOut error(const std::string& msg) {
    ProofCheckOut o;
    o.verdict = "judge_error";
    o.report = "{\"engine\":\"proof/1\",\"error\":" + json_quote(msg) + "}";
    return o;
  }

  ProofCheckOut run() {
    // Problem setup.
    std::vector<Statement> hyps;
    std::string err;
    for (auto& h : in.spec.hypotheses) {
      Statement st;
      if (!parse_spec(h, "hypothesis", st, err)) {
        return error(err);
      }
      hyps.push_back(std::move(st));
    }
    Statement goal;
    if (in.spec.goal.empty()) {
      return error("the problem has no goal");
    }
    if (!parse_spec(in.spec.goal, "goal", goal, err)) {
      return error(err);
    }
    if (is_congruence(goal)) {
      goal_is_cong = true;
      goal_cong = facts_of(goal, 0)[0];
    } else if (!equations_only(goal)) {
      return error(
          "the goal must be an equation, a disjunction of equations, or a "
          "congruence");
    }
    std::vector<Statement> miles;
    for (auto& m : in.milestones) {
      Statement st;
      if (!parse_spec(m.relation, "milestone", st, err)) {
        return error(err);
      }
      if (!is_congruence(st) && (!equations_only(st) || st.any.size() != 1)) {
        return error("milestone " + std::to_string(m.ordinal) +
                     " must be a single equation or congruence");
      }
      miles.push_back(std::move(st));
    }

    proof_parse(in.text, g);
    br.assign(g.branches.size(), BranchState());
    branch_conds.assign(g.branches.size(), {});
    for (size_t i = 0; i < g.claims.size(); i++) {
      if (g.claims[i].role == PR_CASE) {
        branch_conds[g.claims[i].branch].push_back((int)i);
      }
    }

    // Every variable anywhere, and those inside symbolic exponents.
    std::set<std::string> vs;
    auto collect = [&](const Statement& st) {
      if (st.kind == S_EXPR) {
        vars_rec(st.expr, st.expr.root, vs);
        exp_vars_rec(st.expr, st.expr.root, exp_vars);
      }
      for (auto& c : st.any) {
        for (auto& t : c.terms) {
          vars_rec(t, t.root, vs);
          exp_vars_rec(t, t.root, exp_vars);
        }
      }
      vs.insert(st.vars.begin(), st.vars.end());
    };
    std::set<std::string> spec_vars;
    for (auto& h : hyps) {
      collect(h);
    }
    collect(goal);
    spec_vars = vs;
    for (auto& m : miles) {
      collect(m);
    }
    for (auto& c : g.claims) {
      collect(c.stmt);
    }
    for (auto& v : in.spec.variables) {
      vs.insert(v);
    }
    for (auto& v : vs) {
      if (!params.count(v)) {
        all_vars.push_back(v);
      }
    }
    if (in.spec.variables.empty()) {
      allowed = spec_vars;
    } else {
      allowed.insert(in.spec.variables.begin(), in.spec.variables.end());
    }
    if (in.spec.integers) {
      for (auto& v : allowed) {
        if (!params.count(v)) {
          ints.insert(v);
        }
      }
    }

    raw.free = all_vars;

    // The hypotheses are the first facts of the root branch.
    for (auto& h : hyps) {
      for (auto& f : facts_of(h, 0)) {
        add_fact(0, f);
      }
    }

    // Claims in order. The first problem decides the outcome; after a
    // review the check goes on (treating the step as accepted), after a
    // definite failure it stops.
    int parse_line = INT_MAX;
    std::string parse_msg;
    int parse_col = 0;
    for (auto& e : g.errors) {
      if (e.line < parse_line) {
        parse_line = e.line;
        parse_msg = e.msg;
        parse_col = e.col;
      }
    }
    std::vector<Step> steps;
    int first = -1;  // index into steps of the first problem
    bool stop = false;
    for (size_t i = 0; i < g.claims.size(); i++) {
      const ProofClaim& cl = g.claims[i];
      Step st;
      st.claim = (int)i;
      st.line = cl.line;
      st.col = cl.col;
      st.math = cl.math;
      st.role = cl.role;
      if (!stop && cl.line < parse_line) {
        handle((int)i, st);
        bool accepted =
            st.status == ST_REVIEW &&
            std::find(in.accepted_lines.begin(), in.accepted_lines.end(),
                      cl.line) != in.accepted_lines.end();
        if (st.status == ST_REVIEW) {
          // Accepted for the rest of the check, so later steps are judged.
          for (auto& f : facts_of(cl.stmt, cl.line)) {
            add_fact(cl.branch, f);
            if (accepted && f.kind == F_EQ) {
              st.proven.push_back(f.forms[0]);
            }
          }
        }
        if (accepted) {
          // A reviewer vouched for this step: it counts as verified.
          st.status = ST_OK;
          st.tactic = T_ACCEPTED;
          st.reason = "accepted by a reviewer";
          st.link.clear();
        }
        bool problem = st.status == ST_WRONG || st.status == ST_DOMAIN ||
                       st.status == ST_REVIEW || st.status == ST_PARSE;
        if (problem && first < 0) {
          first = (int)steps.size();
        }
        if (st.status == ST_WRONG || st.status == ST_DOMAIN ||
            st.status == ST_PARSE) {
          stop = true;
        }
      }
      steps.push_back(std::move(st));
    }

    int first_line = INT_MAX;
    std::string first_kind;
    if (first >= 0) {
      first_line = steps[first].line;
      first_kind = status_text(steps[first].status);
    }
    if (parse_line < first_line) {
      first_line = parse_line;
      first_kind = "parse";
    }

    // Goal: established at the root, directly or by cases.
    std::vector<Form> goal_forms;
    if (!goal_is_cong) {
      for (auto& c : goal.any) {
        goal_forms.push_back(Form{&c.terms[0], &c.terms[1]});
      }
    }
    bool reached = false;
    if (first_line == INT_MAX || first_kind == "review") {
      reached = goal_stated(0, goal_forms);
    }

    // Milestones: verified equations before the first problem, matched up
    // to term order, sides and constant factors.
    std::vector<std::pair<int, int>> reached_miles;  // (milestone, line)
    int points = 0;
    for (size_t m = 0; m < miles.size(); m++) {
      Form mf{&miles[m].any[0].terms[0], &miles[m].any[0].terms[1]};
      bool mcong = is_congruence(miles[m]);
      Fact mfact = facts_of(miles[m], 0)[0];
      for (auto& st : steps) {
        if (st.line >= first_line || st.status != ST_OK ||
            st.role != PR_DERIVE) {
          continue;
        }
        bool hit = false;
        for (auto& f : st.proven) {
          if (!mcong && same_statement(f, mf)) {
            hit = true;
            break;
          }
        }
        for (auto& f : st.proven_cong) {
          if (mcong && same_congruence(f, mfact)) {
            hit = true;
            break;
          }
        }
        if (hit) {
          reached_miles.push_back({(int)m, st.line});
          points += in.milestones[m].points;
          break;
        }
      }
    }
    points = std::min(points, 6);

    ProofCheckOut o;
    if (first_kind == "review") {
      o.review = true;
    } else if (first_line == INT_MAX) {
      if (reached) {
        o.verdict = "halmos";
        o.score = 7;
      } else {
        o.score = points;
        o.verdict = points > 0 ? "partial" : "unproven_goal";
      }
    } else {
      std::string kind =
          first_kind == "wrong"
              ? "wrong_answer"
              : (first_kind == "domain" ? "domain_error" : "parse_error");
      o.score = in.spec.strict ? 0 : points;
      o.verdict = o.score > 0 ? "partial" : kind;
    }
    if (over_budget && !o.review && o.verdict != "halmos") {
      o.review = true;
    }

    // Report.
    std::string r = "{\"engine\":\"proof/1\",\"scoring\":";
    r += in.spec.strict ? "\"strict\"" : "\"milestones\"";
    r += ",\"steps\":[";
    for (size_t i = 0; i < steps.size(); i++) {
      const Step& st = steps[i];
      r += i ? "," : "";
      r += "{\"line\":" + std::to_string(st.line) +
           ",\"col\":" + std::to_string(st.col) +
           ",\"math\":" + json_quote(st.math) +
           ",\"status\":" + json_quote(status_text(st.status));
      if (st.tactic != T_NONE) {
        r += ",\"tactic\":" + json_quote(tactic_text(st.tactic));
      }
      if (!st.from.empty()) {
        r += ",\"from\":[";
        for (size_t k = 0; k < st.from.size(); k++) {
          r += (k ? "," : "") + std::to_string(st.from[k]);
        }
        r += "]";
      }
      if (st.size >= 0) {
        r += ",\"size\":" + std::to_string(st.size);
      }
      if (st.mod > 0) {
        r += ",\"mod\":" + std::to_string(st.mod);
      }
      if (!st.link.empty()) {
        r += ",\"link\":" + json_quote(st.link);
      }
      if (!st.witness.empty()) {
        r += ",\"witness\":" + st.witness;
      }
      if (!st.lhs.empty()) {
        r +=
            ",\"lhs\":" + json_quote(st.lhs) + ",\"rhs\":" + json_quote(st.rhs);
      }
      if (!st.reason.empty()) {
        r += ",\"reason\":" + json_quote(st.reason);
      }
      r += "}";
    }
    r += "],\"first_issue\":";
    if (first_line == INT_MAX) {
      r += "null";
    } else {
      r += "{\"line\":" + std::to_string(first_line) +
           ",\"kind\":" + json_quote(first_kind);
      if (first_kind == "parse" && parse_line == first_line) {
        r += ",\"col\":" + std::to_string(parse_col) +
             ",\"reason\":" + json_quote(parse_msg);
      }
      r += "}";
    }
    r += ",\"milestones\":[";
    for (size_t i = 0; i < reached_miles.size(); i++) {
      const ProofMilestone& m = in.milestones[reached_miles[i].first];
      r += i ? "," : "";
      r += "{\"ordinal\":" + std::to_string(m.ordinal) +
           ",\"line\":" + std::to_string(reached_miles[i].second) +
           ",\"points\":" + std::to_string(m.points) + "}";
    }
    r += "],\"goal\":{\"reached\":";
    r += reached ? "true" : "false";
    r += "},\"evaluations\":" + std::to_string(evals);
    if (over_budget) {
      r += ",\"budget_exhausted\":true";
    }
    o.report = r + "}";
    return o;
  }
};

}  // namespace

bool proof_spec_from_json(const std::string& json, ProofSpec& s,
                          std::string& err) {
  JVal v;
  if (!json_parse(json, v, err)) {
    return false;
  }
  if (v.t != J_OBJ) {
    err = "proof spec is not an object";
    return false;
  }
  auto strings = [&](const char* key, std::vector<std::string>& out) {
    const JVal* a = json_get(v, key);
    if (!a) {
      return true;
    }
    if (a->t != J_ARR) {
      err = std::string("proof spec '") + key + "' is not an array";
      return false;
    }
    for (auto& x : a->arr) {
      if (x.t != J_STR) {
        err = std::string("proof spec '") + key + "' must hold strings";
        return false;
      }
      out.push_back(x.s);
    }
    return true;
  };
  if (!strings("variables", s.variables) ||
      !strings("hypotheses", s.hypotheses)) {
    return false;
  }
  const JVal* goal = json_get(v, "goal");
  if (!goal || goal->t != J_STR) {
    err = "proof spec has no goal";
    return false;
  }
  s.goal = goal->s;
  const JVal* domain = json_get(v, "domain");
  if (domain) {
    if (domain->t != J_STR || (domain->s != "integer" && domain->s != "real")) {
      err = "proof spec 'domain' must be \"integer\" or \"real\"";
      return false;
    }
    s.integers = domain->s == "integer";
  }
  return true;
}

ProofCheckOut proof_check(const ProofCheckIn& in) {
  Checker c(in);
  return c.run();
}

}  // namespace hm
