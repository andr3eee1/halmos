#include "proof_check.h"

#include <algorithm>
#include <climits>
#include <deque>
#include <set>
#include <tuple>

#include "expr.h"
#include "field.h"
#include "json.h"
#include "lp.h"
#include "poly.h"
#include "proof_parse.h"
#include "rat.h"
#include "ted.h"

namespace hm {

namespace {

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
  T_SUM,
  T_PRODUCT,
  T_SQUARES,
};

const char* tactic_text(int t) {
  static const char* n[] = {
      "none",     "identity",      "rewrite",      "combination",
      "multiply", "divide",        "zero_product", "fact",
      "cases",    "contradiction", "accepted",     "residues",
      "write_as", "sum",           "product",      "squares"};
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
  std::vector<Fact> proven_ord;   // inequalities established by this step
  std::string cert;               // inequalities: the positivity certificate
  int terms = -1;                 // inequalities: its nonlinear terms
};

// ------------------------------------------------------- exact arithmetic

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
  // A goal that is an inequality.
  bool goal_is_ord = false;
  Fact goal_ord;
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
    // Inequalities that cannot hold together ("x > 1" in a case "x < 0").
    if ((!added || added->kind == F_ORD) && order_contradiction(b)) {
      st.contradictory = true;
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
    Fact f;
    f.forms = {Form{&st.any[0].terms[0], &st.any[0].terms[1]}};
    f.line = pb.line;
    switch (op) {
      case R_EQ:
      case R_NE:
        f.kind = op == R_EQ ? F_NE : F_EQ;
        break;
      case R_LT:
      case R_LE:
      case R_GT:
      case R_GE:
        // The complement: not (a < b) is a >= b, and so on.
        f.kind = F_ORD;
        f.op = op == R_LT ? R_GE
                          : (op == R_LE ? R_GT : (op == R_GT ? R_LE : R_LT));
        break;
      default:
        return;
    }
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
      } else if (goal_is_ord && f->kind == F_ORD && same_order(*f, goal_ord)) {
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
    // Sign split: each case relates the same two sides (up to a constant
    // factor), and together the cases cover <, = and >.
    {
      std::map<int, Poly> sub = param_sub();
      Poly base;
      bool have = false;
      int cover = 0;  // bit 0: negative, bit 1: zero, bit 2: positive
      for (int b : gr.branches) {
        if (branch_conds[b].size() != 1) {
          cover = -1;
          break;
        }
        const Statement& st = g.claims[branch_conds[b][0]].stmt;
        if (st.kind != S_CHAIN || st.any.size() != 1 ||
            st.any[0].terms.size() != 2 || st.any[0].ops[0] > R_GE) {
          cover = -1;
          break;
        }
        Poly p;
        if (!form_poly(Form{&st.any[0].terms[0], &st.any[0].terms[1]}, sub,
                       false, p) ||
            poly_is_zero(p)) {
          cover = -1;
          break;
        }
        if (!have) {
          base = p;
          have = true;
        }
        auto lead = base.t.begin();
        auto it = p.t.find(lead->first);
        Rat c;
        Poly scaled;
        if (it == p.t.end() || !rat_div(it->second, lead->second, c) ||
            !poly_scale(base, c, scaled) || !poly_equal(scaled, p)) {
          cover = -1;
          break;
        }
        // =, !=, <, <=, >, >= as sets of signs of l - r.
        static const int signs[] = {2, 5, 1, 3, 4, 6};
        int m = signs[st.any[0].ops[0]];
        if (c.n < 0) {
          m = ((m & 1) << 2) | (m & 2) | ((m & 4) >> 2);
        }
        cover |= m;
      }
      if (cover == 7) {
        return true;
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

  // Small points satisfying every fact of the branch at which `bad` holds.
  // Free variables range over [-r, r] / den, smallest values first.
  template <typename F>
  bool search(int b, F bad, RatVals& found, int den = 1) {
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
        Rat x;
        rat_make(pt[i], den, x);
        v.push_back({s.free[i], x});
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

  // -------------------------------------------------------- inequalities
  //
  // Inequalities (docs/proof-engine.md, section 4c). Where the known facts
  // hold, t >= 0 follows if t is, as a polynomial, a nonnegative combination
  // of the facts g >= 0, products of two facts, squares, facts times
  // squares and a constant. Such a certificate is found with an exact LP, so
  // every verified step comes with an identity a person can check; t > 0
  // also needs a positive weight on something strictly positive.

  PolyVars pv;

  // A scope as polynomials: binds and equations that are linear in one
  // variable become substitutions; other equations stay as polynomials = 0.
  struct PolyScope {
    std::map<int, Poly> sub;
    std::vector<std::pair<Poly, int>> eqs;  // (polynomial, line)
  };

  enum ColKind { C_CONST, C_FACT, C_EQ, C_PRODUCT, C_SQUARE, C_FACT_SQUARE };

  // One candidate term of a certificate: a polynomial known to be >= 0 (or
  // > 0 when strict), or an equation's polynomial with either sign.
  struct Col {
    Poly p;
    int kind = C_CONST;
    bool strict = false;
    std::string label;
    std::vector<int> lines;
  };

  struct Cert {
    int tactic = T_NONE;
    std::string text;
    int terms = 0;
    std::vector<int> from;
    std::string why;
  };

  // An ordered fact as "l - r >= 0" (or > 0 when strict).
  static bool oriented(const Fact& f, Form& out, bool& strict) {
    if (f.kind != F_ORD) {
      return false;
    }
    const Form& x = f.forms[0];
    bool flip = f.op == R_LT || f.op == R_LE;
    out = flip ? Form{x.r, x.l} : x;
    strict = f.op == R_LT || f.op == R_GT;
    return true;
  }

  std::map<int, Poly> param_sub() {
    std::map<int, Poly> sub;
    for (auto& p : in.params) {
      sub[pv.id(p.name)] = poly_const(Rat{p.v, 1});
    }
    return sub;
  }

  // Distinct denominator factors with their multiplicities.
  static std::vector<std::pair<Poly, int>> grouped(const std::vector<Poly>& d) {
    std::vector<std::pair<Poly, int>> out;
    for (auto& f : d) {
      bool hit = false;
      for (auto& g : out) {
        if (poly_equal(g.first, f)) {
          g.second++;
          hit = true;
          break;
        }
      }
      if (!hit) {
        out.push_back({f, 1});
      }
    }
    return out;
  }

  // l - r as a polynomial with the same sign wherever l - r is defined: the
  // numerator times the denominator factors of odd multiplicity. With
  // numerator_only, just the numerator (enough for "l - r = 0").
  bool form_poly(const Form& f, const std::map<int, Poly>& sub,
                 bool numerator_only, Poly& out) {
    RatFun a, c, d;
    if (!ratfun_of(*f.l, pv, sub, a) || !ratfun_of(*f.r, pv, sub, c) ||
        !ratfun_sub(a, c, d)) {
      return false;
    }
    out = d.num;
    if (numerator_only) {
      return true;
    }
    for (auto& gf : grouped(d.den)) {
      if (gf.second % 2 == 1 && !poly_mul(out, gf.first, out)) {
        return false;
      }
    }
    return true;
  }

  // A variable that occurs in h only as c*v, with c a nonzero constant.
  static int linear_var(const Poly& h, Rat& c) {
    for (int v : poly_vars(h)) {
      bool ok = true;
      Rat cv{0, 1};
      for (auto& kv : h.t) {
        for (auto& ve : kv.first) {
          if (ve.first != v) {
            continue;
          }
          if (kv.first.size() != 1 || ve.second != 1) {
            ok = false;
          } else {
            cv = kv.second;
          }
        }
      }
      if (ok && cv.n != 0) {
        c = cv;
        return v;
      }
    }
    return -1;
  }

  void poly_scope(const Scope& s, PolyScope& ps) {
    ps.sub = param_sub();
    for (auto* bd : s.binds) {
      RatFun rf;
      // A definition with a denominator stays an equation below.
      if (ratfun_of(*bd->def, pv, ps.sub, rf) && rf.den.empty()) {
        ps.sub[pv.id(bd->var)] = rf.num;
      }
    }
    for (auto* f : s.facts) {
      Poly h;
      if (f->kind != F_EQ || !form_poly(f->forms[0], ps.sub, true, h) ||
          poly_is_zero(h)) {
        continue;
      }
      Rat c;
      int v = linear_var(h, c);
      Poly cv, def;
      Rat inv;
      if (v >= 0 && rat_div(Rat{-1, 1}, c, inv) &&
          poly_scale(poly_var(v), c, cv) && poly_sub(h, cv, def) &&
          poly_scale(def, inv, def)) {
        std::map<int, Poly> one{{v, def}};
        bool ok = true;
        std::map<int, Poly> sub2 = ps.sub;
        for (auto& kv : sub2) {
          ok = ok && poly_subst(kv.second, one, kv.second);
        }
        std::vector<std::pair<Poly, int>> eqs2 = ps.eqs;
        for (auto& e : eqs2) {
          ok = ok && poly_subst(e.first, one, e.first);
        }
        if (ok) {
          sub2[v] = def;
          ps.sub = std::move(sub2);
          ps.eqs = std::move(eqs2);
          continue;
        }
      }
      ps.eqs.push_back({h, f->line});
    }
    std::vector<std::pair<Poly, int>> keep;
    for (auto& e : ps.eqs) {
      if (!poly_is_zero(e.first)) {
        keep.push_back(e);
      }
    }
    ps.eqs = std::move(keep);
  }

  std::string paren(const Poly& p) {
    std::string s = poly_text(p, pv);
    bool simple = p.t.size() == 1 && p.t.begin()->second.n == 1 &&
                  p.t.begin()->second.d == 1;
    return simple ? s : "(" + s + ")";
  }

  // Two factors of a product label: "(a - b)(c)", "x·y^2".
  static std::string joined(const std::string& a, const std::string& b) {
    bool tight = a.empty() || b.empty() || a.back() == ')' || b[0] == '(';
    return a + (tight ? "" : "·") + b;
  }

  std::string square_label(const Poly& b0) {
    // (b - a)^2 reads better than (-a + b)^2.
    Poly base = b0;
    if (poly_text(b0, pv)[0] == '-') {
      poly_scale(b0, Rat{-1, 1}, base);
    }
    std::string s = poly_text(base, pv);
    bool name = base.t.size() == 1 && base.t.begin()->first.size() == 1 &&
                base.t.begin()->first[0].second == 1 &&
                base.t.begin()->second.n == 1 && base.t.begin()->second.d == 1;
    return (name ? s : "(" + s + ")") + "^2";
  }

  bool all_integer_vars(const Poly& p) {
    for (int v : poly_vars(p)) {
      if (!ints.count(pv.names[v])) {
        return false;
      }
    }
    return true;
  }

  // The ordered facts of the scope (the most recent 12) as columns. Over
  // the integers, g > 0 with integer coefficients is g - 1 >= 0.
  std::vector<Col> fact_cols(const Scope& s, const PolyScope& ps) {
    std::vector<Col> out;
    for (auto it = s.facts.rbegin(); it != s.facts.rend() && out.size() < 12;
         ++it) {
      Form f;
      bool strict = false;
      Col c;
      if (!oriented(**it, f, strict) || !form_poly(f, ps.sub, false, c.p) ||
          poly_is_zero(c.p)) {
        continue;
      }
      Rat k;
      if (poly_constant(c.p, k) && k.n > 0) {
        continue;  // "3 > 0" adds nothing
      }
      c.kind = C_FACT;
      c.strict = strict;
      c.lines = {(*it)->line};
      if (strict && poly_integral(c.p) && all_integer_vars(c.p) &&
          poly_sub(c.p, poly_const(Rat{1, 1}), c.p)) {
        c.strict = false;
      }
      bool dup = false;
      for (auto& o : out) {
        dup = dup || (poly_equal(o.p, c.p) && o.strict == c.strict);
      }
      if (dup) {
        continue;
      }
      c.label = paren(c.p);
      out.push_back(std::move(c));
    }
    std::reverse(out.begin(), out.end());
    return out;
  }

  static bool same_up_to_sign(const Poly& a, const Poly& b) {
    Poly n;
    return poly_equal(a, b) ||
           (poly_scale(b, Rat{-1, 1}, n) && poly_equal(a, n));
  }

  void add_base(std::vector<Poly>& bases, const Poly& p) {
    Rat k;
    if (poly_constant(p, k) || bases.size() >= 200) {
      return;
    }
    for (auto& b : bases) {
      if (same_up_to_sign(b, p)) {
        return;
      }
    }
    bases.push_back(p);
  }

  // Bases of the even powers written in an expression: (a - b)^2 gives
  // a - b, x^4 gives x^2.
  void written_squares(const Expr& e, int id, const PolyScope& ps,
                       std::vector<Poly>& out) {
    const Node& x = e.n[id];
    if (x.k == N_POW && e.n[x.kids[1]].k == N_NUM &&
        literal_int(e, x.kids[1])) {
      const std::string& k = e.n[x.kids[1]].text;
      int n = k.size() <= 2 ? std::stoi(k) : 0;
      RatFun rf;
      Poly p;
      if (n > 0 && n % 2 == 0 &&
          ratfun_of(subexpr(e, x.kids[0]), pv, ps.sub, rf) && rf.den.empty() &&
          poly_pow(rf.num, n / 2, p)) {
        add_base(out, p);
      }
    }
    for (int k : x.kids) {
      written_squares(e, k, ps, out);
    }
  }

  // The monomials of degree `left` in vars[i..], exponent of vars[i] at most
  // cap[i]. Stops past 32.
  static void monos_of_degree(const std::vector<int>& vars,
                              const std::vector<int>& cap, size_t i, int left,
                              Mono& cur, std::vector<Mono>& out) {
    if (out.size() > 32) {
      return;
    }
    if (i == vars.size()) {
      if (left == 0) {
        out.push_back(cur);
      }
      return;
    }
    for (int e = std::min(left, cap[i]); e >= 0; e--) {
      if (e > 0) {
        cur.push_back({vars[i], e});
      }
      monos_of_degree(vars, cap, i + 1, left - e, cur, out);
      if (e > 0) {
        cur.pop_back();
      }
    }
  }

  // p as c2 * v^2 + c1 * v + c0 with c2 != 0 (c2, c1 free of v).
  static bool quadratic_in(const Poly& p, int v, Poly& c2, Poly& c1) {
    c2 = Poly{};
    c1 = Poly{};
    for (auto& kv : p.t) {
      Mono rest;
      int e = 0;
      for (auto& ve : kv.first) {
        if (ve.first == v) {
          e = ve.second;
        } else {
          rest.push_back(ve);
        }
      }
      if (e > 2) {
        return false;
      }
      if (e == 2) {
        c2.t[rest] = kv.second;
      } else if (e == 1) {
        c1.t[rest] = kv.second;
      }
    }
    return !c2.t.empty();
  }

  // Exact LP: t = sum of x_j * cols[j] with x >= 0, and for strict claims a
  // positive weight on a strict column.
  bool lp_cert(const Poly& t, bool strict, const std::vector<Col>& cols,
               Cert& out) {
    if (over_budget) {
      return false;
    }
    std::map<Mono, int> rows;
    auto row_of = [&](const Mono& m) {
      auto it = rows.find(m);
      if (it != rows.end()) {
        return it->second;
      }
      int k = (int)rows.size();
      rows.emplace(m, k);
      return k;
    };
    for (auto& kv : t.t) {
      row_of(kv.first);
    }
    for (auto& c : cols) {
      for (auto& kv : c.p.t) {
        row_of(kv.first);
      }
    }
    if (rows.size() > 300 || cols.empty()) {
      return false;
    }
    std::vector<std::vector<Rat>> a(rows.size(),
                                    std::vector<Rat>(cols.size(), Rat{0, 1}));
    std::vector<Rat> rhs(rows.size(), Rat{0, 1});
    for (size_t j = 0; j < cols.size(); j++) {
      for (auto& kv : cols[j].p.t) {
        a[rows[kv.first]][j] = kv.second;
      }
    }
    for (auto& kv : t.t) {
      rhs[rows[kv.first]] = kv.second;
    }
    std::vector<Rat> obj;
    if (strict) {
      obj.assign(cols.size(), Rat{0, 1});
      for (size_t j = 0; j < cols.size(); j++) {
        obj[j] = Rat{cols[j].strict ? 1 : 0, 1};
      }
    }
    LpOut lo;
    int64_t work = 0;
    int64_t left = (in.budget - evals) * 4;
    int r = lp_solve(a, rhs, obj, lo, work, std::min<int64_t>(left, 8000000));
    spend(work / 4 + 1);
    if (r != 1 || (strict && !lo.unbounded && lo.obj.n <= 0)) {
      return false;
    }
    out = Cert{};
    bool product = false, squares = false;
    std::string sum;
    std::set<int> from;
    for (size_t j = 0; j < cols.size(); j++) {
      Rat x = lo.x[j];
      if (x.n == 0) {
        continue;
      }
      const Col& c = cols[j];
      product = product || c.kind == C_PRODUCT;
      squares = squares || c.kind == C_SQUARE || c.kind == C_FACT_SQUARE;
      if (c.kind == C_PRODUCT || c.kind == C_SQUARE ||
          c.kind == C_FACT_SQUARE) {
        out.terms++;
      }
      from.insert(c.lines.begin(), c.lines.end());
      bool one = x.n == 1 && x.d == 1;
      std::string label = c.label;
      bool minus = c.kind == C_EQ && !label.empty() && label[0] == '-';
      if (minus) {
        label = label.substr(1);
      }
      std::string term = c.kind == C_CONST
                             ? rat_text(x)
                             : (one ? label : rat_text(x) + " " + label);
      if (sum.empty()) {
        sum = minus ? "-" + term : term;
      } else {
        sum += (minus ? " - " : " + ") + term;
      }
    }
    out.tactic = squares ? T_SQUARES : (product ? T_PRODUCT : T_SUM);
    out.text = poly_text(t, pv) + " = " + (sum.empty() ? "0" : sum);
    out.from.assign(from.begin(), from.end());
    return true;
  }

  // The written squares of the claim and of the scope's facts.
  std::vector<Poly> scope_squares(const Scope& s, const PolyScope& ps,
                                  const std::vector<const Expr*>& claim) {
    std::vector<Poly> bases;
    for (auto* e : claim) {
      written_squares(*e, e->root, ps, bases);
    }
    for (auto* f : s.facts) {
      if (f->kind == F_ORD || f->kind == F_NE) {
        for (auto& fm : f->forms) {
          written_squares(*fm.l, fm.l->root, ps, bases);
          written_squares(*fm.r, fm.r->root, ps, bases);
        }
      }
    }
    return bases;
  }

  // Tries certificates with growing families of terms: facts (sum), then
  // products of facts, then squares. stages: how many families to try.
  bool staged(const Poly& t, bool strict, int stages, const Scope& s,
              const PolyScope& ps, const std::vector<Col>& facts,
              const std::vector<const Expr*>& claim, Cert& out) {
    int maxdeg = std::max(poly_degree(t), 2);
    std::vector<Col> cols;
    Col one;
    one.p = poly_const(Rat{1, 1});
    one.strict = true;
    cols.push_back(one);
    for (auto& f : facts) {
      if (poly_degree(f.p) <= maxdeg) {
        cols.push_back(f);
      }
    }
    std::set<int> tv;
    for (int v : poly_vars(t)) {
      tv.insert(v);
    }
    for (auto& e : ps.eqs) {
      for (int sign : {1, -1}) {
        Col c;
        c.kind = C_EQ;
        c.lines = {e.second};
        if (poly_degree(e.first) <= maxdeg &&
            poly_scale(e.first, Rat{sign, 1}, c.p)) {
          c.label = (sign < 0 ? "-" : "") + paren(e.first);
          cols.push_back(c);
        }
      }
    }
    if (lp_cert(t, strict, cols, out)) {
      return true;
    }
    if (stages < 2 || over_budget) {
      return false;
    }
    // Products: facts with facts, equations with variables.
    for (size_t i = 0; i < facts.size(); i++) {
      for (size_t j = i; j < facts.size(); j++) {
        Col c;
        c.kind = C_PRODUCT;
        if (poly_degree(facts[i].p) + poly_degree(facts[j].p) > maxdeg ||
            !poly_mul(facts[i].p, facts[j].p, c.p)) {
          continue;
        }
        c.strict = facts[i].strict && facts[j].strict;
        c.lines = facts[i].lines;
        c.lines.insert(c.lines.end(), facts[j].lines.begin(),
                       facts[j].lines.end());
        c.label = i == j ? "(" + poly_text(facts[i].p, pv) + ")^2"
                         : joined(facts[i].label, facts[j].label);
        cols.push_back(c);
      }
    }
    for (auto& e : ps.eqs) {
      for (int v : poly_vars(t)) {
        for (int sign : {1, -1}) {
          Col c;
          c.kind = C_EQ;
          c.lines = {e.second};
          Poly m;
          if (poly_degree(e.first) + 1 <= maxdeg &&
              poly_mul(e.first, poly_var(v), m) &&
              poly_scale(m, Rat{sign, 1}, c.p)) {
            c.label =
                (sign < 0 ? "-" : "") + joined(paren(e.first), pv.names[v]);
            cols.push_back(c);
          }
        }
      }
    }
    if (lp_cert(t, strict, cols, out)) {
      return true;
    }
    if (stages < 3 || over_budget) {
      return false;
    }
    // Squares: written ones, the variables and their sums and differences,
    // and binomials of the monomials whose squares occur in t.
    std::vector<Poly> bases = scope_squares(s, ps, claim);
    std::vector<Poly> nonzero;
    for (auto* f : s.facts) {
      Poly p;
      if (f->kind == F_NE && form_poly(f->forms[0], ps.sub, true, p)) {
        nonzero.push_back(p);
        add_base(bases, p);
      }
    }
    // A strict fact g > 0 also says g != 0, so g^2 > 0.
    for (auto& f : facts) {
      if (f.strict) {
        nonzero.push_back(f.p);
      }
    }
    std::vector<int> vars(tv.begin(), tv.end());
    if (vars.size() <= 6) {
      for (size_t i = 0; i < vars.size(); i++) {
        add_base(bases, poly_var(vars[i]));
        for (size_t j = i + 1; j < vars.size(); j++) {
          Poly d, e;
          if (poly_sub(poly_var(vars[i]), poly_var(vars[j]), d) &&
              poly_add(poly_var(vars[i]), poly_var(vars[j]), e)) {
            add_base(bases, d);
            add_base(bases, e);
          }
        }
      }
    }
    // A half-degree monomial basis: the m with m^2 in t, and when t has even
    // degree 2k, every monomial of degree k (of degree at most k when t is
    // not homogeneous) within half of t's exponents.
    // Squares of m, m_i - m_j and m_i + m_j then cover every diagonally
    // dominant sum of squares over that basis.
    std::vector<Mono> half;
    std::map<int, int> maxexp;
    for (auto& kv : t.t) {
      bool even = !kv.first.empty();
      for (auto& ve : kv.first) {
        even = even && ve.second % 2 == 0;
        maxexp[ve.first] = std::max(maxexp[ve.first], ve.second);
      }
      if (even) {
        Mono h = kv.first;
        for (auto& ve : h) {
          ve.second /= 2;
        }
        half.push_back(h);
      }
    }
    int deg = poly_degree(t);
    bool homogeneous = true;
    for (auto& kv : t.t) {
      homogeneous = homogeneous && mono_degree(kv.first) == deg;
    }
    if (deg % 2 == 0 && vars.size() <= 6) {
      std::vector<int> cap;
      for (int v : vars) {
        cap.push_back(maxexp[v] / 2);
      }
      // Not homogeneous: every degree up to k, the constant 1 included.
      std::vector<Mono> more;
      for (int k = homogeneous ? deg / 2 : 0; k <= deg / 2; k++) {
        Mono cur;
        monos_of_degree(vars, cap, 0, k, cur, more);
      }
      if (more.size() <= 16) {
        for (auto& m : more) {
          if (std::find(half.begin(), half.end(), m) == half.end()) {
            half.push_back(m);
          }
        }
      }
    }
    if (half.size() <= 18) {
      for (size_t i = 0; i < half.size(); i++) {
        Poly pi;
        pi.t[half[i]] = Rat{1, 1};
        add_base(bases, pi);
        for (size_t j = i + 1; j < half.size(); j++) {
          Poly pj, d, e;
          pj.t[half[j]] = Rat{1, 1};
          if (poly_sub(pi, pj, d) && poly_add(pi, pj, e)) {
            add_base(bases, d);
            add_base(bases, e);
          }
        }
      }
    }
    // Completing the square one variable at a time (Lagrange's method), from
    // each starting variable: a nonnegative quadratic form becomes a sum of
    // these squares.
    for (size_t first = 0; first < vars.size() && first < 6; first++) {
      std::vector<int> order = vars;
      std::rotate(order.begin(), order.begin() + first, order.end());
      Poly rem = t;
      for (int v : order) {
        Poly c2, c1, h, base, sq;
        Rat a, inv;
        if (!quadratic_in(rem, v, c2, c1) || !poly_constant(c2, a) ||
            a.n <= 0 || !rat_div(Rat{1, 2}, a, inv) ||
            !poly_scale(c1, inv, h) || !poly_add(poly_var(v), h, base) ||
            !poly_mul(base, base, sq) || !poly_scale(sq, a, sq) ||
            !poly_sub(rem, sq, rem)) {
          continue;
        }
        add_base(bases, base);
      }
    }
    for (auto& base : bases) {
      Col c;
      c.kind = C_SQUARE;
      if (2 * poly_degree(base) > maxdeg || !poly_mul(base, base, c.p)) {
        continue;
      }
      for (auto& nz : nonzero) {
        c.strict = c.strict || same_up_to_sign(nz, base);
      }
      c.label = square_label(base);
      cols.push_back(c);
    }
    for (auto& f : facts) {
      for (auto& base : bases) {
        Col c;
        Poly sq;
        if (cols.size() >= 900 ||
            poly_degree(f.p) + 2 * poly_degree(base) > maxdeg ||
            !poly_mul(base, base, sq) || !poly_mul(f.p, sq, c.p)) {
          continue;
        }
        c.kind = C_FACT_SQUARE;
        c.lines = f.lines;
        c.label = joined(f.label, square_label(base));
        for (auto& nz : nonzero) {
          c.strict = c.strict || (f.strict && same_up_to_sign(nz, base));
        }
        cols.push_back(c);
      }
    }
    return lp_cert(t, strict, cols, out);
  }

  // The claim l - r >= 0 as a polynomial with the same sign where the claim
  // is defined. Denominator factors of known sign are divided out.
  bool claim_poly(const Form& f, const Scope& s, const PolyScope& ps,
                  const std::vector<Col>& facts, Poly& out) {
    RatFun a, c, d;
    if (!ratfun_of(*f.l, pv, ps.sub, a) || !ratfun_of(*f.r, pv, ps.sub, c) ||
        !ratfun_sub(a, c, d)) {
      return false;
    }
    out = d.num;
    for (auto& gf : grouped(d.den)) {
      if (gf.second % 2 == 0) {
        continue;  // an even power is positive where it is defined
      }
      Cert ignored;
      Poly neg;
      if (staged(gf.first, false, 1, s, ps, facts, {}, ignored)) {
        continue;  // >= 0 and nonzero where the claim is defined
      }
      if (poly_scale(gf.first, Rat{-1, 1}, neg) &&
          staged(neg, false, 1, s, ps, facts, {}, ignored)) {
        if (!poly_scale(out, Rat{-1, 1}, out)) {
          return false;
        }
        continue;
      }
      if (!poly_mul(out, gf.first, out)) {
        return false;
      }
    }
    return true;
  }

  static int tactic_rank(int t) {
    return t == T_SQUARES ? 3 : (t == T_PRODUCT ? 2 : (t == T_SUM ? 1 : 4));
  }

  // Verifies "claim" (an ordered fact) in branch b.
  Cert prove_order(int b, const Fact& claim, int line) {
    Cert out;
    if (state(b).contradictory) {
      out.tactic = T_CONTRADICTION;
      return out;
    }
    Form f;
    bool strict = false;
    oriented(claim, f, strict);
    Scope s = scope(b);
    PolyScope ps;
    poly_scope(s, ps);
    std::vector<Col> facts = fact_cols(s, ps);
    Poly t;
    if (!claim_poly(f, s, ps, facts, t)) {
      out.why = "this inequality is too large to check automatically";
      return out;
    }
    Rat k;
    if (poly_constant(t, k) && (k.n > 0 || (k.n == 0 && !strict))) {
      out.tactic = T_SUM;
      out.text = poly_text(t, pv) + (k.n > 0 ? " > 0" : " = 0");
      return out;
    }
    if (staged(t, strict, 3, s, ps, facts, {f.l, f.r}, out)) {
      return out;
    }
    if (over_budget) {
      return Cert{};
    }
    // By cases: every case of an exhaustive split under b proves it.
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.parent != b || g.branches[gr.branches[0]].line >= line) {
        continue;
      }
      bool all = true;
      for (int child : gr.branches) {
        if (prove_order(child, claim, line).tactic == T_NONE) {
          all = false;
          break;
        }
      }
      std::string why;
      if (all && exhaustive(gid, why)) {
        out = Cert{};
        out.tactic = T_CASES;
        for (int child : gr.branches) {
          out.from.push_back(g.branches[child].line);
        }
        return out;
      }
      if (all) {
        out.why = "could not verify this inequality: " + why;
      }
    }
    return out;
  }

  // Ordered facts that force -1 >= 0: the branch cannot happen.
  bool order_contradiction(int b) {
    Scope s = scope(b);
    bool any = false;
    for (auto* f : s.facts) {
      any = any || f->kind == F_ORD;
    }
    if (!any) {
      return false;
    }
    PolyScope ps;
    poly_scope(s, ps);
    std::vector<Col> facts = fact_cols(s, ps);
    Cert c;
    return staged(poly_const(Rat{-1, 1}), false, 2, s, ps, facts, {}, c);
  }

  std::string order_text(const Fact& f) {
    return canon_rec(*f.forms[0].l, f.forms[0].l->root) + " " +
           rel_op_text(f.op) + " " +
           canon_rec(*f.forms[0].r, f.forms[0].r->root);
  }

  // Small points satisfying the branch's facts where the claim is false.
  bool order_counterexample(int b, const Fact& claim, Step& st) {
    const Form& f = claim.forms[0];
    Rat lhs, rhs;
    for (int den : {1, 2}) {
      RatVals v;
      bool found = search(
          b,
          [&](const RatVals& vals) {
            Rat a, c;
            if (rat_eval(*f.l, vals, a) != 1 || rat_eval(*f.r, vals, c) != 1) {
              return false;
            }
            int cmp = rat_cmp(a, c);
            bool holds = (claim.op == R_LT && cmp < 0) ||
                         (claim.op == R_LE && cmp <= 0) ||
                         (claim.op == R_GT && cmp > 0) ||
                         (claim.op == R_GE && cmp >= 0);
            lhs = a;
            rhs = c;
            return !holds;
          },
          v, den);
      if (found) {
        st.witness = vals_json(v);
        st.lhs = rat_text(lhs);
        st.rhs = rat_text(rhs);
        return true;
      }
    }
    return false;
  }

  // Two ordered facts say the same thing as written: l - r of one is a
  // positive constant times that of the other. A strict goal needs a strict
  // fact.
  bool same_order(const Fact& a, const Fact& goal) {
    Form fa, fg;
    bool sa = false, sg = false;
    if (!oriented(a, fa, sa) || !oriented(goal, fg, sg) || (sg && !sa)) {
      return false;
    }
    std::map<int, Poly> sub = param_sub();
    Poly pa, pg;
    if (!form_poly(fa, sub, false, pa) || !form_poly(fg, sub, false, pg) ||
        poly_is_zero(pg)) {
      return false;
    }
    auto lead = pg.t.begin();
    auto it = pa.t.find(lead->first);
    Rat c;
    Poly scaled;
    return it != pa.t.end() && rat_div(it->second, lead->second, c) &&
           c.n > 0 && poly_scale(pg, c, scaled) && poly_equal(scaled, pa);
  }

  // A chain with at least one <, <=, > or >= (and no !=).
  void order_claim(int b, const ProofClaim& cl, Step& st) {
    const Chain& ch = cl.stmt.any[0];
    std::vector<Fact> links = facts_of(cl.stmt, cl.line);
    bool multi = ch.ops.size() > 1;
    int limit = in.spec.max_terms * (cl.cite.empty() ? 1 : 2);
    for (size_t i = 0; i < ch.ops.size(); i++) {
      const Fact& lf = links[i];
      if (lf.kind == F_EQ) {
        if (!equation_link(b, cl, lf, multi, st)) {
          return;
        }
        continue;
      }
      Cert c = prove_order(b, lf, cl.line);
      if (c.tactic == T_NONE) {
        st.link = multi ? order_text(lf) : "";
        if (over_budget) {
          st.status = ST_REVIEW;
          st.reason = "the proof is too large to check automatically";
          return;
        }
        if (order_counterexample(b, lf, st)) {
          st.status = ST_WRONG;
          return;
        }
        st.status = ST_REVIEW;
        st.reason = c.why.empty()
                        ? "could not verify this inequality from the facts "
                          "known here"
                        : c.why;
        return;
      }
      st.status = ST_OK;
      if (st.tactic == T_NONE ||
          tactic_rank(c.tactic) >= tactic_rank(st.tactic)) {
        st.tactic = c.tactic;
      }
      for (int x : c.from) {
        if (std::find(st.from.begin(), st.from.end(), x) == st.from.end()) {
          st.from.push_back(x);
        }
      }
      if (!c.text.empty()) {
        st.cert += (st.cert.empty() ? "" : "; ") + c.text;
      }
      st.terms = std::max(st.terms, c.terms);
      if (limit > 0 && c.terms > limit) {
        st.status = ST_REVIEW;
        st.link = multi ? order_text(lf) : "";
        st.reason = "step too large: the certificate needs " +
                    std::to_string(c.terms) +
                    " products or squares, the limit is " +
                    std::to_string(limit) + "; add an intermediate step";
        return;
      }
      add_fact(b, lf);
      st.proven_ord.push_back(lf);
    }
    for (size_t i = ch.ops.size(); i < links.size(); i++) {
      add_fact(b, links[i]);
      if (links[i].kind == F_ORD) {
        st.proven_ord.push_back(links[i]);
      } else if (links[i].kind == F_EQ) {
        st.proven.push_back(links[i].forms[0]);
      }
    }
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
    bool ordered = false, ne = false;
    for (auto& ch : stmt.any) {
      for (int op : ch.ops) {
        ne = ne || op == R_NE;
        ordered = ordered || (op != R_EQ && op != R_NE);
      }
    }
    if (ordered && !ne && stmt.any.size() == 1) {
      order_claim(b, cl, st);
      return;
    }
    if (ordered || ne) {
      st.status = ST_REVIEW;
      st.reason = ne ? "claims of the form A != B are not checked "
                       "automatically yet"
                     : "a disjunction of inequalities is not checked "
                       "automatically";
      return;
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
      if (!equation_link(b, cl, links[i], ch.ops.size() > 1, st)) {
        return;
      }
    }
    for (size_t i = ch.ops.size(); i < links.size(); i++) {
      add_fact(b, links[i]);
      st.proven.push_back(links[i].forms[0]);
    }
  }

  // One equation link of a chain. On success it joins branch b as a fact.
  bool equation_link(int b, const ProofClaim& cl, const Fact& link, bool multi,
                     Step& st) {
    Form f = link.forms[0];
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
      return false;
    }
    if (c.tactic == T_NONE) {
      st.link = multi ? form_text(f) : "";
      fail(b, {f}, c, st);
      return false;
    }
    verified(st, c);
    if (in.spec.max_step > 0 && c.size > in.spec.max_step) {
      st.status = ST_REVIEW;
      st.link = multi ? form_text(f) : "";
      st.reason = "step too large: size " + std::to_string(c.size) +
                  ", the limit is " + std::to_string(in.spec.max_step) +
                  "; add an intermediate step";
      return false;
    }
    add_fact(b, link);
    st.proven.push_back(f);
    return true;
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

  // A single inequality between two expressions (a goal or a milestone).
  static bool is_order(const Statement& st) {
    if (st.kind != S_CHAIN || st.any.size() != 1 ||
        st.any[0].terms.size() != 2) {
      return false;
    }
    int op = st.any[0].ops[0];
    return op == R_LT || op == R_LE || op == R_GT || op == R_GE;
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
    } else if (is_order(goal)) {
      goal_is_ord = true;
      goal_ord = facts_of(goal, 0)[0];
    } else if (!equations_only(goal)) {
      return error(
          "the goal must be an equation, a disjunction of equations, a "
          "congruence or an inequality");
    }
    std::vector<Statement> miles;
    for (auto& m : in.milestones) {
      Statement st;
      if (!parse_spec(m.relation, "milestone", st, err)) {
        return error(err);
      }
      if (!is_congruence(st) && !is_order(st) &&
          (!equations_only(st) || st.any.size() != 1)) {
        return error("milestone " + std::to_string(m.ordinal) +
                     " must be a single equation, congruence or inequality");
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
    if (!goal_is_cong && !goal_is_ord) {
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
      bool mord = is_order(miles[m]);
      Fact mfact = facts_of(miles[m], 0)[0];
      for (auto& st : steps) {
        if (st.line >= first_line || st.status != ST_OK ||
            st.role != PR_DERIVE) {
          continue;
        }
        bool hit = false;
        for (auto& f : st.proven) {
          if (!mcong && !mord && same_statement(f, mf)) {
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
        for (auto& f : st.proven_ord) {
          if (mord && same_order(f, mfact)) {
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
      if (!st.cert.empty()) {
        r += ",\"cert\":" + json_quote(st.cert);
      }
      if (st.terms >= 0) {
        r += ",\"terms\":" + std::to_string(st.terms);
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
  const JVal* terms = json_get(v, "max_terms");
  if (terms) {
    int64_t t = 0;
    if (!json_int(*terms, t) || t < 0 || t > 100) {
      err = "proof spec 'max_terms' must be an integer from 0 to 100";
      return false;
    }
    s.max_terms = (int)t;
  }
  return true;
}

ProofCheckOut proof_check(const ProofCheckIn& in) {
  Checker c(in);
  return c.run();
}

}  // namespace hm
