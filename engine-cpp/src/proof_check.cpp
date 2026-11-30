#include "proof_check.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

#include "expr.h"
#include "field.h"
#include "geometry.h"
#include "json.h"
#include "lp.h"
#include "poly.h"
#include "proof_parse.h"
#include "rat.h"
#include "rules.h"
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
// stored as a ≡ 0 (mod m). F_MEM: l is in `set` (r is 0); F_NMEM: it is not.
enum FactKind { F_EQ, F_NE, F_ORD, F_OR, F_CONG, F_NCONG, F_MEM, F_NMEM };

struct Fact {
  int kind = F_EQ;
  std::vector<Form> forms;  // F_OR: the disjuncts; otherwise exactly one
  int op = R_EQ;            // F_ORD: the relation
  int line = 0;
  const Expr* mod = nullptr;  // F_CONG, F_NCONG
  std::string set;            // F_MEM, F_NMEM: "QQ", "ZZ", ...
  // Stated by a wrong step, or by a step that needs one: the line of that
  // wrong step. 0 = sound. Steps that need such a fact are invalid too.
  int taint = 0;
  // True for every value (sin x <= 1, floor(x) <= x): a point where it
  // cannot be evaluated exactly is not ruled out by it.
  bool always = false;
};

// var = def, substituted before evaluation.
struct Bind {
  std::string var;
  const Expr* def = nullptr;
  int taint = 0;  // from a tainted equation (Fact::taint)
};

struct BranchState {
  bool ready = false;
  bool contradictory = false;
  // The contradiction was found with tainted facts in scope: it may be the
  // wrong step's doing, so it does not count when they are set aside.
  bool tainted_contra = false;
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
  T_INDUCTION,
  T_INSTANCE,
  T_CLOSURE,
  T_KNOWN,
  T_RATIONAL,
  T_TELESCOPE,
  T_ROOTS,
  T_MODULO,
  T_NUMERIC,
};

const char* tactic_text(int t) {
  static const char* n[] = {
      "none",     "identity",     "rewrite",  "combination", "multiply",
      "divide",   "zero_product", "fact",     "cases",       "contradiction",
      "accepted", "residues",     "write_as", "sum",         "product",
      "squares",  "induction",    "instance", "closure",     "known",
      "rational", "telescoping",  "roots",    "modulo",      "numeric"};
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
  // T_INSTANCE: the instance of a hypothesis that was used, and its text.
  std::vector<Fact> instance;
  std::string note;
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
  // Needs a wrong step: whatever it states does not count.
  ST_INVALID,
  // True, but used without its reason: a rule takes points (Step::rule).
  ST_GAP,
  // Assumes or uses what is to be proved: tainted like a wrong step.
  ST_CIRCULAR,
};

const char* status_text(int s) {
  static const char* n[] = {"ok",      "case",   "note",    "wrong",
                            "domain",  "review", "parse",   "unchecked",
                            "invalid", "gap",    "circular"};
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
  // Other statements established: != and memberships.
  std::vector<Fact> proven_other;
  int origin = 0;  // ST_INVALID: the wrong step it needs
  // ST_GAP: the rule that takes points (rules.h), and what makes two uses
  // the same (the modulus of Euclid's lemma).
  const char* rule = nullptr;
  std::string rule_key;
};

// ------------------------------------------------------- exact arithmetic

// Exact values, shared with the grammar (expr_rat): 1 = value, 0 =
// undefined at this point (x/0), -1 = not computable here.
int rat_eval(const Expr& e, int id, const RatVals& v, Rat& out) {
  return expr_rat_at(e, id, v, out);
}

int rat_eval(const Expr& e, const RatVals& v, Rat& out) {
  return expr_rat(e, v, out);
}

// ---------------------------------------------------------- expr helpers

bool literal_int(const Expr& e, int id) {
  const Node& x = e.n[id];
  if (x.k == N_NEG) {
    return literal_int(e, x.kids[0]);
  }
  return x.k == N_NUM && x.text.find('.') == std::string::npos;
}

// Free variables: sum indices are bound.
void vars_rec(const Expr& e, int id, std::set<std::string>& out);

// Free variables of a statement: its declarations and every term.
void stmt_vars(const Statement& st, std::set<std::string>& out) {
  out.insert(st.vars.begin(), st.vars.end());
  if (st.kind == S_MEM || st.kind == S_EXPR) {
    vars_rec(st.expr, st.expr.root, out);
  }
  for (auto& c : st.any) {
    for (auto& t : c.terms) {
      vars_rec(t, t.root, out);
    }
  }
}

void vars_rec(const Expr& e, int id, std::set<std::string>& out) {
  expr_free_vars(e, id, out);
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
  std::string o = "(";
  if (x.k == N_CALL) {
    o += x.text;
  } else if (x.k == N_SUM || x.k == N_PROD) {
    o += (x.k == N_SUM ? "sum " : "prod ") + x.text;
  } else {
    o += lab[x.k];
  }
  for (auto& k : kids) {
    o += " " + k;
  }
  return o + ")";
}

// Readable infix text of a subtree, for reports: "sqrt(2)", "k + 1".
std::string infix(const Expr& e, int id, int prec = 0) {
  const Node& x = e.n[id];
  auto wrap = [&](const std::string& s, int p) {
    return p < prec ? "(" + s + ")" : s;
  };
  switch (x.k) {
    case N_NUM:
      return x.text;
    case N_VAR:
      return x.text[0] == '#' ? "i" : x.text;
    case N_ADD: {
      std::string s;
      for (size_t i = 0; i < x.kids.size(); i++) {
        s += (i ? " + " : "") + infix(e, x.kids[i], 1);
      }
      return wrap(s, 1);
    }
    case N_SUB:
      return wrap(infix(e, x.kids[0], 1) + " - " + infix(e, x.kids[1], 2), 1);
    case N_MUL: {
      std::string s;
      for (size_t i = 0; i < x.kids.size(); i++) {
        s += (i ? "*" : "") + infix(e, x.kids[i], 2);
      }
      return wrap(s, 2);
    }
    case N_DIV:
      return wrap(infix(e, x.kids[0], 2) + "/" + infix(e, x.kids[1], 3), 2);
    case N_NEG:
      return wrap("-" + infix(e, x.kids[0], 3), 2);
    case N_POW:
      return wrap(infix(e, x.kids[0], 4) + "^" + infix(e, x.kids[1], 4), 3);
    case N_CALL: {
      if (x.kids.empty()) {
        return x.text;  // pi
      }
      std::string s = x.text + "(";
      for (size_t i = 0; i < x.kids.size(); i++) {
        s += (i ? ", " : "") + infix(e, x.kids[i], 0);
      }
      return s + ")";
    }
    default: {
      std::string idx = x.text[0] == '#' ? "i" : x.text;
      return wrap((x.k == N_SUM ? "sum_(" : "prod_(") + idx + " = " +
                      infix(e, x.kids[0], 0) + ")^(" + infix(e, x.kids[1], 0) +
                      ") " + infix(e, x.kids[2], 2),
                  2);
    }
  }
}

std::string infix(const Expr& e) {
  return e.root < 0 ? "" : infix(e, e.root);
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
  // A goal that is a != claim or a membership (sqrt(2) notin QQ).
  bool goal_is_fact = false;
  // The goal is a disjunction of congruences, n^2 equiv 0 (mod 4) or
  // n^2 equiv 1 (mod 4): reached in a branch where a verified claim states
  // the same alternatives.
  bool goal_is_cong_or = false;
  std::string goal_cong_or_key;
  std::set<int> cong_or_done;
  Fact goal_fact;
  std::vector<Form> goal_eq;   // an equation goal (its disjuncts)
  std::set<std::string> rats;  // variables known to be rational
  // The two primes every test runs modulo; other primes when the proof
  // takes square roots of constants that are not squares modulo these.
  uint64_t p1 = P, p2 = P2;
  // Rows per test are multiplied by this when roots are involved, so every
  // choice of square roots is sampled.
  int root_factor = 1;
  EvalCtx ctx;  // salt of the current point
  // Variables under a square root that the problem makes >= 0: sampled as
  // squares, x = s^2, with s their root (EvalCtx::sqrts).
  std::set<std::string> sq_vars;
  std::map<std::string, uint64_t> sqrt_vals;
  // Logarithms (section 4j): positive variables under ln get a value ln x
  // of their own, variables under exp a value e^v, and e one too.
  std::set<std::string> log_vars, expfn_vars;
  // Complex numbers (section 4l): each gets a conjugate of its own, or
  // r^2 / z on a circle |z| = r; "i" is the imaginary unit.
  std::set<std::string> complex_vars;
  std::map<std::string, Rat> circle;  // |z| = r from the hypotheses
  std::map<std::string, uint64_t> conj_vals;
  std::map<const Bind*, const Expr*> conj_defs;  // conj(def) per binding

  // sqrt(-1) mod p (p = 1 mod 4), consistent with the trig model.
  uint64_t imag_unit(uint64_t p) {
    if (ctx.omega && trig_n % 4 == 0) {
      return mpow(ctx.omega, (uint64_t)(trig_n / 4), p);
    }
    if ((p - 1) % 4 != 0) {
      return 0;
    }
    for (uint64_t a = 2; a < 1000; a++) {
      if (mpow(a, (p - 1) / 2, p) == p - 1) {
        return mpow(a, (p - 1) / 4, p);
      }
    }
    return 0;
  }

  bool complex_expr(const Expr& e) {
    std::set<std::string> fv;
    expr_free_vars(e, e.root, fv);
    for (auto& v : fv) {
      if (v == "i" || complex_vars.count(v)) {
        return true;
      }
    }
    return false;
  }

  bool any_exp = false;
  std::map<std::string, uint64_t> log_vals, exp_vals;

  // ------------------------------------------------------ trigonometry
  //
  // Angles as roots of unity (docs/proof-engine.md, section 4i): each angle
  // variable v gets a random w_v with e^(iv) = w_v^L, multiples of pi use a
  // primitive N-th root of unity, so sin 3x = 3 sin x - 4 sin^3 x and
  // sin(pi/6) = 1/2 hold exactly in the field. The primes must have
  // p = 1 (mod N).
  std::set<std::string> angle_vars;
  int64_t trig_n = 0, trig_l = 1;
  std::map<uint64_t, uint64_t> omega_of;  // per prime
  std::map<std::string, uint64_t> angle_vals;
  std::map<uint64_t, uint64_t> const_roots;
  // Angles the hypotheses fix from others (A + B + C = pi): their root is
  // computed, not sampled, in this order.
  std::vector<std::pair<std::string, AngleForm>> angle_rels;

  // From the root's hypotheses: each linear relation among angles fixes one
  // angle with coefficient 1 or -1 whose relation uses only sampled angles.
  void angle_relations() {
    std::set<std::string> fixed;
    for (auto& f : state(0).facts) {
      if (f.line != 0 || f.kind != F_EQ || f.forms.size() != 1) {
        continue;
      }
      AngleForm l, r;
      if (!expr_angle(*f.forms[0].l, f.forms[0].l->root, l) ||
          !expr_angle(*f.forms[0].r, f.forms[0].r->root, r)) {
        continue;
      }
      // d = l - r = 0.
      std::map<std::string, Rat> d;
      for (auto& vc : l.vars) {
        rat_add(d[vc.first], vc.second, d[vc.first]);
      }
      for (auto& vc : r.vars) {
        rat_sub(d[vc.first], vc.second, d[vc.first]);
      }
      Rat dpi, dc;
      if (!rat_sub(l.pi, r.pi, dpi) || !rat_sub(l.c, r.c, dc)) {
        continue;
      }
      std::string pick;
      for (auto& kv : d) {
        bool unit = kv.second.d == 1 && (kv.second.n == 1 || kv.second.n == -1);
        if (unit && angle_vars.count(kv.first) && !fixed.count(kv.first)) {
          pick = kv.first;
        }
      }
      if (pick.empty()) {
        continue;
      }
      // pick = -(d - c * pick) / c, c = +-1.
      int64_t c = d[pick].n;
      AngleForm sol;
      bool ok = true;
      for (auto& kv : d) {
        if (kv.first == pick || kv.second.n == 0) {
          continue;
        }
        ok = ok && !fixed.count(kv.first);
        sol.vars.push_back({kv.first, Rat{-kv.second.n * c, kv.second.d}});
      }
      sol.pi = Rat{-dpi.n * c, dpi.d};
      sol.c = Rat{-dc.n * c, dc.d};
      if (ok) {
        fixed.insert(pick);
        angle_rels.push_back({pick, sol});
      }
    }
  }

  static int64_t lcm64(int64_t a, int64_t b) {
    int64_t g = std::gcd(a, b);
    return g == 0 ? 0 : a / g * b;
  }

  void trig_setup(const std::vector<const Expr*>& all) {
    bool any = false;
    int64_t L = 1;
    std::vector<int64_t> pi_den;
    for (auto* e : all) {
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        if (x.k != N_CALL || !is_trig_call(x.text) || x.kids.size() != 1) {
          continue;
        }
        any = true;
        AngleForm af;
        if (!expr_angle(*e, x.kids[0], af)) {
          continue;
        }
        for (auto& vc : af.vars) {
          angle_vars.insert(vc.first);
          L = lcm64(L, vc.second.d);
        }
        L = lcm64(L, af.c.d);
        pi_den.push_back(af.pi.d);
      }
    }
    if (!any || L > 720) {
      return;
    }
    int64_t n = 24;
    for (int64_t d : pi_den) {
      n = lcm64(n, 2 * L * d);
      if (n > 100000) {
        return;  // such angles take values of an arbitrary function
      }
    }
    n = lcm64(n, 2 * L);
    if (n > 100000) {
      return;
    }
    trig_n = n;
    trig_l = L;
  }

  // A primitive N-th root of unity mod p, or 0.
  uint64_t omega_for(uint64_t p) {
    if (trig_n == 0 || (p - 1) % (uint64_t)trig_n != 0) {
      return 0;
    }
    auto it = omega_of.find(p);
    if (it != omega_of.end()) {
      return it->second;
    }
    std::set<int64_t> qs;
    prime_factors((uint64_t)trig_n, qs);
    uint64_t found = 0;
    for (uint64_t a = 2; a < 500 && !found; a++) {
      uint64_t w = mpow(a, (p - 1) / (uint64_t)trig_n, p);
      bool ok = true;
      for (int64_t q : qs) {
        ok = ok && mpow(w, (uint64_t)(trig_n / q), p) != 1;
      }
      if (ok) {
        found = w;
      }
    }
    omega_of[p] = found;
    return found;
  }

  // w for a variable fixed by a substitution (C = pi - A - B), from the
  // others; false when its angle form does not allow one.
  bool bound_angle(const Expr& def, uint64_t p, uint64_t& out) {
    AngleForm af;
    return expr_angle(def, def.root, af) && form_angle(af, p, out);
  }

  bool form_angle(const AngleForm& af, uint64_t p, uint64_t& out) {
    uint64_t acc = 1;
    for (auto& vc : af.vars) {
      auto it = angle_vals.find(vc.first);
      if (it == angle_vals.end() || vc.second.d != 1) {
        return false;
      }
      uint64_t base = vc.second.n < 0 ? minv(it->second, p) : it->second;
      acc = mmul(acc, mpow(base, (uint64_t)std::llabs(vc.second.n), p), p);
    }
    // omega^(r N / (2L)) and unit^s, both with integer exponents.
    i128 num = (i128)af.pi.n * trig_n, den = (i128)af.pi.d * 2 * trig_l;
    if (num % den != 0 || af.c.d != 1) {
      return false;
    }
    int64_t k = (int64_t)(num / den);
    uint64_t om = k < 0 ? minv(ctx.omega, p) : ctx.omega;
    acc = mmul(acc, mpow(om, (uint64_t)std::llabs(k), p), p);
    uint64_t un = af.c.n < 0 ? minv(ctx.unit, p) : ctx.unit;
    out = mmul(acc, mpow(un, (uint64_t)std::llabs(af.c.n), p), p);
    return true;
  }

  // ------------------------------------------------ existence claims
  //
  // "exists a, b in ZZ: a^2 + b^2 = 5": the proof names the witnesses
  // ("Take a = 1 and b = 2") and states the property; each witness must be
  // of the set's kind (docs/proof-engine.md, section 4h).
  bool exists_goal = false;
  std::vector<std::string> exist_vars;
  std::string exist_set;  // "ZZ", "NN", "NN*", "QQ", "RR", "PP" or empty (RR)
  // Numbers the proof describes rather than computes ("let $p$ be the
  // smallest divisor of $n$ greater than $1$"): name -> what they are.
  std::map<std::string, std::string> described;

  static std::string trim_text(const std::string& s) {
    size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos) {
      return "";
    }
    size_t e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
  }

  // Splits "exists a, b in ZZ: body"; false when src is not one.
  bool parse_exists(const std::string& src, std::string& body,
                    std::string& err) {
    std::string s = trim_text(src);
    size_t start = 0;
    if (s.compare(0, 7, "exists ") == 0) {
      start = 7;
    } else if (s.compare(0, 3, "\xE2\x88\x83") == 0) {  // ∃
      start = 3;
    } else {
      return false;
    }
    size_t colon = s.find(':', start);
    if (colon == std::string::npos) {
      err = "an existence goal reads \"exists a, b in ZZ: a^2 + b^2 = 5\"";
      return false;
    }
    std::string head = trim_text(s.substr(start, colon - start));
    body = trim_text(s.substr(colon + 1));
    size_t in_at = head.find(" in ");
    if (in_at != std::string::npos) {
      exist_set = trim_text(head.substr(in_at + 4));
      head = head.substr(0, in_at);
      if (exist_set != "ZZ" && exist_set != "NN" && exist_set != "NN*" &&
          exist_set != "QQ" && exist_set != "RR" && exist_set != "PP") {
        err = "the witnesses' set must be ZZ, NN, NN*, QQ, RR or PP";
        return false;
      }
    }
    size_t b = 0;
    while (b <= head.size()) {
      size_t e = head.find(',', b);
      if (e == std::string::npos) {
        e = head.size();
      }
      std::string v = trim_text(head.substr(b, e - b));
      bool ok = !v.empty() && isalpha((unsigned char)v[0]);
      for (char ch : v) {
        ok = ok && (isalnum((unsigned char)ch) || ch == '_');
      }
      if (!ok) {
        err = "\"" + v + "\" is not a variable name in the existence goal";
        return false;
      }
      exist_vars.push_back(v);
      b = e + 1;
    }
    if (body.empty() || exist_vars.empty()) {
      err = "an existence goal reads \"exists a, b in ZZ: a^2 + b^2 = 5\"";
      return false;
    }
    exists_goal = true;
    return true;
  }

  // Every witness is named at the root, by sound steps, with a value of the
  // set's kind. witnesses: "a = 1, b = 2"; why: what is missing.
  bool witnesses_ok(std::string& witnesses, std::string& why) {
    Scope s = scope(0);
    for (auto& v : exist_vars) {
      const Bind* bd = nullptr;
      for (auto* x : s.binds) {
        if (x->var == v) {
          bd = x;
        }
      }
      if (!bd && exist_set == "PP" && described.count(v)) {
        // A described witness ("the smallest divisor of n greater than
        // 1"): it exists, and the proof must show it prime.
        Fact pf;
        pf.kind = F_MEM;
        pf.set = "PP";
        pf.forms = {Form{var_expr(v), zero}};
        std::string why_mem;
        if (prove_mem(0, pf, why_mem) == T_NONE && !stated(0, pf)) {
          why = v + " (" + described[v] + ") is not shown to be prime";
          return false;
        }
        witnesses +=
            (witnesses.empty() ? "" : ", ") + v + " (" + described[v] + ")";
        continue;
      }
      if (!bd) {
        why = "the proof does not say which " + v + " works";
        return false;
      }
      const Expr& d = *bd->def;
      bool ok = true;
      if (exist_set == "ZZ" || exist_set == "NN" || exist_set == "NN*") {
        ok = rational_expr(s, d, d.root, true);
        if (ok && exist_set != "ZZ") {
          Fact lo;
          lo.kind = F_ORD;
          lo.op = R_GE;
          lo.forms = {Form{&d, num_expr(exist_set == "NN" ? 0 : 1)}};
          ok = prove_fact(0, lo);
        }
      } else if (exist_set == "QQ") {
        ok = rational_expr(s, d, d.root, false);
      } else if (exist_set == "PP") {
        Fact pf;
        pf.kind = F_MEM;
        pf.set = "PP";
        pf.forms = {Form{&d, zero}};
        std::string why_mem;
        ok = prove_mem(0, pf, why_mem) != T_NONE;
      }
      if (!ok) {
        why = v + " = " + infix(d) + " is not shown to be in " + exist_set;
        return false;
      }
      witnesses += (witnesses.empty() ? "" : ", ") + v + " = " + infix(d);
    }
    return true;
  }

  std::map<uint64_t, int64_t> lowers;  // sums: rebased lower bounds
  ParseOpts popts;                     // declared functions

  // A hypothesis that holds for all values of some variables (functional
  // equations, recurrences): its variables are renamed "@x".
  struct Univ {
    Fact f;
    std::vector<std::string> vars;  // the original names (x, y)
    std::vector<Fact> guards;       // conditions on them (x > 0)
  };

  std::vector<Univ> univ;
  std::set<std::string> forall_vars;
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
        if (hide_tainted && bd.taint != 0) {
          continue;
        }
        s.binds.push_back(&bd);
        bound.insert(bd.var);
      }
      for (auto& f : st.facts) {
        if (f.line < before_line && !(hide_tainted && f.taint != 0) &&
            !(only_tainted && f.taint <= 0)) {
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
    sqrt_vals.clear();
    ctx.const_roots = nullptr;
    for (auto& v : s.free) {
      if (sq_vars.count(v)) {
        // x = r^2 as an integer, so its exponent value agrees.
        uint64_t r = 1 + splitmix64(rng) % ((1ULL << 31) - 1);
        uint64_t x = r * r;
        vals.push_back({v, x % p, x % (p - 1)});
        sqrt_vals[v] = r % p;
        continue;
      }
      uint64_t x = splitmix64(rng) % (p - 1);
      vals.push_back({v, x, x});
    }
    ctx.sqrts = sqrt_vals.empty() ? nullptr : &sqrt_vals;
    log_vals.clear();
    exp_vals.clear();
    for (auto& v : s.free) {
      if (log_vars.count(v)) {
        log_vals[v] = splitmix64(rng) % p;
      }
      if (expfn_vars.count(v)) {
        exp_vals[v] = 1 + splitmix64(rng) % (p - 1);
      }
    }
    ctx.logs = log_vars.empty() ? nullptr : &log_vals;
    conj_vals.clear();
    ctx.conjs = nullptr;
    if (!complex_vars.empty()) {
      uint64_t im = imag_unit(p);
      if (im == 0) {
        return false;
      }
      vals.push_back({"i", im, 0});
      for (auto& v : s.free) {
        if (!complex_vars.count(v)) {
          continue;
        }
        auto cr = circle.find(v);
        uint64_t z = 0;
        for (auto& vv : vals) {
          if (vv.name == v) {
            z = vv.f % p;
          }
        }
        if (cr != circle.end() && z != 0) {
          // On |z| = r: conj(z) = r^2 / z.
          uint64_t r2 =
              mmul(mred(cr->second.n, p), minv(mred(cr->second.d, p), p), p);
          r2 = mmul(r2, r2, p);
          conj_vals[v] = mmul(r2, minv(z, p), p);
        } else {
          conj_vals[v] = splitmix64(rng) % p;
        }
      }
      ctx.conjs = &conj_vals;
    }
    ctx.exps = expfn_vars.empty() ? nullptr : &exp_vals;
    ctx.euler = any_exp ? 1 + splitmix64(rng) % (p - 1) : 0;
    angle_vals.clear();
    ctx.angles = nullptr;
    ctx.omega = trig_n ? omega_for(p) : 0;
    if (ctx.omega) {
      ctx.trig_n = trig_n;
      ctx.trig_l = trig_l;
      ctx.unit = 1 + splitmix64(rng) % (p - 1);
      for (auto& v : s.free) {
        if (angle_vars.count(v)) {
          angle_vals[v] = 1 + splitmix64(rng) % (p - 1);
        }
      }
      for (auto& rel : angle_rels) {
        uint64_t w;
        if (form_angle(rel.second, p, w)) {
          angle_vals[rel.first] = w;
        } else {
          angle_vals.erase(rel.first);
        }
      }
      ctx.angles = &angle_vals;
      const_roots.clear();
      auto zeta = [&](int64_t k) {
        uint64_t z = mpow(ctx.omega, (uint64_t)(trig_n / k), p);
        return madd(z, minv(z, p), p);
      };
      if (trig_n % 8 == 0) {
        const_roots[2] = zeta(8);
      }
      if (trig_n % 12 == 0) {
        const_roots[3] = zeta(12);
      }
      if (trig_n % 5 == 0) {
        const_roots[5] = madd(1, mmul(2, zeta(5), p), p);
      }
      ctx.const_roots = &const_roots;
    }
    ctx.salt = splitmix64(rng);
    ctx.lowers = &lowers;
    for (auto* bd : s.binds) {
      uint64_t f;
      bool deg;
      std::string err;
      spend(1);
      if (!expr_eval_mod(*bd->def, vals, p, f, deg, err, &ctx) || deg) {
        return false;
      }
      vals.push_back({bd->var, f, 0});
      if (ctx.conjs) {
        auto cd = conj_defs.find(bd);
        if (cd == conj_defs.end()) {
          const Expr* wrapped = nullptr;
          if (complex_expr(*bd->def)) {
            Expr wr = *bd->def;
            wr.n.push_back(Node(N_CALL, "conj", {wr.root}));
            wr.root = (int)wr.n.size() - 1;
            wrapped = own(wr);
          }
          cd = conj_defs.emplace(bd, wrapped).first;
        }
        if (cd->second) {
          uint64_t cf;
          bool cdeg;
          if (!expr_eval_mod(*cd->second, vals, p, cf, cdeg, err, &ctx) ||
              cdeg) {
            return false;
          }
          conj_vals[bd->var] = cf;
        }
      }
      uint64_t w;
      if (ctx.omega && angle_vars.count(bd->var) &&
          bound_angle(*bd->def, p, w)) {
        angle_vals[bd->var] = w;
      }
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
      if (!expr_eval_mod(*f.l, vals, p, a, d1, err, &ctx) || d1 ||
          !expr_eval_mod(*f.r, vals, p, b, d2, err, &ctx) || d2) {
        return false;
      }
      acc = mmul(acc, msub(a, b, p), p);
    }
    if (t.mul) {
      uint64_t m;
      bool d;
      spend(1);
      if (!expr_eval_mod(*t.mul, vals, p, m, d, err, &ctx) || d) {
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
    m *= root_factor;
    int max_attempts = root_factor > 1 ? 16 * m + 64 : 4 * m + 16;
    while ((int)rows.size() < m) {
      if (++attempts > max_attempts || over_budget) {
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
    return proportional(s, p1, a, b) == 1 && proportional(s, p2, a, b) == 1;
  }

  bool nonzero_constant2(const Scope& s, const Term& t) {
    return nonzero_constant(s, p1, t) && nonzero_constant(s, p2, t);
  }

  // ------------------------------------------------------- facts, binds

  // ------------------------------------------------- wrong-step cascade
  //
  // A wrong step does not end the check: what it states becomes a tainted
  // fact, and a later step that cannot be verified with tainted facts set
  // aside is invalid, its own statements tainted in turn. Steps that do not
  // need the wrong one keep their credit (docs/proof-engine.md, section 6).
  bool hide_tainted = false;
  // Scope holds only tainted facts, and no branch is vacuous: whether a step
  // follows from the wrong steps alone.
  bool only_tainted = false;
  int taint_count = 0;
  // Every fact and substitution added, so a step's can be tainted after.
  std::vector<std::pair<int, size_t>> fact_log, bind_log;

  bool vacuous(int b) {
    if (only_tainted) {
      return false;
    }
    BranchState& st = state(b);
    return st.contradictory && !(hide_tainted && st.tainted_contra);
  }

  // The earliest wrong step behind a tainted fact or substitution in scope,
  // or 0.
  int scope_taint(int b) {
    int t = 0;
    Scope s = scope(b);
    for (auto* f : s.facts) {
      if (f->taint > 0 && (t == 0 || f->taint < t)) {
        t = f->taint;
      }
    }
    for (auto* bd : s.binds) {
      if (bd->taint > 0 && (t == 0 || bd->taint < t)) {
        t = bd->taint;
      }
    }
    return t;
  }

  // Marks what was added since the logs had these sizes.
  void taint_since(size_t facts_mark, size_t binds_mark, int line) {
    for (size_t i = facts_mark; i < fact_log.size(); i++) {
      Fact& f = state(fact_log[i].first).facts[fact_log[i].second];
      if (f.taint == 0 || f.taint == -1) {
        f.taint = line;
        taint_count++;
      }
    }
    for (size_t i = binds_mark; i < bind_log.size(); i++) {
      Bind& bd = state(bind_log[i].first).binds[bind_log[i].second];
      if (bd.taint == 0 || bd.taint == -1) {
        bd.taint = line;
        taint_count++;
      }
    }
  }

  // Whether every statement of the claim follows with the tainted facts,
  // and the step's own, set aside.
  bool independent(const ProofClaim& cl, size_t facts_mark, size_t binds_mark) {
    std::vector<std::pair<int*, int>> own;
    for (size_t i = facts_mark; i < fact_log.size(); i++) {
      Fact& f = state(fact_log[i].first).facts[fact_log[i].second];
      own.push_back({&f.taint, f.taint});
      f.taint = f.taint == 0 ? -1 : f.taint;
    }
    for (size_t i = binds_mark; i < bind_log.size(); i++) {
      Bind& bd = state(bind_log[i].first).binds[bind_log[i].second];
      own.push_back({&bd.taint, bd.taint});
      bd.taint = bd.taint == 0 ? -1 : bd.taint;
    }
    hide_tainted = true;
    bool ok = true;
    for (auto& f : facts_of(cl.stmt, cl.line)) {
      if (!ok) {
        break;
      }
      ok = within_limits(cl, f);
    }
    hide_tainted = false;
    for (auto& o : own) {
      *o.first = o.second;
    }
    return ok;
  }

  // The claim follows from the tainted facts alone (the step's own set
  // aside): it carries the error over rather than making a new one.
  bool follows_from_taint(const ProofClaim& cl, size_t facts_mark,
                          size_t binds_mark) {
    std::vector<std::pair<int*, int>> own;
    for (size_t i = facts_mark; i < fact_log.size(); i++) {
      Fact& f = state(fact_log[i].first).facts[fact_log[i].second];
      own.push_back({&f.taint, f.taint});
      f.taint = f.taint > 0 ? f.taint : -1;
    }
    (void)binds_mark;
    only_tainted = true;
    bool ok = true;
    for (auto& f : facts_of(cl.stmt, cl.line)) {
      if (!ok) {
        break;
      }
      ok = prove_fact(cl.branch, f, cl.line);
    }
    only_tainted = false;
    for (auto& o : own) {
      *o.first = o.second;
    }
    return ok;
  }

  // A counterexample to the claim from sound facts alone (tainted ones and
  // the step's own set aside): the step is wrong in its own right.
  bool refuted(const ProofClaim& cl, size_t facts_mark, size_t binds_mark,
               Step& st) {
    std::vector<std::pair<int*, int>> own;
    for (size_t i = facts_mark; i < fact_log.size(); i++) {
      Fact& f = state(fact_log[i].first).facts[fact_log[i].second];
      own.push_back({&f.taint, f.taint});
      f.taint = f.taint == 0 ? -1 : f.taint;
    }
    for (size_t i = binds_mark; i < bind_log.size(); i++) {
      Bind& bd = state(bind_log[i].first).binds[bind_log[i].second];
      own.push_back({&bd.taint, bd.taint});
      bd.taint = bd.taint == 0 ? -1 : bd.taint;
    }
    hide_tainted = true;
    Step probe;
    bool found = false;
    for (auto& f : facts_of(cl.stmt, cl.line)) {
      if (found) {
        break;
      }
      if (f.kind == F_EQ) {
        found = counterexample(cl.branch, f.forms, probe);
      } else if (f.kind == F_ORD) {
        found = order_counterexample(cl.branch, f, probe);
      } else if (f.kind == F_CONG || f.kind == F_NCONG) {
        int64_t m = const_int(f.mod);
        found = m != 0 && congruence_counterexample(cl.branch, f.forms[0], m,
                                                    f.kind == F_NCONG, probe);
      }
    }
    hide_tainted = false;
    for (auto& o : own) {
      *o.first = o.second;
    }
    if (found) {
      st.status = ST_WRONG;
      st.tactic = T_NONE;
      st.from.clear();
      st.cert.clear();
      st.reason.clear();
      st.witness = probe.witness;
      st.lhs = probe.lhs;
      st.rhs = probe.rhs;
      st.proven.clear();
      st.proven_cong.clear();
      st.proven_ord.clear();
      st.proven_other.clear();
    }
    return found;
  }

  // The fact follows as a step of this proof would: within the step-size
  // limits, so a step justified only by the error does not pass by being
  // re-proved from scratch in one big leap.
  bool within_limits(const ProofClaim& cl, const Fact& f) {
    // Re-derived only through Euclid's lemma, which the proof does not
    // state: that is not a route the proof takes ("9 | n, hence 3 | n").
    if (f.kind == F_CONG && !cl.euclid) {
      int64_t m = const_int(f.mod);
      std::string base;
      if (m > 1 && !euclid_known.count(m) &&
          euclid_step(cl.branch, f.forms[0], m, base)) {
        return false;
      }
    }
    if (f.kind == F_EQ || f.kind == F_OR) {
      Check c = verify(cl.branch, f.forms, cl.line);
      return c.tactic != T_NONE && c.tactic != T_DIVIDE &&
             (in.spec.max_step <= 0 || c.size <= in.spec.max_step);
    }
    if (f.kind == F_ORD) {
      Cert c = prove_order(cl.branch, f, cl.line);
      int limit = in.spec.max_terms * (cl.cite.empty() ? 1 : 2);
      return c.tactic != T_NONE && (limit <= 0 || c.terms <= limit);
    }
    return prove_fact(cl.branch, f, cl.line);
  }

  void invalidate(Step& st, int origin) {
    st.status = ST_INVALID;
    st.tactic = T_NONE;
    st.origin = origin;
    st.from.clear();
    st.link.clear();
    st.witness.clear();
    st.lhs.clear();
    st.rhs.clear();
    st.cert.clear();
    st.terms = -1;
    st.size = -1;
    st.proven.clear();
    st.proven_cong.clear();
    st.proven_ord.clear();
    st.proven_other.clear();
    st.reason =
        "rests on line " + std::to_string(origin) +
        ", which does not hold (wrong or circular), so it does not count";
  }

  // The earliest wrong step behind a tainted fact stated in branch b or
  // the branches nested in it, or 0.
  int subtree_taint(int b) {
    int t = 0;
    for (size_t x = 0; x < g.branches.size(); x++) {
      bool inside = false;
      for (int y = (int)x; y >= 0 && !inside; y = g.branches[y].parent) {
        inside = y == b;
      }
      if (!inside || !br[x].ready) {
        continue;
      }
      for (auto& f : br[x].facts) {
        if (f.taint > 0 && (t == 0 || f.taint < t)) {
          t = f.taint;
        }
      }
    }
    return t;
  }

  // The earliest wrong step behind a tainted fact stated inside a block
  // (its branches and the cases nested in them), or 0.
  int group_taint(int gid) {
    const ProofGroup& gr = g.groups[gid];
    int t = 0;
    for (size_t x = 0; x < g.branches.size(); x++) {
      bool inside = false;
      for (int y = (int)x; y >= 0 && !inside; y = g.branches[y].parent) {
        inside = std::find(gr.branches.begin(), gr.branches.end(), y) !=
                 gr.branches.end();
      }
      if (!inside) {
        continue;
      }
      if (!br[x].ready) {
        continue;
      }
      for (auto& f : br[x].facts) {
        if (f.taint > 0 && (t == 0 || f.taint < t)) {
          t = f.taint;
        }
      }
    }
    return t;
  }

  void add_fact(int b, Fact f) {
    BranchState& st = state(b);
    bool bound = f.kind == F_EQ && try_bind(b, f.forms[0], f.taint);
    if (f.taint > 0) {
      taint_count++;
    }
    fact_log.push_back({b, st.facts.size()});
    st.facts.push_back(std::move(f));
    // A new substitution changes every fact; otherwise only the new one
    // can create a contradiction.
    check_contradiction(b, bound ? nullptr : &st.facts.back());
    Fact inv;
    if (!inverting && inverse_fact(st.facts.back(), inv)) {
      inverting = true;
      add_fact(b, inv);
      inverting = false;
    }
  }

  // Logarithms and exponentials undone (docs/proof-engine.md, 4j): with
  // log_b E = R the proof also knows E = b^R, with ln E = R that
  // E = exp(R), and with exp(A) = R that A = ln R. Each holds wherever
  // the first side is defined, so log_2 x = 3 gives x = 2^3 = 8.
  bool inverting = false;

  static Expr call1(const char* fn, const Expr& arg) {
    Expr o = arg;
    o.n.push_back(Node(N_CALL, fn, {arg.root}));
    o.root = (int)o.n.size() - 1;
    return o;
  }

  // E | c with c a nonzero integer and E not a number: E is ±d for a
  // divisor d of c (docs/proof-engine.md, 4p).
  bool divisor_fact(const Fact& f, Fact& out) {
    if (f.kind != F_CONG || !f.mod || f.forms.size() != 1) {
      return false;
    }
    Rat l, r, m;
    if (rat_eval(*f.forms[0].l, {}, l) != 1 ||
        rat_eval(*f.forms[0].r, {}, r) != 1 || rat_eval(*f.mod, {}, m) == 1) {
      return false;
    }
    Rat c;
    if (!rat_sub(l, r, c) || c.d != 1 || c.n == 0) {
      return false;
    }
    int64_t n = c.n < 0 ? -c.n : c.n;
    if (n > 1000000) {
      return false;
    }
    std::vector<int64_t> ds;
    for (int64_t d = 1; d <= n / d; d++) {
      if (n % d == 0) {
        ds.push_back(d);
        if (d != n / d) {
          ds.push_back(n / d);
        }
      }
    }
    if (ds.size() > 48) {
      return false;
    }
    std::sort(ds.begin(), ds.end());
    out = f;
    out.kind = F_OR;
    out.mod = nullptr;
    out.forms.clear();
    for (int sign : {-1, 1}) {
      for (size_t i = 0; i < ds.size(); i++) {
        int64_t d = sign < 0 ? -ds[ds.size() - 1 - i] : ds[i];
        out.forms.push_back(Form{f.mod, num_expr(d)});
      }
    }
    return true;
  }

  bool inverse_fact(const Fact& f, Fact& out) {
    if (f.kind == F_CONG) {
      return divisor_fact(f, out);
    }
    if (f.kind == F_ORD) {
      // ln A < ln B gives A < B (4q).
      std::vector<Fact> domain;
      return unwrap_order(f, out, domain);
    }
    if (f.kind != F_EQ || f.forms.size() != 1) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr* e = side == 0 ? f.forms[0].l : f.forms[0].r;
      const Expr* other = side == 0 ? f.forms[0].r : f.forms[0].l;
      const Node& x = e->n[e->root];
      if (x.k == N_POW) {
        // 2^x = 8: x = log_2 8, for a numeric base b > 0, b != 1, and an
        // exponent that is not a number.
        Rat base, ex;
        Expr be = expr_sub(*e, x.kids[0]), xe = expr_sub(*e, x.kids[1]);
        if (rat_eval(be, {}, base) == 1 && base.n > 0 &&
            !(base.n == 1 && base.d == 1) && rat_eval(xe, {}, ex) != 1) {
          Expr lg = be;
          int off = (int)lg.n.size();
          for (const Node& y : other->n) {
            Node z(y.k, y.text, y.kids);
            for (auto& k : z.kids) {
              k += off;
            }
            lg.n.push_back(std::move(z));
          }
          lg.n.push_back(Node(N_CALL, "log", {be.root, other->root + off}));
          lg.root = (int)lg.n.size() - 1;
          out = f;
          out.forms = {Form{own(xe), own(lg)}};
          return true;
        }
        continue;
      }
      if (x.k != N_CALL) {
        continue;
      }
      Expr lhs, rhs;
      const Node& y = other->n[other->root];
      // log_b E = log_b F (or ln E = ln F): E = F, logarithms being one
      // to one.
      bool same_log =
          y.k == N_CALL && y.text == x.text && y.kids.size() == x.kids.size() &&
          (x.text == "ln" ||
           (x.text == "log" && x.kids.size() == 2 &&
            canon_rec(*e, x.kids[0]) == canon_rec(*other, y.kids[0])));
      if (same_log) {
        lhs = expr_sub(*e, x.kids.back());
        rhs = expr_sub(*other, y.kids.back());
      } else if (x.text == "log" && x.kids.size() == 2) {
        lhs = expr_sub(*e, x.kids[1]);
        rhs = join(expr_sub(*e, x.kids[0]), *other, N_POW);
      } else if (x.text == "ln" && x.kids.size() == 1) {
        lhs = expr_sub(*e, x.kids[0]);
        rhs = call1("exp", *other);
      } else if (x.text == "exp" && x.kids.size() == 1) {
        lhs = expr_sub(*e, x.kids[0]);
        rhs = call1("ln", *other);
      } else {
        continue;
      }
      out = f;
      out.forms = {Form{own(lhs), own(rhs)}};
      return true;
    }
    return false;
  }

  // "v = E" with v a lone variable not in E becomes a substitution.
  bool try_bind(int b, const Form& f, int taint = 0) {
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
      bind_log.push_back({b, state(b).binds.size()});
      state(b).binds.push_back({name, def, taint});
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
    find_contradiction(b, added);
    if (st.contradictory && taint_count > 0) {
      st.tainted_contra = scope_taint(b) != 0;
    }
  }

  void find_contradiction(int b, const Fact* added) {
    BranchState& st = state(b);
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
    // x in QQ next to x notin QQ.
    for (auto* f : s.facts) {
      if (f->kind != F_MEM) {
        continue;
      }
      for (auto* n : s.facts) {
        if (n->kind == F_NMEM && n->set == f->set &&
            (!added || f == added || n == added) &&
            same_value(s, f->forms[0].l, n->forms[0].l)) {
          st.contradictory = true;
          return;
        }
      }
    }
    // "n has no prime divisor" next to p | n with p prime, or n prime.
    std::string np = no_prime_of(b);
    if (!np.empty()) {
      for (auto* f : s.facts) {
        bool divides =
            f->kind == F_CONG && f->mod && f->mod->n[f->mod->root].k == N_VAR &&
            prime_vars.count(f->mod->n[f->mod->root].text) &&
            canon_of(f->forms[0].l) == np && canon_of(f->forms[0].r) == "0";
        bool prime =
            f->kind == F_MEM && f->set == "PP" && canon_of(f->forms[0].l) == np;
        if (divides || prime) {
          st.contradictory = true;
          return;
        }
      }
    }
    // A congruence next to its negation, the modulus a variable too ("a | n"
    // and, by minimality, "a !| n").
    for (auto* f : s.facts) {
      if (f->kind != F_CONG) {
        continue;
      }
      for (auto* n : s.facts) {
        Fact pos;
        if (n->kind == F_NCONG && (!added || f == added || n == added) &&
            negate(*n, pos) && same_fact(*f, pos)) {
          st.contradictory = true;
          return;
        }
      }
    }
    // Inequalities that cannot hold together ("x > 1" in a case "x < 0").
    if ((!added || added->kind == F_ORD) && order_contradiction(b)) {
      st.contradictory = true;
      return;
    }
    // Residues: no assignment satisfies the congruences and coprimality
    // facts ("2 | p", "2 | q" and gcd(p, q) = 1).
    if ((!added || added->kind == F_CONG || added->kind == F_NCONG ||
         gcd_fact(*added, nullptr, nullptr)) &&
        residue_contradiction(b)) {
      st.contradictory = true;
    }
  }

  bool same_value(const Scope& s, const Expr* a, const Expr* b) {
    return identically_zero(s, Term{{Form{a, b}}, nullptr});
  }

  // The negation of a fact, when it is a single fact.
  bool negate(const Fact& f, Fact& out) {
    out = f;
    switch (f.kind) {
      case F_EQ:
        out.kind = F_NE;
        return true;
      case F_NE:
        out.kind = F_EQ;
        return true;
      case F_CONG:
        out.kind = F_NCONG;
        return true;
      case F_NCONG:
        out.kind = F_CONG;
        return true;
      case F_MEM:
        out.kind = F_NMEM;
        return true;
      case F_NMEM:
        out.kind = F_MEM;
        return true;
      case F_ORD:
        out.op = f.op == R_LT   ? R_GE
                 : f.op == R_LE ? R_GT
                 : f.op == R_GT ? R_LE
                                : R_LT;
        return true;
    }
    return false;
  }

  // The goal as one fact, if it is one.
  // A minimal-counterexample block whose conditions only name its numbers
  // ("let $n$ be the smallest counterexample"): it assumes the contrary.
  bool names_only(int b) {
    if (g.branches[b].minimal.empty()) {
      return false;
    }
    for (int ci : branch_conds[b]) {
      if (!facts_of(g.claims[ci].stmt, g.claims[ci].line).empty()) {
        return false;
      }
    }
    return true;
  }

  bool goal_as_fact(Fact& out) {
    if (goal_is_cong) {
      out = goal_cong;
    } else if (goal_is_ord) {
      out = goal_ord;
    } else if (goal_is_fact) {
      out = goal_fact;
    } else if (goal_eq.size() == 1) {
      out = Fact();
      out.kind = F_EQ;
      out.forms = goal_eq;
    } else {
      return false;
    }
    return true;
  }

  void init_branch(int b) {
    br[b].ready = true;
    const ProofBranch& pb = g.branches[b];
    if (pb.parent < 0) {
      return;
    }
    if (pb.kind == B_CONTRA && (branch_conds[b].empty() || names_only(b))) {
      // "Assume the contrary": the negation of the goal.
      Fact gf, nf;
      if (goal_as_fact(gf) && negate(gf, nf)) {
        nf.line = pb.line;
        br[b].facts.push_back(nf);
      }
      return;
    }
    if (pb.kind != B_CASE || !branch_conds[b].empty()) {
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
    if (st.kind == S_MEM) {
      Fact f;
      f.kind = st.negated ? F_NMEM : F_MEM;
      f.set = st.set;
      f.forms = {Form{&st.expr, zero}};
      f.line = line;
      out.push_back(f);
      return out;
    }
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
    // "A = B in QQ": B, and every term equal to it, is in QQ.
    if (!c.mem_set.empty()) {
      for (int i = (int)c.terms.size() - 1; i >= 0; i--) {
        Fact f;
        f.kind = c.mem_neg ? F_NMEM : F_MEM;
        f.set = c.mem_set;
        f.forms = {Form{&c.terms[i], zero}};
        f.line = line;
        out.push_back(f);
        if (i == 0 || c.ops[i - 1] != R_EQ) {
          break;
        }
      }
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
      case R_NCONG:
        f.kind = a.op == R_CONG ? F_CONG : F_NCONG;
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
      const Expr* both = own(sum_of(*f->forms[0].l, *f->forms[0].r));
      mult.push_back(both);
      size_t d0 = mult.size();
      denominators_of(*f->forms[0].l, f->forms[0].l->root, mult);
      denominators_of(*f->forms[0].r, f->forms[0].r->root, mult);
      // Squaring and clearing the squared denominator at once:
      // sqrt(2) = p/q gives p^2 = 2q^2.
      for (size_t k = d0, n = mult.size(); k < n && k < d0 + 3; k++) {
        Expr sq;
        int a = copy_rec(*mult[k], mult[k]->root, sq);
        int c = copy_rec(*mult[k], mult[k]->root, sq);
        int lr = copy_rec(*both, both->root, sq);
        sq.n.push_back(Node{N_MUL, "", {lr, a, c}});
        sq.root = (int)sq.n.size() - 1;
        mult.push_back(own(sq));
      }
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
      // Cancelling what the facts say is nonzero, though the equation does
      // not show it as a factor: a (x^2 - y^2) + b (x - y) = 0 with x != y
      // gives a (x + y) + b = 0.
      int ne_seen = 0;
      for (auto* ne : s.facts) {
        if (ne->kind != F_NE || ne->forms.size() != 1 || ne_seen++ >= 8) {
          continue;
        }
        Expr dx;
        int l = copy_rec(*ne->forms[0].l, ne->forms[0].l->root, dx);
        int r = copy_rec(*ne->forms[0].r, ne->forms[0].r->root, dx);
        dx.n.push_back(Node{N_SUB, "", {l, r}});
        dx.root = (int)dx.n.size() - 1;
        const Expr* d = own(dx);
        if (proportional2(s, Term{{target}, d}, tf)) {
          out.tactic = T_DIVIDE;
          out.from = {f->line, ne->line};
          out.divisor = d;
          out.divisor_ok = true;
          return true;
        }
      }
    }
    return false;
  }

  bool identically_zero(const Scope& s, const Term& t) {
    for (uint64_t p : {p1, p2}) {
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
    for (uint64_t p : {p1, p2}) {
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
    int64_t ma = const_int(a.mod), mb = const_int(b.mod);
    // The same number, or the same expression (mod p, mod n + 1).
    bool same_mod = ma != 0 ? ma == mb
                            : mb == 0 && a.mod && b.mod &&
                                  canon_of(a.mod) == canon_of(b.mod);
    return same_mod &&
           same_or_negated(Term{a.forms, nullptr}, Term{b.forms, nullptr});
  }

  // The fact states the goal (one of its disjuncts, for an equation goal).
  bool fact_is_goal(const Fact& f) {
    if (f.kind == F_EQ) {
      for (auto& gf : goal_eq) {
        if (same_statement(f.forms[0], gf)) {
          return true;
        }
      }
      return false;
    }
    return (f.kind == F_OR && disjunction_covers(raw, f, goal_eq)) ||
           (goal_is_cong && f.kind == goal_cong.kind &&
            same_congruence(f, goal_cong)) ||
           (goal_is_ord && f.kind == F_ORD && same_order(f, goal_ord)) ||
           (goal_is_fact && same_fact(f, goal_fact));
  }

  bool claim_is_goal(const ProofClaim& cl) {
    for (auto& f : facts_of(cl.stmt, cl.line)) {
      if (fact_is_goal(f)) {
        return true;
      }
    }
    return false;
  }

  // Two facts say the same thing.
  bool same_kind_fact(const Fact& a, const Fact& b) {
    if (a.kind != b.kind || a.forms.size() != 1 || b.forms.size() != 1) {
      return false;
    }
    switch (a.kind) {
      case F_EQ:
        return same_statement(a.forms[0], b.forms[0]);
      case F_ORD:
        return same_order(a, b);
      case F_CONG:
      case F_NCONG:
        return same_congruence(a, b);
      default:
        return same_fact(a, b);
    }
  }

  // Swapping u and v maps the problem (its hypotheses and its goal) to
  // itself, so "without loss of generality u >= v" loses nothing.
  bool symmetric_in(const std::string& u, const std::string& v) {
    Fact gf;
    if (!goal_as_fact(gf)) {
      return false;
    }
    std::map<std::string, const Expr*> sw = {{u, var_expr(v)},
                                             {v, var_expr(u)}};
    Fact swapped = subst_fact(gf, sw, 0);
    if (!fact_is_goal(swapped)) {
      // Same sides up to rewriting: max(b, a) - (b + a)/2 is
      // max(a, b) - (a + b)/2 though |b - a| and |a - b| differ as text.
      if (swapped.kind != gf.kind || swapped.op != gf.op ||
          gf.forms.size() != 1 || swapped.forms.size() != 1) {
        return false;
      }
      auto diff = [&](const Form& f) {
        Expr d;
        int l = copy_rec(*f.l, f.l->root, d);
        int r = copy_rec(*f.r, f.r->root, d);
        d.n.push_back(Node{N_SUB, "", {l, r}});
        d.root = (int)d.n.size() - 1;
        return d;
      };
      Expr d1 = diff(gf.forms[0]);
      Expr d2 = diff(swapped.forms[0]);
      if (!identically_zero(raw, Term{{Form{&d1, &d2}}, nullptr})) {
        return false;
      }
    }
    std::vector<const Fact*> hyps;
    for (auto& f : state(0).facts) {
      if (f.line == 0) {
        hyps.push_back(&f);
      }
    }
    for (auto* h : hyps) {
      if (h->forms.size() != 1) {
        return false;
      }
      Fact s = subst_fact(*h, sw, 0);
      bool found = false;
      for (auto* k : hyps) {
        found = found || same_kind_fact(s, *k);
      }
      if (!found) {
        return false;
      }
    }
    return true;
  }

  // "Assume a >= b", "WLOG a >= b >= c": an order of distinct variables, all
  // non-strict and the same way, in a problem symmetric in each adjacent
  // pair.
  bool wlog_order(const ProofClaim& cl, std::string& vars) {
    const Statement& s = cl.stmt;
    if (s.kind != S_CHAIN || s.any.size() != 1) {
      return false;
    }
    const Chain& ch = s.any[0];
    std::set<std::string> seen;
    for (size_t i = 0; i < ch.terms.size(); i++) {
      const Node& r = ch.terms[i].n[ch.terms[i].root];
      if (r.k != N_VAR || params.count(r.text) || !seen.insert(r.text).second) {
        return false;
      }
      if (i > 0 && ((ch.ops[i - 1] != R_GE && ch.ops[i - 1] != R_LE) ||
                    ch.ops[i - 1] != ch.ops[0])) {
        return false;
      }
      vars += (i ? ", " : "") + r.text;
    }
    for (size_t i = 0; i + 1 < ch.terms.size(); i++) {
      const std::string& u = ch.terms[i].n[ch.terms[i].root].text;
      const std::string& v = ch.terms[i + 1].n[ch.terms[i + 1].root].text;
      if (!symmetric_in(u, v)) {
        return false;
      }
    }
    return ch.terms.size() >= 2;
  }

  // The alternatives of a disjunction of congruences, order-free; empty
  // when st is not one.
  std::string cong_or_key(const Statement& st) {
    if (st.kind != S_CHAIN || st.any.size() < 2) {
      return "";
    }
    std::vector<std::string> alts;
    for (auto& c : st.any) {
      if (c.terms.size() != 2 || !c.has_mod ||
          (c.ops[0] != R_CONG && c.ops[0] != R_NCONG)) {
        return "";
      }
      alts.push_back(std::to_string(c.ops[0]) + ":" +
                     canon_rec(c.terms[0], c.terms[0].root) + "|" +
                     canon_rec(c.terms[1], c.terms[1].root) + "|" +
                     canon_rec(c.modulus, c.modulus.root));
    }
    std::sort(alts.begin(), alts.end());
    std::string key;
    for (auto& a : alts) {
      key += a + ";";
    }
    return key;
  }

  // A fact with the proof's definitions put in ("p" for "Take $p = 7$").
  Fact unfold_fact(const Fact& f,
                   const std::map<std::string, const Expr*>& defs) {
    return subst_fact(f, defs, f.line);
  }

  bool goal_stated(int b, const std::vector<Form>& goal) {
    if (vacuous(b)) {
      return true;
    }
    if (goal_is_cong_or && cong_or_done.count(b)) {
      return true;
    }
    Scope s = scope(b);
    std::map<std::string, const Expr*> defs;
    for (auto* bd : s.binds) {
      defs[bd->var] = bd->def;
    }
    for (auto* f : s.facts) {
      if (f->line == 0) {
        continue;  // a hypothesis, not something the proof wrote
      }
      if (f->kind == F_EQ) {
        // d = 1 with d defined as gcd(n, n + 1) states gcd(n, n + 1) = 1.
        Form unfolded{own(expr_subst(*f->forms[0].l, defs)),
                      own(expr_subst(*f->forms[0].r, defs))};
        for (auto& gf : goal) {
          if (same_statement(f->forms[0], gf) ||
              (!defs.empty() && same_statement(unfolded, gf))) {
            return true;
          }
        }
      } else if (f->kind == F_OR && disjunction_covers(raw, *f, goal)) {
        return true;
      } else if (goal_is_cong && f->kind == goal_cong.kind &&
                 (same_congruence(*f, goal_cong) ||
                  (!defs.empty() &&
                   same_congruence(*f, unfold_fact(goal_cong, defs))))) {
        return true;
      } else if (goal_is_ord && f->kind == F_ORD &&
                 (same_order(*f, goal_ord) ||
                  (!defs.empty() &&
                   same_order(*f, unfold_fact(goal_ord, defs))))) {
        return true;
      } else if (goal_is_fact &&
                 (same_fact(*f, goal_fact) ||
                  (!defs.empty() &&
                   same_fact(*f, unfold_fact(goal_fact, defs))))) {
        return true;
      }
    }
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      if (g.groups[gid].parent != b || g.groups[gid].kind != G_CASES ||
          g.groups[gid].branches.empty()) {
        continue;
      }
      bool all = true;
      for (int child : g.groups[gid].branches) {
        // A case argued through a wrong step proves nothing, even when its
        // condition alone matches the goal.
        if (subtree_taint(child) != 0 || !goal_stated(child, goal)) {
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

  // Two facts say the same thing as written (compared like the goal).
  bool same_fact(const Fact& a, const Fact& b) {
    if (a.kind != b.kind) {
      return false;
    }
    switch (a.kind) {
      case F_EQ:
        return same_statement(a.forms[0], b.forms[0]);
      case F_NE:
        return proportional2(raw, Term{a.forms, nullptr},
                             Term{b.forms, nullptr});
      case F_CONG:
      case F_NCONG:
        return same_congruence(a, b);
      case F_ORD:
        return same_order(a, b);
      case F_MEM:
      case F_NMEM:
        return a.set == b.set && same_value(raw, a.forms[0].l, b.forms[0].l);
      case F_OR:
        return disjunction_covers(raw, a, b.forms) &&
               disjunction_covers(raw, b, a.forms);
    }
    return false;
  }

  // Branch b states fact t (not as a hypothesis), or every case of an
  // exhaustive split under b does, or b cannot happen.
  bool stated(int b, const Fact& t, const std::set<int>* skip = nullptr) {
    if (vacuous(b)) {
      return true;
    }
    Scope s = scope(b);
    for (auto* f : s.facts) {
      if (f->line != 0 && (!skip || !skip->count(f->line)) &&
          same_fact(*f, t)) {
        return true;
      }
    }
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.parent != b || gr.kind != G_CASES || gr.branches.empty()) {
        continue;
      }
      bool all = true;
      for (int child : gr.branches) {
        if (!stated(child, t, skip)) {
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
    if (span(ps, p1, prod, used) > 0 && span(ps, p2, prod, used) > 0) {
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
    if (vacuous(b)) {
      c.tactic = T_CONTRADICTION;
      return c;
    }
    Scope s = scope(b);
    std::vector<const Fact*> u1, u2;
    // A single disjunct: identity, rewrite or combination.
    for (auto& f : forms) {
      Term t{{f}, nullptr};
      int r1 = span(s, p1, t, u1);
      if (r1 > 0 && span(s, p2, t, u2) > 0) {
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
      int r1 = span(s, p1, prod, u1);
      if (r1 > 0 && span(s, p2, prod, u2) > 0) {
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
    } else if (!univ.empty() && instance(b, forms[0], c)) {
      return c;
    }
    if (forms.size() == 1 && telescoping(b, forms[0], c)) {
      return c;
    }
    if (forms.size() == 1 && sum_rewrite(b, forms[0], line, c)) {
      return c;
    }
    // By cases: every case of an exhaustive split under b proves it.
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.parent != b || gr.kind != G_CASES || gr.branches.empty() ||
          g.branches[gr.branches[0]].line >= line) {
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

  // e with every subtree whose canonical text is `target` replaced by
  // `with`; changed says whether any was.
  void replace_rec(const Expr& e, int id, const std::string& target,
                   const Expr& with, Expr& out, int& root, bool& changed) {
    if (canon_rec(e, id) == target) {
      int off = (int)out.n.size();
      for (const Node& x : with.n) {
        Node y(x.k, x.text, x.kids);
        for (auto& k : y.kids) {
          k += off;
        }
        out.n.push_back(std::move(y));
      }
      root = with.root + off;
      changed = true;
      return;
    }
    const Node& x = e.n[id];
    std::vector<int> kids;
    for (int k : x.kids) {
      int r;
      replace_rec(e, k, target, with, out, r, changed);
      kids.push_back(r);
    }
    out.n.push_back(Node(x.k, x.text, kids));
    root = (int)out.n.size() - 1;
  }

  Expr replaced(const Expr& e, const std::string& target, const Expr& with,
                bool& changed) {
    Expr out;
    replace_rec(e, e.root, target, with, out, out.root, changed);
    return out;
  }

  // A proven closed form "sum ... = F" is a rewrite rule: the claim with
  // that very sum replaced by F, checked again. So two known sums combine:
  // "1^3 + ... + n^3 = (1 + ... + n)^2" from both closed forms.
  bool sum_rewrite(int b, const Form& f, int line, Check& c) {
    if (rewrite_depth > 0) {
      return false;
    }
    Scope s = scope(b);
    Form cur = f;
    std::vector<int> from;
    bool any = false;
    for (auto* k : s.facts) {
      if (k->kind != F_EQ || k->forms.size() != 1) {
        continue;
      }
      for (int side = 0; side < 2; side++) {
        const Expr& se = *(side == 0 ? k->forms[0].l : k->forms[0].r);
        const Expr& fe = *(side == 0 ? k->forms[0].r : k->forms[0].l);
        int sk = se.n[se.root].k;
        if ((sk != N_SUM && sk != N_PROD) || expr_has(fe, fe.root, sk)) {
          continue;
        }
        std::string target = canon_rec(se, se.root);
        bool changed = false;
        Expr l = replaced(*cur.l, target, fe, changed);
        Expr r = replaced(*cur.r, target, fe, changed);
        if (changed) {
          cur = Form{own(l), own(r)};
          from.push_back(k->line);
          any = true;
        }
      }
    }
    if (!any) {
      return false;
    }
    rewrite_depth++;
    Check cc = verify(b, {cur}, line);
    rewrite_depth--;
    if (cc.tactic == T_NONE || cc.tactic == T_DIVIDE) {
      return false;
    }
    c.tactic = T_REWRITE;
    c.from = from;
    for (int x : cc.from) {
      c.from.push_back(x);
    }
    return true;
  }

  int rewrite_depth = 0;

  // a <kind> b as one expression: b's nodes appended after a's.
  static Expr join(const Expr& a, const Expr& b, int kind) {
    Expr o = a;
    int off = (int)o.n.size();
    for (const Node& x : b.n) {
      Node y(x.k, x.text, x.kids);
      for (auto& k : y.kids) {
        k += off;
      }
      o.n.push_back(std::move(y));
    }
    o.n.push_back(Node(kind, "", {a.root, b.root + off}));
    o.root = (int)o.n.size() - 1;
    return o;
  }

  // A closed form for a sum or a product (docs/proof-engine.md, 4k):
  // S(n) = sum_(i=a)^(n+c) f(i) equals F(n) when F(n) - F(n-1) = f(n+c)
  // identically and F at the first n (a single term) is f(a), for integer
  // n from there on; for a product, F(n) = F(n-1) f(n+c). That is the
  // induction, done once. The goal itself stated this way is not a proof.
  bool telescoping(int b, const Form& f, Check& c) {
    Fact gf;
    gf.kind = F_EQ;
    gf.forms = {f};
    bool goal = fact_is_goal(gf);
    for (int side = 0; side < 2; side++) {
      const Expr& se = *(side == 0 ? f.l : f.r);
      const Expr& fe = *(side == 0 ? f.r : f.l);
      const Node& s = se.n[se.root];
      if ((s.k != N_SUM && s.k != N_PROD) || expr_has(fe, fe.root, N_SUM) ||
          expr_has(fe, fe.root, N_PROD)) {
        continue;
      }
      bool prod = s.k == N_PROD;
      Expr lower = expr_sub(se, s.kids[0]);
      Expr upper = expr_sub(se, s.kids[1]);
      Rat lo;
      AngleForm uf;
      if (expr_rat(lower, {}, lo) != 1 || lo.d != 1 ||
          !expr_angle(upper, upper.root, uf) || uf.vars.size() != 1 ||
          uf.vars[0].second.n != 1 || uf.vars[0].second.d != 1 ||
          uf.pi.n != 0 || uf.c.d != 1) {
        continue;
      }
      const std::string& n = uf.vars[0].first;
      if (!ints.count(n)) {
        continue;
      }
      int64_t n0 = lo.n - uf.c.n;  // the n with a single term
      Fact from;
      from.kind = F_ORD;
      from.op = R_GE;
      from.forms = {Form{var_expr(n), num_expr(n0)}};
      if (!prove_fact(b, from)) {
        continue;
      }
      Expr body = expr_sub(se, s.kids[2]);
      if (goal && !summand_shown(body, s.text)) {
        continue;  // the goal stated as a known formula, nothing shown
      }
      Expr step = expr_subst(body, {{s.text, &upper}});
      Expr prev = expr_subst(fe, {{n, lin_comb({{1, var_expr(n)}}, -1, 1)}});
      Expr rhs = join(prev, step, prod ? N_MUL : N_ADD);
      Expr base_f = expr_subst(fe, {{n, num_expr(n0)}});
      Expr base_t = expr_subst(body, {{s.text, num_expr(lo.n)}});
      if (identically_zero(raw, Term{{Form{&fe, &rhs}}, nullptr}) &&
          identically_zero(raw, Term{{Form{&base_f, &base_t}}, nullptr})) {
        c.tactic = T_TELESCOPE;
        return true;
      }
    }
    return false;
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
    // Cheap facts first: a point fails on the first false fact, so the
    // expensive ones (sums, long products) are evaluated less often. The
    // order does not change which points pass.
    std::vector<const Fact*> by_size = s.facts;
    auto size_of = [](const Fact* f) {
      size_t n = f->mod ? f->mod->n.size() : 0;
      for (auto& fm : f->forms) {
        n += fm.l->n.size() + fm.r->n.size();
      }
      return n;
    };
    std::stable_sort(by_size.begin(), by_size.end(),
                     [&](const Fact* x, const Fact* y) {
                       return size_of(x) < size_of(y);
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
      bool ok = true;
      for (size_t i = 0; i < k; i++) {
        Rat x;
        rat_make(pt[i], den, x);
        v.push_back({s.free[i], x});
        // A declared prime takes prime values only.
        if (prime_vars.count(s.free[i])) {
          bool prime = x.d == 1 && x.n >= 2;
          for (int64_t d = 2; prime && d <= x.n / d; d++) {
            prime = x.n % d != 0;
          }
          ok = ok && prime;
        }
      }
      if (!ok) {
        continue;
      }
      for (auto* bd : s.binds) {
        Rat x;
        work++;
        if (rat_eval(*bd->def, v, x) != 1) {
          ok = false;
          break;
        }
        v.push_back({bd->var, x});
      }
      for (size_t i = 0; ok && i < by_size.size(); i++) {
        const Fact* f = by_size[i];
        bool any = false;
        // A fact about numbers alone (ln 2 > 0, sin 1 <= 1) does not depend
        // on the point: when it cannot be evaluated exactly it constrains
        // nothing here.
        if (closed_fact(*f) || f->always) {
          bool exact = true;
          for (auto& fm : f->forms) {
            Rat a, c;
            exact = exact && rat_eval(*fm.l, v, a) == 1 &&
                    rat_eval(*fm.r, v, c) == 1;
          }
          if (!exact) {
            continue;
          }
        }
        for (auto& fm : f->forms) {
          Rat a, c;
          work += 2;
          if (rat_eval(*fm.l, v, a) != 1 || rat_eval(*fm.r, v, c) != 1) {
            // An inequality with sin 2 or ln 3 in it: decided numerically
            // when well away from equality, otherwise the point is out.
            long double x = 0, y = 0;
            if (f->kind == F_ORD && approx(*fm.l, fm.l->root, x, &v) &&
                approx(*fm.r, fm.r->root, y, &v)) {
              long double d = x - y, scale = 1 + std::fabs(x) + std::fabs(y);
              if (std::fabs(d) > 1e-9L * scale) {
                bool holds =
                    (f->op == R_LT && d < 0) || (f->op == R_LE && d <= 0) ||
                    (f->op == R_GT && d > 0) || (f->op == R_GE && d >= 0);
                any |= holds;
                continue;
              }
            }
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
            case F_MEM:
            case F_NMEM: {
              // Every value here is rational.
              bool in_set = f->set == "QQ" || f->set == "RR" ||
                            (f->set == "ZZ" && a.d == 1) ||
                            (f->set == "NN" && a.d == 1 && a.n >= 0);
              any |= f->kind == F_MEM ? in_set : !in_set;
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
      std::string val = rat_text(p.second);
      if (half_now.count(p.first)) {
        // The angle whose half has tangent t.
        val = p.second.n == 0                         ? "0"
              : (p.second.d == 1 && p.second.n == 1)  ? "pi/2"
              : (p.second.d == 1 && p.second.n == -1) ? "-pi/2"
                                                      : "2 arctan(" + val + ")";
      }
      o += (first ? "" : ",") + json_quote(p.first) + ":" + json_quote(val);
      first = false;
    }
    return o + "}";
  }

  // ---------------------------------------- trigonometric counterexamples
  //
  // A variable that appears only inside sin, cos, ... can be any angle; at
  // x = 2 arctan t with t rational, every sine and cosine of an integer
  // combination of such angles (and of multiples of pi/2) is rational, so
  // the exact search can refute a false trigonometric step.
  std::set<std::string> half_now;

  void trig_only_scan(const Expr& e, int id, bool inside,
                      std::set<std::string>& ins, std::set<std::string>& outs) {
    const Node& x = e.n[id];
    if (x.k == N_VAR) {
      (inside ? ins : outs).insert(x.text);
      return;
    }
    bool trig = x.k == N_CALL && is_trig_call(x.text);
    for (int k : x.kids) {
      trig_only_scan(e, k, inside || trig, ins, outs);
    }
  }

  std::set<std::string> half_angle_vars(int b, const std::vector<Form>& forms) {
    std::set<std::string> ins, outs;
    auto add = [&](const Expr* e) {
      trig_only_scan(*e, e->root, false, ins, outs);
    };
    for (auto& f : forms) {
      add(f.l);
      add(f.r);
    }
    Scope s = scope(b);
    for (auto* k : s.facts) {
      for (auto& fm : k->forms) {
        add(fm.l);
        add(fm.r);
      }
    }
    for (auto* bd : s.binds) {
      add(bd->def);
      outs.insert(bd->var);
    }
    std::set<std::string> half;
    for (auto& v : ins) {
      if (!outs.count(v)) {
        half.insert(v);
      }
    }
    return half;
  }

  // Runs a counterexample search with half-angle values switched on.
  template <class F>
  bool with_half_angles(int b, const std::vector<Form>& forms, F search_fn) {
    half_now = trig_n || !angle_vars.empty() ? half_angle_vars(b, forms)
                                             : std::set<std::string>();
    expr_half_angles(half_now.empty() ? nullptr : &half_now);
    bool found = search_fn();
    expr_half_angles(nullptr);
    if (!found) {
      half_now.clear();
    }
    return found;
  }

  // floor or ceil somewhere in the forms: integers alone may not break a
  // false claim (floor(x + 1/2) = floor(x) holds at every integer).
  static bool rounding(const std::vector<Form>& forms) {
    for (auto& f : forms) {
      for (const Expr* e : {f.l, f.r}) {
        for (auto& x : e->n) {
          if (x.k == N_CALL && (x.text == "floor" || x.text == "ceil")) {
            return true;
          }
        }
      }
    }
    return false;
  }

  static bool closed_fact(const Fact& f) {
    std::set<std::string> fv;
    for (auto& fm : f.forms) {
      vars_rec(*fm.l, fm.l->root, fv);
      vars_rec(*fm.r, fm.r->root, fv);
    }
    if (f.mod) {
      vars_rec(*f.mod, f.mod->root, fv);
    }
    return fv.empty();
  }

  // A point where every disjunct is defined and false.
  bool counterexample(int b, const std::vector<Form>& forms, Step& st) {
    RatVals v;
    Rat lhs, rhs;
    bool found = false;
    for (int den : {1, 2, 3}) {
      if (found || (den > 1 && !rounding(forms))) {
        break;
      }
      found = with_half_angles(b, forms, [&]() {
        return search(
            b,
            [&](const RatVals& vals) {
              for (auto& f : forms) {
                Rat a, c;
                if (rat_eval(*f.l, vals, a) != 1 ||
                    rat_eval(*f.r, vals, c) != 1 || rat_cmp(a, c) == 0) {
                  return false;
                }
                lhs = a;
                rhs = c;
              }
              return true;
            },
            v, den);
      });
    }
    if (found) {
      st.witness = vals_json(v);
      half_now.clear();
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

  // The value of e mod m at integer values v, for integer polynomials whose
  // exponents are nonnegative integers (2^n included); false for anything
  // else (division, roots, functions, sums).
  static bool modval(const Expr& e, int id, const RatVals& v, int64_t m,
                     int64_t& out) {
    const Node& x = e.n[id];
    switch (x.k) {
      case N_NUM: {
        if (x.text.find('.') != std::string::npos || x.text.size() > 18) {
          return false;
        }
        int64_t r = 0;
        for (char c : x.text) {
          r = (int64_t)(((i128)r * 10 + (c - '0')) % m);
        }
        out = r;
        return true;
      }
      case N_VAR:
        for (auto it = v.rbegin(); it != v.rend(); ++it) {
          if (it->first == x.text) {
            if (it->second.d != 1) {
              return false;
            }
            out = ((it->second.n % m) + m) % m;
            return true;
          }
        }
        return false;
      case N_ADD:
      case N_MUL: {
        int64_t acc = x.k == N_ADD ? 0 : 1 % m;
        for (int k : x.kids) {
          int64_t t;
          if (!modval(e, k, v, m, t)) {
            return false;
          }
          acc = x.k == N_ADD ? (acc + t) % m : (int64_t)((i128)acc * t % m);
        }
        out = acc;
        return true;
      }
      case N_SUB: {
        int64_t a, b;
        if (!modval(e, x.kids[0], v, m, a) || !modval(e, x.kids[1], v, m, b)) {
          return false;
        }
        out = ((a - b) % m + m) % m;
        return true;
      }
      case N_NEG: {
        int64_t a;
        if (!modval(e, x.kids[0], v, m, a)) {
          return false;
        }
        out = (m - a) % m;
        return true;
      }
      case N_POW: {
        int64_t b;
        Rat k;
        if (!modval(e, x.kids[0], v, m, b) ||
            rat_eval(e, x.kids[1], v, k) != 1 || k.d != 1 || k.n < 0) {
          return false;
        }
        int64_t r = 1 % m, base = b;
        for (int64_t ex = k.n; ex > 0; ex >>= 1) {
          if (ex & 1) {
            r = (int64_t)((i128)r * base % m);
          }
          base = (int64_t)((i128)base * base % m);
        }
        out = r;
        return true;
      }
      case N_SUM:
      case N_PROD: {
        // Bounds that are numbers here: 6! = prod_(i=1)^6 i (Wilson).
        Rat lo, hi;
        if (rat_eval(e, x.kids[0], v, lo) != 1 ||
            rat_eval(e, x.kids[1], v, hi) != 1 || lo.d != 1 || hi.d != 1 ||
            hi.n - lo.n > 100000) {
          return false;
        }
        int64_t acc = x.k == N_SUM ? 0 : 1 % m;
        RatVals w = v;
        w.push_back({x.text, Rat{0, 1}});
        for (int64_t i = lo.n; i <= hi.n; i++) {
          w.back().second = Rat{i, 1};
          int64_t t;
          if (!modval(e, x.kids[2], w, m, t)) {
            return false;
          }
          acc = x.k == N_SUM ? (acc + t) % m : (int64_t)((i128)acc * t % m);
        }
        out = acc;
        return true;
      }
      default:
        return false;
    }
  }

  // (l - r) mod m in [0, m), or -1 if it is not an integer at this point.
  static int64_t residue(const Form& f, const RatVals& v, int64_t m) {
    int64_t a, b;
    if (modval(*f.l, f.l->root, v, m, a) && modval(*f.r, f.r->root, v, m, b)) {
      return ((a - b) % m + m) % m;
    }
    // Divisions such as n(n + 1)/2: exact values (the residues enumerated
    // are fine enough, see all_residues). Roots, functions and sums have no
    // meaning at a residue.
    for (const Expr* e : {f.l, f.r}) {
      if (expr_has(*e, e->root, N_CALL) || expr_has(*e, e->root, N_SUM) ||
          expr_has(*e, e->root, N_PROD)) {
        return -1;
      }
    }
    Rat x, y, d;
    if (rat_eval(*f.l, v, x) != 1 || rat_eval(*f.r, v, y) != 1 ||
        !rat_sub(x, y, d) || d.d != 1) {
      return -1;
    }
    return ((d.n % m) + m) % m;
  }

  static void vars_of(const Form& f, std::set<std::string>& out) {
    vars_rec(*f.l, f.l->root, out);
    vars_rec(*f.r, f.r->root, out);
  }

  // Least common multiple of the constant denominators in e; -1 if some
  // denominator is not a constant.
  int64_t denominators(const Expr& e, int id) {
    const Node& x = e.n[id];
    int64_t acc = 1;
    if (x.k == N_DIV) {
      std::set<std::string> dv;
      vars_rec(e, x.kids[1], dv);
      Rat d;
      if (!dv.empty() || rat_eval(e, x.kids[1], {}, d) != 1 || d.d != 1 ||
          d.n == 0) {
        return -1;
      }
      acc = d.n < 0 ? -d.n : d.n;
    }
    for (int k : x.kids) {
      int64_t c = denominators(e, k);
      if (c < 0) {
        return -1;
      }
      acc = lcm_of(acc, c);
      if (acc > 100000) {
        return -1;
      }
    }
    return acc;
  }

  // gcd(a, b) = 1, with a and b integer polynomials: coprimality, which
  // the residue search uses (no prime divides both).
  bool gcd_fact(const Fact& f, const Expr** a, const Expr** b) {
    if (f.kind != F_EQ) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr* gc = side == 0 ? f.forms[0].l : f.forms[0].r;
      const Expr* one = side == 0 ? f.forms[0].r : f.forms[0].l;
      const Node& r = gc->n[gc->root];
      if (r.k != N_CALL || r.text != "gcd" || r.kids.size() != 2 ||
          const_int(one) != 1) {
        continue;
      }
      Rat v;
      RatVals vals;
      for (auto& p : in.params) {
        vals.push_back({p.name, Rat{p.v, 1}});
      }
      if (rat_eval(*one, vals, v) != 1 || v.n != 1 || v.d != 1) {
        continue;
      }
      if (a) {
        *a = own(expr_sub(*gc, r.kids[0]));
        *b = own(expr_sub(*gc, r.kids[1]));
      }
      return true;
    }
    return false;
  }

  // Carmichael's function: the exponent of the group of units mod n.
  static int64_t carmichael(int64_t n) {
    int64_t acc = 1;
    for (int64_t p = 2; p * p <= n; p++) {
      if (n % p != 0) {
        continue;
      }
      int64_t pk = 1;
      int e = 0;
      while (n % p == 0) {
        n /= p;
        pk *= p;
        e++;
      }
      int64_t l = pk / p * (p - 1);
      if (p == 2 && e >= 3) {
        l /= 2;
      }
      acc = lcm_of(acc, l);
    }
    if (n > 1) {
      acc = lcm_of(acc, n - 1);
    }
    return acc;
  }

  // Calls pred on every assignment of residues mod w to the integer
  // variables of `exprs` (and of the substitutions they rely on) that is
  // consistent with the scope's facts, as far as residues mod w decide them.
  // pred returns 1 (holds), 0 (fails) or -1 (cannot tell). The result is 1
  // if pred held everywhere, 0 if it failed somewhere, -1 if the question
  // cannot be decided this way (`why` says why).
  //
  // Values are enumerated more finely when needed: modulo w * D when
  // constant denominators D occur (n(n + 1)/2 mod 2 depends on n mod 4),
  // and over 0 .. L + lcm(w, λ(w)) - 1 for a variable in an exponent, which
  // covers every pattern of (n mod w, b^n mod w) for n >= 0. Exponents are
  // taken to be nonnegative integers.
  template <typename Pred>
  int all_residues(const Scope& s, const std::vector<const Expr*>& exprs,
                   int64_t w, Pred pred, std::string& why) {
    std::set<std::string> need;
    for (auto* e : exprs) {
      vars_rec(*e, e->root, need);
    }
    // A bound variable needs the variables of its definition.
    auto close_binds = [&]() {
      for (size_t round = 0; round <= s.binds.size(); round++) {
        for (auto it = s.binds.rbegin(); it != s.binds.rend(); ++it) {
          if (need.count((*it)->var)) {
            vars_rec(*(*it)->def, (*it)->def->root, need);
          }
        }
      }
    };
    close_binds();
    // Facts linking these variables to other integers join in, so that
    // p^2 = 2q^2 tells 2 | p^2 something: their variables are enumerated
    // too, while the search stays small.
    for (int round = 0; round < 4; round++) {
      bool grew = false;
      for (auto* f : s.facts) {
        if (f->kind != F_EQ && f->kind != F_OR && f->kind != F_CONG &&
            f->kind != F_NCONG) {
          continue;
        }
        std::set<std::string> fv;
        bool poly = true;
        const Expr *ga = nullptr, *gb = nullptr;
        if (gcd_fact(*f, &ga, &gb)) {
          vars_rec(*ga, ga->root, fv);
          vars_rec(*gb, gb->root, fv);
        } else {
          for (auto& fm : f->forms) {
            vars_of(fm, fv);
            for (const Expr* e : {fm.l, fm.r}) {
              poly = poly && !expr_has(*e, e->root, N_CALL) &&
                     !expr_has(*e, e->root, N_SUM) &&
                     !expr_has(*e, e->root, N_PROD);
            }
          }
        }
        bool touches = false, integer = true, inside_need = true;
        for (auto& v : fv) {
          touches = touches || need.count(v) > 0;
          integer = integer && (ints.count(v) > 0 || params.count(v) > 0);
          inside_need =
              inside_need && (need.count(v) > 0 || params.count(v) > 0);
        }
        size_t after = need.size();
        for (auto& v : fv) {
          after += need.count(v) == 0 && params.count(v) == 0;
        }
        double space = 1;
        for (size_t i = 0; i < after; i++) {
          space *= (double)w;
        }
        if (!poly || !touches || !integer || inside_need || after > 6 ||
            space > 1e5) {
          continue;
        }
        need.insert(fv.begin(), fv.end());
        grew = true;
      }
      if (!grew) {
        break;
      }
      close_binds();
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

    // Facts usable mod w: equations, disjunctions of equations, and
    // congruences whose modulus divides w, over variables we enumerate;
    // coprimality facts gcd(a, b) = 1.
    struct Use {
      const Fact* f;
      int64_t m;
    };

    std::vector<Use> uses;
    std::vector<std::pair<const Expr*, const Expr*>> coprime;
    int64_t den = 1;
    for (auto* e : exprs) {
      int64_t d = denominators(*e, e->root);
      if (d < 0) {
        why = "a denominator here is not a constant";
        return -1;
      }
      den = lcm_of(den, d);
    }
    for (auto* f : s.facts) {
      int64_t m = w;
      const Expr *ga = nullptr, *gb = nullptr;
      bool is_gcd = gcd_fact(*f, &ga, &gb);
      if (f->kind == F_CONG || f->kind == F_NCONG) {
        m = const_int(f->mod);
        if (m == 0 || w % m != 0) {
          continue;
        }
      } else if (!is_gcd && f->kind != F_EQ && f->kind != F_OR) {
        continue;
      }
      std::set<std::string> fv;
      if (is_gcd) {
        vars_rec(*ga, ga->root, fv);
        vars_rec(*gb, gb->root, fv);
      } else {
        for (auto& fm : f->forms) {
          vars_of(fm, fv);
        }
      }
      bool covered = true;
      for (auto& v : fv) {
        covered = covered && (need.count(v) > 0 || params.count(v) > 0);
      }
      if (!covered) {
        continue;
      }
      if (is_gcd) {
        coprime.push_back({ga, gb});
        continue;
      }
      int64_t d = 1;
      for (auto& fm : f->forms) {
        for (const Expr* e : {fm.l, fm.r}) {
          int64_t c = denominators(*e, e->root);
          d = c < 0 || d < 0 ? -1 : lcm_of(d, c);
        }
      }
      if (d < 0 || lcm_of(den, d) * w > 100000) {
        continue;  // cannot be used at this precision
      }
      den = lcm_of(den, d);
      uses.push_back({f, m});
    }
    int64_t wd = w * den;
    if (wd > 100000) {
      why = "too many residues to check (mod " + std::to_string(wd) + ")";
      return -1;
    }
    // Primes of w, for coprimality.
    std::vector<int64_t> primes;
    {
      int64_t n = w;
      for (int64_t p = 2; p * p <= n; p++) {
        if (n % p == 0) {
          primes.push_back(p);
          while (n % p == 0) {
            n /= p;
          }
        }
      }
      if (n > 1) {
        primes.push_back(n);
      }
    }
    // Range of each variable: residues mod w*D, or 0 .. L + lcm(w*D, λ) - 1
    // for a variable in an exponent.
    std::vector<int64_t> range;
    double space = 1;
    for (auto& v : free) {
      int64_t r = wd;
      if (exp_vars.count(v)) {
        int64_t L = 0, n = wd;
        for (int64_t p = 2; p * p <= n; p++) {
          int64_t e = 0;
          while (n % p == 0) {
            n /= p;
            e++;
          }
          L = std::max(L, e);
        }
        L = std::max<int64_t>(L, n > 1 ? 1 : 0);
        r = L + lcm_of(wd, carmichael(wd));
      }
      range.push_back(r);
      space *= (double)r;
    }
    if (space > 1e6) {
      why = "too many residues to check (mod " + std::to_string(wd) + ")";
      return -1;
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
      bool ok = true;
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
      for (auto& cp : coprime) {
        for (int64_t p : primes) {
          spend(2);
          int64_t ra = residue(Form{cp.first, zero}, v, p);
          int64_t rb = residue(Form{cp.second, zero}, v, p);
          if (ra == 0 && rb == 0) {
            ok = false;  // p divides both
          }
        }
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
      while (i < cur.size() && cur[i] == range[i] - 1) {
        cur[i] = 0;
        i++;
      }
      if (i == cur.size()) {
        return 1;
      }
      cur[i]++;
    }
  }

  // No assignment of residues satisfies the congruences and coprimality
  // facts of branch b: it cannot happen.
  bool residue_contradiction(int b) {
    Scope s = scope(b);
    std::vector<const Expr*> exprs;
    int64_t w = 1;
    bool any = false;
    for (auto* f : s.facts) {
      const Expr *ga = nullptr, *gb = nullptr;
      if (f->kind == F_CONG || f->kind == F_NCONG) {
        int64_t m = const_int(f->mod);
        if (m == 0 || lcm_of(w, m) > 10000) {
          continue;
        }
        w = lcm_of(w, m);
        exprs.push_back(f->forms[0].l);
        exprs.push_back(f->forms[0].r);
        any = true;
      } else if (gcd_fact(*f, &ga, &gb)) {
        exprs.push_back(ga);
        exprs.push_back(gb);
      }
    }
    if (!any) {
      return false;
    }
    std::string why;
    return all_residues(
               s, exprs, w,
               [](const RatVals&) {
                 return 0;
               },
               why) == 1;
  }

  // ------------------------------------- trigonometric equations, bounded
  //
  // x = c1 or x = c2 ... from sin x = s (cos, tan) and a <= x < b with
  // numbers a, b (docs/proof-engine.md, 4i): the solutions in the interval
  // are computed, and the claim must list exactly them. A solution at an
  // open end, or a value too close to tell, leaves the step to review.
  bool trig_interval(int b, const std::vector<Form>& forms, Check& out) {
    // The claim: one variable set to numbers.
    std::string var;
    std::vector<long double> claimed;
    for (auto& f : forms) {
      const Expr* side = nullptr;
      const Expr* val = nullptr;
      for (int s = 0; s < 2; s++) {
        const Expr* e = s == 0 ? f.l : f.r;
        if (e->n[e->root].k == N_VAR) {
          side = e;
          val = s == 0 ? f.r : f.l;
        }
      }
      long double v;
      if (!side || !approx(*val, val->root, v)) {
        return false;
      }
      const std::string& name = side->n[side->root].text;
      if (!var.empty() && var != name) {
        return false;
      }
      var = name;
      claimed.push_back(v);
    }
    // The equation and the interval.
    Scope s = scope(b);
    std::string fn;
    long double value = 0, lo = 0, hi = 0;
    bool have_lo = false, have_hi = false, lo_open = false, hi_open = false;
    for (auto* x : s.facts) {
      if (x->forms.size() != 1) {
        continue;
      }
      const Form& fm = x->forms[0];
      if (x->kind == F_EQ && fn.empty()) {
        for (int k = 0; k < 2; k++) {
          const Expr* e = k == 0 ? fm.l : fm.r;
          const Expr* o = k == 0 ? fm.r : fm.l;
          const Node& c = e->n[e->root];
          long double v;
          if (c.k == N_CALL && c.kids.size() == 1 &&
              (c.text == "sin" || c.text == "cos" || c.text == "tan") &&
              e->n[c.kids[0]].k == N_VAR && e->n[c.kids[0]].text == var &&
              approx(*o, o->root, v)) {
            fn = c.text;
            value = v;
          }
        }
      }
      if (x->kind == F_ORD) {
        // var op number, or number op var.
        for (int k = 0; k < 2; k++) {
          const Expr* e = k == 0 ? fm.l : fm.r;
          const Expr* o = k == 0 ? fm.r : fm.l;
          long double v;
          if (e->n[e->root].k != N_VAR || e->n[e->root].text != var ||
              !approx(*o, o->root, v)) {
            continue;
          }
          int op = x->op;
          if (k == 1) {  // number op var: flip
            op = op == R_LT   ? R_GT
                 : op == R_LE ? R_GE
                 : op == R_GT ? R_LT
                              : R_LE;
          }
          if ((op == R_GT || op == R_GE) && (!have_lo || v > lo)) {
            lo = v;
            have_lo = true;
            lo_open = op == R_GT;
          } else if ((op == R_LT || op == R_LE) && (!have_hi || v < hi)) {
            hi = v;
            have_hi = true;
            hi_open = op == R_LT;
          }
        }
      }
    }
    if (fn.empty() || !have_lo || !have_hi || hi - lo > 200 || hi < lo) {
      return false;
    }
    const long double pi = 3.14159265358979323846L, eps = 1e-9L;
    std::vector<long double> base;
    long double period = 2 * pi;
    if (fn == "sin" || fn == "cos") {
      if (std::fabs(value) > 1 + eps) {
        base.clear();
      } else {
        long double v = std::max(-1.0L, std::min(1.0L, value));
        long double a = fn == "sin" ? std::asin(v) : std::acos(v);
        base = fn == "sin" ? std::vector<long double>{a, pi - a}
                           : std::vector<long double>{a, -a};
      }
    } else {
      base = {std::atan(value)};
      period = pi;
    }
    std::vector<long double> sols;
    for (long double a : base) {
      long double k0 = std::floor((lo - a) / period) - 1;
      for (long double k = k0; a + k * period <= hi + 1; k += 1) {
        long double t = a + k * period;
        bool at_lo = std::fabs(t - lo) < eps, at_hi = std::fabs(t - hi) < eps;
        if ((at_lo && lo_open) || (at_hi && hi_open)) {
          continue;
        }
        if (t < lo - eps || t > hi + eps) {
          continue;
        }
        bool dup = false;
        for (auto u : sols) {
          dup = dup || std::fabs(u - t) < eps;
        }
        if (!dup) {
          sols.push_back(t);
        }
      }
    }
    // The claim lists exactly the solutions.
    for (auto c : claimed) {
      bool hit = false;
      for (auto t : sols) {
        hit = hit || std::fabs(c - t) < eps;
      }
      if (!hit) {
        return false;
      }
    }
    for (auto t : sols) {
      bool hit = false;
      for (auto c : claimed) {
        hit = hit || std::fabs(c - t) < eps;
      }
      if (!hit) {
        return false;
      }
    }
    if (sols.empty()) {
      return false;
    }
    out.tactic = T_NUMERIC;
    out.note = "the solutions of " + fn + " " + var + " = " +
               std::to_string((double)value) + " in the interval";
    return true;
  }

  // ---------------------------- trigonometric equations, all solutions
  //
  // x = c + p k (or several such families) from sin x = s (cos, tan), k a
  // new integer the line declares ("k in ZZ", "for some integer k"):
  // docs/proof-engine.md, 4i. Both sides are periodic, so they are
  // compared numerically over a window longer than their common period.

  std::set<std::string> int_params;  // k in x = pi/6 + 2 k pi

  // The proof's line says "integer" ("for some integer k"; Romanian
  // "intreg").
  bool line_says_integer(int want) const {
    const std::string& t = in.text;
    int line = 1;
    size_t at = 0;
    while (line < want && at != std::string::npos) {
      at = t.find('\n', at);
      if (at != std::string::npos) {
        at++;
      }
      line++;
    }
    if (at == std::string::npos) {
      return false;
    }
    size_t nl = t.find('\n', at);
    std::string prose = proof_fold_prose(
        t.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
    return prose.find("integer") != std::string::npos ||
           prose.find("intreg") != std::string::npos;
  }

  // Unknown variables a claim may introduce as integer parameters: the
  // same line declares them ("$k in ZZ$") or says "integer".
  void introduce_parameters(const ProofClaim& cl) {
    std::set<std::string> vs;
    std::vector<const Expr*> es;
    exprs_of(cl.stmt, es);
    for (auto* e : es) {
      vars_rec(*e, e->root, vs);
    }
    bool says_integer = line_says_integer(cl.line);
    for (auto& v : vs) {
      if (params.count(v) || v.size() != 1 || int_params.count(v) ||
          std::find(in.spec.find.begin(), in.spec.find.end(), v) !=
              in.spec.find.end()) {
        continue;
      }
      // Prose ("for some integer k") introduces only a new variable; a
      // declaration on the same line may have been read before this claim.
      bool declared = says_integer && !allowed.count(v);
      for (auto& other : g.claims) {
        if (other.line != cl.line) {
          continue;
        }
        const Statement& sm = other.stmt;
        if (sm.kind == S_DECL && (sm.set == "ZZ" || sm.set == "NN") &&
            std::find(sm.vars.begin(), sm.vars.end(), v) != sm.vars.end()) {
          declared = true;
        }
        if (sm.kind == S_MEM && !sm.negated && sm.set == "ZZ" &&
            sm.expr.n[sm.expr.root].k == N_VAR &&
            sm.expr.n[sm.expr.root].text == v) {
          declared = true;
        }
        // "for some integer $k$": the bare $k$ is read as its own claim.
        if (says_integer && sm.kind == S_EXPR &&
            sm.expr.n[sm.expr.root].k == N_VAR &&
            sm.expr.n[sm.expr.root].text == v) {
          declared = true;
        }
      }
      if (declared) {
        allowed.insert(v);
        ints.insert(v);
        int_params.insert(v);
      }
    }
  }

  // e = c + p k with k the one parameter in it: c, p, and k.
  bool family_of(const Expr& e, long double& c, long double& p,
                 std::string& k) {
    std::set<std::string> vs;
    vars_rec(e, e.root, vs);
    std::vector<std::string> ks;
    for (auto& v : vs) {
      if (int_params.count(v)) {
        ks.push_back(v);
      } else if (!params.count(v)) {
        return false;
      }
    }
    if (ks.size() != 1) {
      return false;
    }
    k = ks[0];
    long double at[3];
    for (int i = 0; i < 3; i++) {
      RatVals v{{k, Rat{i, 1}}};
      for (auto& pr : in.params) {
        v.push_back({pr.name, Rat{pr.v, 1}});
      }
      if (!approx(e, e.root, at[i], &v)) {
        return false;
      }
    }
    c = at[0];
    p = at[1] - at[0];
    return std::fabs((at[2] - at[1]) - p) < 1e-9L && std::fabs(p) > 1e-6L;
  }

  bool trig_family(int b, const std::vector<Form>& forms, Check& out) {
    const long double pi = 3.14159265358979323846L, eps = 1e-9L;
    std::string var;
    std::vector<std::pair<long double, long double>> fams;  // c, p
    for (auto& f : forms) {
      const Expr* side = nullptr;
      const Expr* val = nullptr;
      for (int s = 0; s < 2; s++) {
        const Expr* e = s == 0 ? f.l : f.r;
        if (e->n[e->root].k == N_VAR && !int_params.count(e->n[e->root].text)) {
          side = e;
          val = s == 0 ? f.r : f.l;
        }
      }
      long double c, p;
      std::string k;
      if (!side || !family_of(*val, c, p, k)) {
        return false;
      }
      const std::string& name = side->n[side->root].text;
      if (!var.empty() && var != name) {
        return false;
      }
      var = name;
      // p a rational multiple of pi with a small denominator.
      long double r = p / pi;
      bool small = false;
      for (int d = 1; d <= 12 && !small; d++) {
        small = std::fabs(r * d - std::round(r * d)) < 1e-9L;
      }
      if (!small) {
        return false;
      }
      fams.push_back({c, std::fabs(p)});
    }
    // The equation.
    std::string fn;
    long double value = 0;
    for (auto* x : scope(b).facts) {
      if (x->kind != F_EQ || x->forms.size() != 1) {
        continue;
      }
      for (int k = 0; k < 2 && fn.empty(); k++) {
        const Expr* e = k == 0 ? x->forms[0].l : x->forms[0].r;
        const Expr* o = k == 0 ? x->forms[0].r : x->forms[0].l;
        const Node& c = e->n[e->root];
        long double v;
        if (c.k == N_CALL && c.kids.size() == 1 &&
            (c.text == "sin" || c.text == "cos" || c.text == "tan") &&
            e->n[c.kids[0]].k == N_VAR && e->n[c.kids[0]].text == var &&
            approx(*o, o->root, v)) {
          fn = c.text;
          value = v;
        }
      }
    }
    if (fn.empty()) {
      return false;
    }
    // The true solutions, and the claimed ones, on [-90, 90]; compared on
    // [-80, 80], longer than any common period allowed above.
    std::vector<long double> base;
    long double period = 2 * pi;
    if (fn == "tan") {
      base = {std::atan(value)};
      period = pi;
    } else if (std::fabs(value) <= 1 + eps) {
      long double v = std::max(-1.0L, std::min(1.0L, value));
      long double a = fn == "sin" ? std::asin(v) : std::acos(v);
      base = fn == "sin" ? std::vector<long double>{a, pi - a}
                         : std::vector<long double>{a, -a};
    }
    auto expand = [&](long double c, long double p) {
      std::vector<long double> vals;
      long double k0 = std::floor((-90 - c) / p);
      for (long double k = k0; c + k * p <= 90; k += 1) {
        vals.push_back(c + k * p);
      }
      return vals;
    };
    std::vector<long double> truth, claim;
    for (long double a : base) {
      for (auto t : expand(a, period)) {
        truth.push_back(t);
      }
    }
    for (auto& f : fams) {
      for (auto t : expand(f.first, f.second)) {
        claim.push_back(t);
      }
    }
    auto covers = [&](const std::vector<long double>& from,
                      const std::vector<long double>& in_set) {
      for (auto t : from) {
        if (t < -80 || t > 80) {
          continue;
        }
        bool hit = false;
        for (auto u : in_set) {
          hit = hit || std::fabs(t - u) < eps;
        }
        if (!hit) {
          return false;
        }
      }
      return true;
    };
    if (truth.empty() || !covers(truth, claim) || !covers(claim, truth)) {
      return false;
    }
    out.tactic = T_NUMERIC;
    out.note = "the general solution of " + fn + " " + var;
    return true;
  }

  // ------------------------------------------------- synthetic geometry
  //
  // docs/proof-engine.md, 4v: a step about points holds when it holds in
  // every configuration sampled from the facts known so far (geometry.h).

  // Sampled configurations, by the facts and variables they were drawn for.
  std::map<std::string, std::vector<GeoEnv>> geo_cache;

  bool geo_claim(const std::vector<Form>& forms) const {
    if (!in.spec.geometry) {
      return false;
    }
    for (auto& f : forms) {
      if (geo_mentions(*f.l, f.l->root) || geo_mentions(*f.r, f.r->root)) {
        return true;
      }
    }
    return false;
  }

  // 1: true in every sampled configuration; 0: false in one, which goes to
  // st.witness; -1: too few configurations, or the claim is undefined in
  // one. any: the relations are alternatives, else all must hold.
  int geometry_check(int b, const std::vector<GeoRel>& claim, bool any,
                     Step& st) {
    Scope s = scope(b);
    std::vector<GeoRel> facts;
    std::set<std::string> vars;
    std::string key;
    auto note = [&](const GeoRel& r) {
      facts.push_back(r);
      vars_rec(*r.l, r.l->root, vars);
      vars_rec(*r.r, r.r->root, vars);
      key += std::to_string(r.op) + ":" + canon_rec(*r.l, r.l->root) + "," +
             canon_rec(*r.r, r.r->root) + ";";
    };
    for (auto* bd : s.binds) {
      note(GeoRel{var_expr(bd->var), bd->def, R_EQ});
    }
    for (auto* f : s.facts) {
      if ((f->kind != F_EQ && f->kind != F_ORD && f->kind != F_NE) ||
          f->forms.size() != 1) {
        continue;
      }
      int op = f->kind == F_EQ ? R_EQ : f->kind == F_NE ? R_NE : f->op;
      note(GeoRel{f->forms[0].l, f->forms[0].r, op});
    }
    for (auto& c : claim) {
      vars_rec(*c.l, c.l->root, vars);
      vars_rec(*c.r, c.r->root, vars);
    }
    GeoEnv fixed;
    for (auto& p : in.params) {
      GeoVal v;
      v.x = (long double)p.v;
      fixed[p.name] = v;
    }
    std::vector<std::string> points, reals;
    key += "|";
    for (auto& v : vars) {
      key += v + ",";
      if (!fixed.count(v)) {
        (geo_point_name(v) ? points : reals).push_back(v);
      }
    }
    auto it = geo_cache.find(key);
    if (it == geo_cache.end()) {
      std::vector<GeoEnv> envs;
      if (!geo_sample(points, reals, fixed, facts, 16, 7, envs)) {
        envs.clear();
      }
      it = geo_cache.emplace(key, std::move(envs)).first;
    }
    const std::vector<GeoEnv>& envs = it->second;
    if (envs.size() < 4) {
      return -1;
    }
    for (auto& env : envs) {
      bool ok = !any, undefined = false;
      for (auto& c : claim) {
        int t = geo_truth(c, env);
        undefined = undefined || t < 0;
        ok = any ? (ok || t == 1) : (ok && t == 1);
      }
      if (ok) {
        continue;
      }
      if (undefined) {
        return -1;
      }
      st.witness = geo_env_json(env, fixed);
      return 0;
    }
    return 1;
  }

  // The geometry check of an equation (or alternatives) the algebra left
  // open. True: c is now verified; false: st holds the verdict.
  bool geometry_forms(int b, const std::vector<Form>& forms, bool any, Check& c,
                      Step& st) {
    std::vector<GeoRel> rels;
    for (auto& f : forms) {
      rels.push_back(GeoRel{f.l, f.r, R_EQ});
    }
    int t = geometry_check(b, rels, any, st);
    if (t == 1) {
      c = Check();
      c.tactic = T_NUMERIC;
      c.note = kGeoTrue;
      return true;
    }
    st.status = t == 0 ? ST_WRONG : ST_REVIEW;
    st.reason = t == 0 ? kGeoFalse : kGeoUnknown;
    return false;
  }

  static constexpr const char* kGeoTrue =
      "true in every configuration sampled from the facts (geometry)";
  static constexpr const char* kGeoFalse =
      "false: it fails in a configuration where all the facts hold";
  static constexpr const char* kGeoUnknown =
      "could not check this geometry step: too few configurations satisfy "
      "the facts, or the claim is undefined in one";

  // ------------------------------------ known values of subexpressions
  //
  // A fact E = c with E compound (x + 1/x = 3) is put in for E wherever E
  // appears in another equation: x^3 + 1/x^3 = (x + 1/x)^3 - 3 (x + 1/x)
  // becomes x^3 + 1/x^3 = 3^3 - 3 * 3 (docs/proof-engine.md, 4w).

  std::set<std::pair<int, size_t>> subst_done;  // branch, facts seen

  int replace_rec(const Expr& e, int id, const std::string& want,
                  const Expr& repl, Expr& out, bool& hit) {
    if (canon_rec(e, id) == want) {
      hit = true;
      return copy_rec(repl, repl.root, out);
    }
    const Node& x = e.n[id];
    std::vector<int> kids;
    for (int k : x.kids) {
      kids.push_back(replace_rec(e, k, want, repl, out, hit));
    }
    out.n.push_back(Node{x.k, x.text, kids});
    return (int)out.n.size() - 1;
  }

  bool substituted_facts(int b) {
    Scope s = scope(b);
    if (!subst_done.insert({b, s.facts.size()}).second) {
      return false;
    }
    std::vector<const Fact*> eqs;
    for (auto* f : s.facts) {
      if (f->kind == F_EQ && f->forms.size() == 1 && eqs.size() < 16) {
        eqs.push_back(f);
      }
    }
    std::vector<Fact> found;
    for (auto* h : eqs) {
      for (int side = 0; side < 2; side++) {
        const Expr& big = *(side == 0 ? h->forms[0].l : h->forms[0].r);
        const Expr& val = *(side == 0 ? h->forms[0].r : h->forms[0].l);
        int k = big.n[big.root].k;
        const Node& vr = val.n[val.root];
        if (k == N_VAR || k == N_NUM || k == N_NEG ||
            (vr.k == N_NUM && vr.text == "0")) {
          continue;  // E = 0 is used as it is
        }
        std::set<std::string> bv, vv;
        vars_rec(big, big.root, bv);
        vars_rec(val, val.root, vv);
        bool simpler = vv.size() < bv.size();
        for (auto& v : vv) {
          simpler = simpler && bv.count(v);
        }
        if (!simpler) {
          continue;
        }
        std::string want = canon_rec(big, big.root);
        for (auto* o : eqs) {
          if (o == h) {
            continue;
          }
          bool hit = false;
          Expr l, r;
          l.root = replace_rec(*o->forms[0].l, o->forms[0].l->root, want, val,
                               l, hit);
          r.root = replace_rec(*o->forms[0].r, o->forms[0].r->root, want, val,
                               r, hit);
          if (!hit) {
            continue;
          }
          Fact d;
          d.kind = F_EQ;
          d.forms = {Form{own(l), own(r)}};
          d.line = std::max(h->line, o->line);
          d.taint = std::max(h->taint, o->taint);
          found.push_back(d);
        }
      }
    }
    for (auto& d : found) {
      add_fact(b, d);
    }
    return !found.empty();
  }

  // ------------------------------------- distinct roots of one equation
  //
  // P(x) = 0, P(y) = 0 and x != y give (P(x) - P(y))/(x - y) = 0, and with
  // a third root z the same again: Vieta's relations follow from the facts
  // (docs/proof-engine.md, 4w).

  std::set<std::pair<int, size_t>> roots_done;  // branch, facts seen

  // Adds the divided differences of equations that are the same equation
  // in two variables known to differ. True if one was added.
  bool distinct_roots(int b) {
    bool any = false;
    for (int round = 0; round < 2; round++) {
      Scope s = scope(b);
      if (!roots_done.insert({b, s.facts.size()}).second) {
        return any;
      }
      std::vector<const Fact*> eqs;
      for (auto* f : s.facts) {
        if (f->kind == F_EQ && f->forms.size() == 1 && eqs.size() < 16) {
          eqs.push_back(f);
        }
      }
      std::vector<Fact> found;
      for (size_t i = 0; i < eqs.size(); i++) {
        std::set<std::string> vi;
        vars_of(eqs[i]->forms[0], vi);
        for (size_t j = i + 1; j < eqs.size(); j++) {
          std::set<std::string> vj;
          vars_of(eqs[j]->forms[0], vj);
          for (auto& u : vi) {
            for (auto& v : vj) {
              if (u == v || vi.count(v) || vj.count(u) || params.count(u) ||
                  params.count(v)) {
                continue;
              }
              Fact moved = subst_fact(*eqs[i], {{u, var_expr(v)}}, 0);
              if (!proportional2(s, Term{moved.forms, nullptr},
                                 Term{eqs[j]->forms, nullptr})) {
                continue;
              }
              Expr gap;
              int a = copy_rec(*var_expr(u), 0, gap);
              int c = copy_rec(*var_expr(v), 0, gap);
              gap.n.push_back(Node{N_SUB, "", {a, c}});
              gap.root = (int)gap.n.size() - 1;
              if (!known_nonzero(s, own(gap))) {
                continue;
              }
              // ((Li - Ri) - (Lm - Rm)) / (u - v) = 0
              const Form& fi = eqs[i]->forms[0];
              const Form& fm = moved.forms[0];
              Expr q;
              int li = copy_rec(*fi.l, fi.l->root, q);
              int ri = copy_rec(*fi.r, fi.r->root, q);
              int lm = copy_rec(*fm.l, fm.l->root, q);
              int rm = copy_rec(*fm.r, fm.r->root, q);
              int di = (int)q.n.size();
              q.n.push_back(Node{N_SUB, "", {li, ri}});
              int dm = (int)q.n.size();
              q.n.push_back(Node{N_SUB, "", {lm, rm}});
              int top = (int)q.n.size();
              q.n.push_back(Node{N_SUB, "", {di, dm}});
              int den = copy_rec(gap, gap.root, q);
              q.n.push_back(Node{N_DIV, "", {top, den}});
              q.root = (int)q.n.size() - 1;
              Fact d;
              d.kind = F_EQ;
              d.forms = {Form{own(q), zero}};
              d.line = std::max(eqs[i]->line, eqs[j]->line);
              d.taint = std::max(eqs[i]->taint, eqs[j]->taint);
              // Once: D(x, y) and D(y, x) are the same equation.
              bool known = false;
              for (auto* f : s.facts) {
                known = known || (f->kind == F_EQ &&
                                  proportional2(s, Term{f->forms, nullptr},
                                                Term{d.forms, nullptr}));
              }
              for (auto& o : found) {
                known = known || proportional2(s, Term{o.forms, nullptr},
                                               Term{d.forms, nullptr});
              }
              if (!known) {
                found.push_back(d);
              }
            }
          }
        }
      }
      if (found.empty()) {
        return any;
      }
      for (auto& d : found) {
        add_fact(b, d);
      }
      any = true;
    }
    return any;
  }

  // The facts force L - R to a nonzero constant: the claim L = R is false
  // wherever the facts hold, with no counterexample needed (roots that are
  // irrational have none among the small rationals). The combination may
  // multiply facts by a variable, as below; facts that give 1 = 0 refute
  // nothing.
  bool refuted_by_facts(int b, const Form& target) {
    Scope s = scope(b);
    for (uint64_t p : {p1, p2}) {
      std::vector<const Fact*> facts = premises(s, p, 12);
      if (facts.empty()) {
        return false;
      }
      std::set<std::string> vs;
      vars_of(target, vs);
      for (auto* f : facts) {
        for (auto& fm : f->forms) {
          vars_of(fm, vs);
        }
      }
      std::vector<std::string> mult;
      for (auto& v : vs) {
        if (!params.count(v) && mult.size() < 6) {
          mult.push_back(v);
        }
      }
      std::vector<Term> terms;
      for (auto* f : facts) {
        terms.push_back(Term{f->forms, nullptr});
        for (auto& v : mult) {
          terms.push_back(Term{f->forms, var_expr(v)});
        }
      }
      size_t cc = terms.size();  // the constant column
      terms.push_back(Term{{}, num_expr(1)});
      terms.push_back(Term{{target}, nullptr});
      size_t n = terms.size() - 1;
      std::vector<std::vector<uint64_t>> a;
      if (!table(s, p, terms, (int)n + 16, a)) {
        return false;
      }
      std::vector<int> pivot_col;
      size_t r = 0;
      for (size_t c = 0; c < n && r < a.size(); c++) {
        size_t piv = r;
        while (piv < a.size() && a[piv][c] == 0) {
          piv++;
        }
        if (piv == a.size()) {
          if (c == cc) {
            return false;  // 1 is a combination of the facts: 1 = 0
          }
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
          return false;  // not even with a constant
        }
      }
      bool constant = false;
      for (size_t i = 0; i < pivot_col.size(); i++) {
        constant = constant || ((size_t)pivot_col[i] == cc && a[i][n] != 0);
      }
      if (!constant) {
        return false;
      }
    }
    return true;
  }

  // A combination of the facts in which a fact may also be multiplied by a
  // variable: xy - 6 = x (x + y - 5) - (x^2 - 5x + 6). Checked like span(),
  // at more points than there are columns (docs/proof-engine.md, 4w).
  bool multiplied_combination(int b, const Form& target, Check& out) {
    Scope s = scope(b);
    std::set<int> lines;
    for (uint64_t p : {p1, p2}) {
      std::vector<const Fact*> facts = premises(s, p, 12);
      if (facts.empty()) {
        return false;
      }
      std::set<std::string> vs;
      vars_of(target, vs);
      for (auto* f : facts) {
        for (auto& fm : f->forms) {
          vars_of(fm, vs);
        }
      }
      std::vector<std::string> mult;
      for (auto& v : vs) {
        if (!params.count(v) && mult.size() < 6) {
          mult.push_back(v);
        }
      }
      std::vector<Term> terms;
      std::vector<const Fact*> owner;
      for (auto* f : facts) {
        terms.push_back(Term{f->forms, nullptr});
        owner.push_back(f);
        for (auto& v : mult) {
          terms.push_back(Term{f->forms, var_expr(v)});
          owner.push_back(f);
        }
      }
      terms.push_back(Term{{target}, nullptr});
      size_t n = terms.size() - 1;
      std::vector<std::vector<uint64_t>> a;
      if (!table(s, p, terms, (int)n + 16, a)) {
        return false;
      }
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
          return false;
        }
      }
      for (size_t i = 0; i < pivot_col.size(); i++) {
        if (a[i][n] != 0) {
          lines.insert(owner[pivot_col[i]]->line);
        }
      }
    }
    out.tactic = T_COMBINATION;
    out.from.assign(lines.begin(), lines.end());
    step_size(out, target, nullptr);
    out.note = "a combination of the facts, some multiplied by a variable";
    return true;
  }

  // ------------------------------------------- recurrences, closed forms
  //
  // docs/proof-engine.md, 4x. A recurrence is a hypothesis for all m,
  // a(m + k) = G(a(m + k - 1), ..., a(m + j)), with initial values a(i) = c
  // among the hypotheses. A closed form a(n) = F(n) is the sequence when F
  // satisfies the recurrence identically and gives the initial values: the
  // induction, done once.

  struct Recurrence {
    const Univ* u = nullptr;
    std::string m;     // the renamed variable, "@m"
    int64_t k = 0;     // the highest shift, on its own side
    int64_t jmin = 0;  // the lowest shift
    int side = 0;      // the side of the form with that call alone
  };

  // The shifts j of every call fn(m + j) in e; false if a call has another
  // argument.
  bool call_shifts(const Expr& e, int id, const std::string& fn,
                   const std::string& m, std::vector<int64_t>& out) {
    const Node& x = e.n[id];
    if (x.k == N_CALL && x.text == fn) {
      AngleForm af;
      if (x.kids.size() != 1 || !expr_angle(e, x.kids[0], af) ||
          af.vars.size() != 1 || af.vars[0].first != m ||
          af.vars[0].second.n != 1 || af.vars[0].second.d != 1 ||
          af.pi.n != 0 || af.c.d != 1) {
        return false;
      }
      out.push_back(af.c.n);
      return true;
    }
    for (int k : x.kids) {
      if (!call_shifts(e, k, fn, m, out)) {
        return false;
      }
    }
    return true;
  }

  bool find_recurrence(const std::string& fn, Recurrence& r) {
    for (auto& u : univ) {
      if (u.vars.size() != 1 || u.f.kind != F_EQ || u.f.forms.size() != 1) {
        continue;
      }
      std::string m = "@" + u.vars[0];
      const Form& f = u.f.forms[0];
      for (int side = 0; side < 2; side++) {
        const Expr& top = *(side == 0 ? f.l : f.r);
        const Expr& rest = *(side == 0 ? f.r : f.l);
        std::vector<int64_t> hi, lo;
        if (top.n[top.root].k != N_CALL || top.n[top.root].text != fn ||
            !call_shifts(top, top.root, fn, m, hi) || hi.size() != 1 ||
            !call_shifts(rest, rest.root, fn, m, lo) || lo.empty()) {
          continue;
        }
        if (*std::max_element(lo.begin(), lo.end()) >= hi[0]) {
          continue;
        }
        r.u = &u;
        r.m = m;
        r.side = side;
        r.k = hi[0];
        r.jmin = *std::min_element(lo.begin(), lo.end());
        return true;
      }
    }
    return false;
  }

  int calls_rec(const Expr& e, int id, const std::string& fn,
                const std::string& var, const Expr& body, Expr& out) {
    const Node& x = e.n[id];
    if (x.k == N_CALL && x.text == fn && x.kids.size() == 1) {
      Expr arg = expr_sub(e, x.kids[0]);
      Expr inst = expr_subst(body, {{var, &arg}});
      return copy_rec(inst, inst.root, out);
    }
    std::vector<int> kids;
    for (int k : x.kids) {
      kids.push_back(calls_rec(e, k, fn, var, body, out));
    }
    out.n.push_back(Node{x.k, x.text, kids});
    return (int)out.n.size() - 1;
  }

  // e with every call fn(x) replaced by body with var := x.
  Expr subst_calls(const Expr& e, const std::string& fn, const std::string& var,
                   const Expr& body) {
    Expr out;
    out.root = calls_rec(e, e.root, fn, var, body, out);
    return out;
  }

  // body (in var) satisfies the recurrence identically.
  bool satisfies(const Recurrence& r, const std::string& fn,
                 const std::string& var, const Expr& body) {
    const Form& f = r.u->f.forms[0];
    const Expr* v = var_expr(var);
    Expr l = expr_subst(*f.l, {{r.m, v}});
    Expr rr = expr_subst(*f.r, {{r.m, v}});
    Expr ls = subst_calls(l, fn, var, body);
    Expr rs = subst_calls(rr, fn, var, body);
    return identically_zero(raw, Term{{Form{&ls, &rs}}, nullptr});
  }

  // The initial values fn(i) = c among the hypotheses, by index.
  std::map<int64_t, const Expr*> initial_values(const std::string& fn) {
    std::map<int64_t, const Expr*> out;
    for (auto* f : scope(0).facts) {
      if (f->kind != F_EQ || f->forms.size() != 1 || f->line != 0) {
        continue;
      }
      for (int side = 0; side < 2; side++) {
        const Expr& c = *(side == 0 ? f->forms[0].l : f->forms[0].r);
        const Expr* v = side == 0 ? f->forms[0].r : f->forms[0].l;
        const Node& x = c.n[c.root];
        std::set<std::string> vs;
        vars_rec(*v, v->root, vs);
        Rat i;
        if (x.k == N_CALL && x.text == fn && x.kids.size() == 1 && vs.empty() &&
            rat_eval(c, x.kids[0], {}, i) == 1 && i.d == 1) {
          out[i.n] = v;
        }
      }
    }
    return out;
  }

  // The first `order` initial values, consecutive; empty if one is missing.
  std::vector<std::pair<int64_t, const Expr*>> first_values(
      const std::string& fn, int64_t order) {
    std::map<int64_t, const Expr*> iv = initial_values(fn);
    std::vector<std::pair<int64_t, const Expr*>> out;
    if (iv.empty()) {
      return out;
    }
    int64_t i0 = iv.begin()->first;
    for (int64_t i = i0; i < i0 + order; i++) {
      if (!iv.count(i)) {
        return {};
      }
      out.push_back({i, iv[i]});
    }
    return out;
  }

  // f is fn(var) = body with fn a declared sequence and no call of fn in
  // body: a claimed form of the sequence.
  bool sequence_form(const Form& f, std::string& fn, std::string& var,
                     const Expr*& body) {
    for (int side = 0; side < 2; side++) {
      const Expr& c = *(side == 0 ? f.l : f.r);
      const Node& x = c.n[c.root];
      if (x.k != N_CALL || x.kids.size() != 1 || c.n[x.kids[0]].k != N_VAR ||
          !is_func(x.text)) {
        continue;
      }
      fn = x.text;
      var = c.n[x.kids[0]].text;
      body = side == 0 ? f.r : f.l;
      std::vector<int64_t> s;
      // A call of fn in body has an argument other than "#none": rejected.
      return call_shifts(*body, body->root, fn, "#none", s) && s.empty();
    }
    return false;
  }

  bool charac_seen = false;  // a line used the characteristic equation

  int calls_vars_rec(const Expr& e, int id, const std::string& fn,
                     const std::string& m, Expr& out) {
    const Node& x = e.n[id];
    std::vector<int64_t> s;
    if (x.k == N_CALL && x.text == fn && call_shifts(e, id, fn, m, s)) {
      out.n.push_back(Node{N_VAR, "#s" + std::to_string(s[0]), {}});
      return (int)out.n.size() - 1;
    }
    std::vector<int> kids;
    for (int k : x.kids) {
      kids.push_back(calls_vars_rec(e, k, fn, m, out));
    }
    out.n.push_back(Node{x.k, x.text, kids});
    return (int)out.n.size() - 1;
  }

  // The sequence's terms, exactly, from its initial values and the
  // recurrence, up to index upto.
  bool sequence_terms(const Recurrence& r, const std::string& fn, int64_t upto,
                      std::map<int64_t, Rat>& vals) {
    auto iv = first_values(fn, r.k - r.jmin);
    if (iv.empty()) {
      return false;
    }
    for (auto& p : iv) {
      Rat x;
      if (rat_eval(*p.second, {}, x) != 1) {
        return false;
      }
      vals[p.first] = x;
    }
    const Form& f = r.u->f.forms[0];
    const Expr& rest = *(r.side == 0 ? f.r : f.l);
    Expr rv;
    rv.root = calls_vars_rec(rest, rest.root, fn, r.m, rv);
    std::vector<int64_t> shifts;
    call_shifts(rest, rest.root, fn, r.m, shifts);
    for (int64_t n = iv.back().first + 1; n <= upto; n++) {
      int64_t m = n - r.k;
      RatVals v{{r.m, Rat{m, 1}}};
      for (int64_t j : shifts) {
        if (!vals.count(m + j)) {
          return false;
        }
        v.push_back({"#s" + std::to_string(j), vals[m + j]});
      }
      Rat x;
      if (rat_eval(rv, v, x) != 1) {
        return false;
      }
      vals[n] = x;
    }
    return true;
  }

  // A closed form of a recurrent sequence: 1 checked (tactic induction),
  // 0 refuted at a small index (st says where), -1 neither.
  int recurrence_closed_form(const Form& f, Check& c, Step& st) {
    std::string fn, var;
    const Expr* body = nullptr;
    Recurrence r;
    if (!sequence_form(f, fn, var, body) || !find_recurrence(fn, r)) {
      return -1;
    }
    std::map<int64_t, Rat> vals;
    if (sequence_terms(r, fn, 12, vals)) {
      for (auto& p : vals) {
        Rat x;
        if (rat_eval(*body, {{var, Rat{p.first, 1}}}, x) == 1 &&
            rat_cmp(x, p.second) != 0) {
          st.status = ST_WRONG;
          st.witness = "{" + json_quote(var) + ":" +
                       json_quote(std::to_string(p.first)) + "}";
          st.lhs = rat_text(p.second);
          st.rhs = rat_text(x);
          st.reason = "false at " + var + " = " + std::to_string(p.first) +
                      ": the sequence is " + st.lhs + " there, the formula " +
                      st.rhs;
          return 0;
        }
      }
    }
    Fact gf;
    gf.kind = F_EQ;
    gf.forms = {f};
    if (fact_is_goal(gf) && !charac_seen) {
      return -1;  // the goal stated, not shown
    }
    auto iv = first_values(fn, r.k - r.jmin);
    if (iv.empty() || !satisfies(r, fn, var, *body)) {
      return -1;
    }
    for (auto& p : iv) {
      Expr at = expr_subst(*body, {{var, num_expr(p.first)}});
      if (!identically_zero(raw, Term{{Form{&at, p.second}}, nullptr})) {
        return -1;
      }
    }
    c.tactic = T_INDUCTION;
    c.note =
        "it satisfies the recurrence and the initial values, so it is the "
        "sequence (induction)";
    return 1;
  }

  // A line of the characteristic-equation method. Its new letters (the
  // variable of the equation, the constants A and B) are introduced. A
  // general solution a(n) = G(n, A, B) checks when G satisfies the
  // recurrence for all constants; it then holds, together with G at the
  // initial indices equal to the initial values (which fix A and B). Other
  // claims on such a line are notes.
  bool charac_claim(int b, const ProofClaim& cl, Step& st) {
    charac_seen = true;
    std::set<std::string> vs;
    std::vector<const Expr*> es;
    exprs_of(cl.stmt, es);
    for (auto* e : es) {
      vars_rec(*e, e->root, vs);
    }
    for (auto& v : vs) {
      if (!params.count(v)) {
        allowed.insert(v);
      }
    }
    const Statement& sm = cl.stmt;
    std::string fn, var;
    const Expr* body = nullptr;
    Recurrence r;
    if (sm.kind == S_CHAIN && sm.any.size() == 1 &&
        sm.any[0].terms.size() == 2 && sm.any[0].ops[0] == R_EQ) {
      Form f{&sm.any[0].terms[0], &sm.any[0].terms[1]};
      if (sequence_form(f, fn, var, body) && find_recurrence(fn, r) &&
          !satisfies(r, fn, var, *body)) {
        st.status = ST_WRONG;
        st.reason =
            "this form does not satisfy the recurrence, whatever the "
            "constants";
        return true;
      }
      if (sequence_form(f, fn, var, body) && find_recurrence(fn, r) &&
          satisfies(r, fn, var, *body)) {
        for (auto& p : first_values(fn, r.k - r.jmin)) {
          Fact at;
          at.kind = F_EQ;
          at.forms = {Form{own(expr_subst(*body, {{var, num_expr(p.first)}})),
                           p.second}};
          at.line = cl.line;
          add_fact(b, at);
        }
        for (auto& fa : facts_of(sm, cl.line)) {
          add_fact(b, fa);
        }
        st.status = ST_OK;
        st.tactic = T_IDENTITY;
        st.reason =
            "the general solution: it satisfies the recurrence for every "
            "value of the constants";
        return true;
      }
    }
    st.status = ST_NOTE;
    st.reason = "the characteristic equation and its roots (not checked)";
    return true;
  }

  // ------------------------------------------- identities in new letters

  // Claims like 1/(k (k + 1)) = 1/k - 1/(k + 1) with k new: an identity
  // holds for every value, so it needs no introduction (docs 4k). Recorded
  // for telescoping.
  std::vector<std::pair<std::string, const Statement*>> fresh_ids;

  bool fresh_identity(const ProofClaim& cl, const std::string& fresh,
                      Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1) {
      return false;
    }
    const Chain& ch = sm.any[0];
    for (size_t i = 0; i < ch.ops.size(); i++) {
      if (ch.ops[i] != R_EQ ||
          !identically_zero(
              raw, Term{{Form{&ch.terms[i], &ch.terms[i + 1]}}, nullptr})) {
        return false;
      }
    }
    st.status = ST_OK;
    st.tactic = T_IDENTITY;
    st.reason = "an identity in " + fresh + ", true for every value";
    fresh_ids.push_back({fresh, &sm});
    return true;
  }

  // The proof showed an identity for this summand (in its own letter).
  bool summand_shown(const Expr& body, const std::string& idx) {
    std::string want = canon_rec(body, body.root);
    for (auto& fi : fresh_ids) {
      for (auto& t : fi.second->any[0].terms) {
        Expr ren = expr_subst(t, {{fi.first, var_expr(idx)}});
        if (canon_rec(ren, ren.root) == want) {
          return true;
        }
      }
    }
    return false;
  }

  // ------------------------------------------------ the binomial theorem
  //
  // sum_(k=0)^n c binom(n, k) X^k Y^(n - k) = c (X + Y)^n, with c, X, Y free
  // of k (docs/proof-engine.md, 4t). Matched on the parsed tree: binom(n,
  // k) is n!/(k! (n - k)!). With X + Y = 0 the claim also needs n >= 1
  // (0^0 = 1).

  // The factors of a product or quotient: numerator and denominator.
  static void factors(const Expr& e, int id, bool top, std::vector<int>& num,
                      std::vector<int>& den) {
    const Node& x = e.n[id];
    if (x.k == N_MUL) {
      for (int k : x.kids) {
        factors(e, k, top, num, den);
      }
    } else if (x.k == N_DIV) {
      factors(e, x.kids[0], top, num, den);
      factors(e, x.kids[1], !top, num, den);
    } else {
      (top ? num : den).push_back(id);
    }
  }

  // n - k and m agree, as numbers, at a few points.
  bool same_difference(const Expr& e, int m, const Expr& h,
                       const std::string& k) {
    std::set<std::string> fv;
    vars_rec(e, m, fv);
    vars_rec(h, h.root, fv);
    fv.insert(k);
    for (int trial = 0; trial < 4; trial++) {
      RatVals v;
      int i = 0;
      for (auto& name : fv) {
        v.push_back({name, Rat{(int64_t)(3 + 7 * trial + 5 * i++), 1}});
      }
      Rat a, hv, kv;
      if (rat_eval(expr_sub(e, m), v, a) != 1 || rat_eval(h, v, hv) != 1) {
        return false;
      }
      for (auto& kvp : v) {
        if (kvp.first == k) {
          kv = kvp.second;
        }
      }
      Rat d;
      if (!rat_sub(hv, kv, d) || rat_cmp(d, a) != 0) {
        return false;
      }
    }
    return true;
  }

  // e is 0^E (its base a number equal to 0) with E >= 1 by the facts.
  bool zero_power(int b, const Expr& e) {
    const Node& x = e.n[e.root];
    Rat base;
    if (x.k != N_POW || rat_eval(expr_sub(e, x.kids[0]), {}, base) != 1 ||
        base.n != 0) {
      return false;
    }
    Fact pos;
    pos.kind = F_ORD;
    pos.op = R_GE;
    pos.forms = {Form{own(expr_sub(e, x.kids[1])), num_expr(1)}};
    return prove_fact(b, pos);
  }

  // A number side 0 or a power of zero, on both sides: 0^n = 0 for n >= 1.
  bool power_of_zero(int b, const Form& f, Check& out) {
    auto is_zero = [&](const Expr& e) {
      Rat v;
      return (rat_eval(e, {}, v) == 1 && v.n == 0) || zero_power(b, e);
    };
    if (!zero_power(b, *f.l) && !zero_power(b, *f.r)) {
      return false;
    }
    if (!is_zero(*f.l) || !is_zero(*f.r)) {
      return false;
    }
    out.tactic = T_KNOWN;
    out.note = "a power of zero with a positive exponent";
    return true;
  }

  bool binomial_sum(int b, const Form& f, Check& out) {
    for (int side = 0; side < 2; side++) {
      const Expr& s = *(side == 0 ? f.l : f.r);
      const Expr* q = side == 0 ? f.r : f.l;
      const Node& x = s.n[s.root];
      if (x.k != N_SUM || x.kids.size() != 3) {
        continue;
      }
      const std::string k = x.text;
      Rat lo;
      if (rat_eval(expr_sub(s, x.kids[0]), {}, lo) != 1 || lo.n != 0) {
        continue;
      }
      Expr h = expr_sub(s, x.kids[1]);
      std::vector<int> num, den;
      factors(s, x.kids[2], true, num, den);
      auto free_of_k = [&](int id) {
        std::set<std::string> fv;
        vars_rec(s, id, fv);
        return !fv.count(k);
      };
      auto fact_arg = [&](int id) {
        const Node& y = s.n[id];
        return y.k == N_PROD && y.text == "#f" ? y.kids[1] : -1;
      };
      // n! on top; k! and (n - k)! below.
      int top = -1, kf = -1, nkf = -1;
      std::vector<int> rest_num, rest_den;
      for (int id : num) {
        int a = fact_arg(id);
        if (top < 0 && a >= 0 && canon_rec(s, a) == canon_rec(h, h.root)) {
          top = id;
        } else {
          rest_num.push_back(id);
        }
      }
      for (int id : den) {
        int a = fact_arg(id);
        if (kf < 0 && a >= 0 && s.n[a].k == N_VAR && s.n[a].text == k) {
          kf = id;
        } else if (nkf < 0 && a >= 0 && same_difference(s, a, h, k)) {
          nkf = id;
        } else {
          rest_den.push_back(id);
        }
      }
      if (top < 0 || kf < 0 || nkf < 0) {
        continue;
      }
      // The rest: X^k, Y^(n - k), and factors free of k.
      Expr xs, ys;
      bool have_x = false, have_y = false, ok = true;
      std::vector<int> consts;
      for (int id : rest_num) {
        const Node& y = s.n[id];
        if (free_of_k(id)) {
          consts.push_back(id);
          continue;
        }
        if (y.k != N_POW || !free_of_k(y.kids[0])) {
          ok = false;
          break;
        }
        int ex = y.kids[1];
        if (!have_x && s.n[ex].k == N_VAR && s.n[ex].text == k) {
          xs = expr_sub(s, y.kids[0]);
          have_x = true;
        } else if (!have_y && same_difference(s, ex, h, k)) {
          ys = expr_sub(s, y.kids[0]);
          have_y = true;
        } else {
          ok = false;
          break;
        }
      }
      for (int id : rest_den) {
        ok = ok && free_of_k(id);
      }
      if (!ok) {
        continue;
      }
      if (!have_x) {
        xs = *num_expr(1);
      }
      if (!have_y) {
        ys = *num_expr(1);
      }
      // c (X + Y)^n, with c the factors free of k.
      Expr expect = join(join(xs, ys, N_ADD), h, N_POW);
      for (int id : consts) {
        expect = join(expect, expr_sub(s, id), N_MUL);
      }
      for (int id : rest_den) {
        expect = join(expect, expr_sub(s, id), N_DIV);
      }
      // X + Y = 0: 0^n is 1 at n = 0, so n >= 1 is needed; then the
      // other side must be 0 (or a power of zero).
      Rat sum;
      Expr xy = join(xs, ys, N_ADD);
      if (rat_eval(xy, {}, sum) == 1 && sum.n == 0) {
        Fact pos;
        pos.kind = F_ORD;
        pos.op = R_GE;
        pos.forms = {Form{own(h), num_expr(1)}};
        Rat qv;
        bool nil =
            (rat_eval(*q, {}, qv) == 1 && qv.n == 0) || zero_power(b, *q);
        if (!prove_fact(b, pos) || !nil || !consts.empty() ||
            !rest_den.empty()) {
          continue;
        }
        out.tactic = T_KNOWN;
        out.note = "the binomial theorem";
        return true;
      }
      Check c = verify(b, {Form{q, own(expect)}}, INT_MAX);
      if (c.tactic == T_NONE || c.tactic == T_DIVIDE) {
        continue;
      }
      out.tactic = T_KNOWN;
      out.note = "the binomial theorem";
      out.from = c.from;
      return true;
    }
    return false;
  }

  // ----------------------------------------------------------- gcd, lcm
  //
  // docs/proof-engine.md, 4s. gcd(A, B) and lcm(A, B) of integers are
  // integers; gcd divides A and B and is >= 0; lcm is a multiple of both
  // and is >= 0. Equations between gcds are decided by Euclid's algorithm
  // on polynomials: gcd(P, Q) = gcd(P, Q mod P) while P has a variable with
  // coefficient 1 (Q mod P is Q with that variable solved from P = 0).

  std::set<std::string> gcd_known;  // calls whose facts are added

  static bool integer_atom(const std::string& n) {
    return n.rfind("gcd(", 0) == 0 || n.rfind("lcm(", 0) == 0 ||
           n.rfind("floor(", 0) == 0 || n.rfind("ceil(", 0) == 0;
  }

  // The facts of every gcd and lcm in the claim and the branch's
  // definitions, at the root (true for every value).
  void gcd_facts(int b, const ProofClaim& cl) {
    std::vector<const Expr*> es;
    exprs_of(cl.stmt, es);
    for (auto* bd : scope(b).binds) {
      es.push_back(bd->def);
    }
    for (auto* e : es) {
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        if (x.k != N_CALL || x.kids.size() != 2 ||
            (x.text != "gcd" && x.text != "lcm")) {
          continue;
        }
        std::string key = canon_rec(*e, (int)id);
        if (!gcd_known.insert(key).second) {
          continue;
        }
        const Expr* call = own(expr_sub(*e, (int)id));
        for (int k : x.kids) {
          const Expr* arg = own(expr_sub(*e, k));
          Fact d;
          d.kind = F_CONG;
          d.line = 0;
          d.always = true;
          // gcd | arg, arg | lcm.
          d.forms.push_back(Form{x.text == "gcd" ? arg : call, zero});
          d.mod = x.text == "gcd" ? call : arg;
          add_fact(0, d);
        }
        Fact nn;
        nn.kind = F_ORD;
        nn.op = R_GE;
        nn.forms.push_back(Form{call, zero});
        nn.line = 0;
        nn.always = true;
        add_fact(0, nn);
      }
    }
  }

  // Euclid on (p, q): while one has a variable with coefficient ±1, the
  // other is reduced modulo it. Ends with the pair, its gcd unchanged.
  void euclid(Poly& p, Poly& q) {
    for (int round = 0; round < 12; round++) {
      bool moved = false;
      for (int side = 0; side < 2; side++) {
        Poly& div = side == 0 ? p : q;
        Poly& red = side == 0 ? q : p;
        int v;
        Poly def;
        std::set<int> none;
        if (poly_is_zero(div) || !unit_solve(div, none, v, def)) {
          continue;
        }
        Poly r;
        if (!poly_subst(red, {{v, def}}, r) || poly_equal(r, red)) {
          continue;
        }
        red = r;
        moved = true;
      }
      if (!moved) {
        return;
      }
    }
  }

  // The pair up to order and signs, as text: "a|b".
  std::string gcd_key(Poly p, Poly q) {
    for (Poly* x : {&p, &q}) {
      if (!x->t.empty() && x->t.rbegin()->second.n < 0) {
        poly_scale(*x, Rat{-1, 1}, *x);
      }
    }
    std::string a = poly_text(p, pv), c = poly_text(q, pv);
    if (a > c) {
      std::swap(a, c);
    }
    return a + "|" + c;
  }

  // Alternatives of a known disjunction: the claim keeps some, and every
  // alternative it leaves out contradicts the facts. d = -1 or d = 1, and
  // d >= 0, give d = 1; a in {1, 2, 3, 6} and a < b with a b = 6 give
  // a = 1 or a = 2.
  bool or_elimination(int b, const Form& f, Check& out) {
    return or_elimination(b, std::vector<Form>{f}, out);
  }

  bool or_elimination(int b, const std::vector<Form>& kept, Check& out) {
    // The disjunctions, copied: the alternatives tried below are pushed
    // onto the branch's facts, which may move them.
    std::vector<std::pair<std::vector<Form>, int>> ors;
    for (auto* x : scope(b).facts) {
      if (x->kind == F_OR) {
        ors.push_back({x->forms, x->line});
      }
    }
    for (auto& [forms, line] : ors) {
      std::vector<bool> hit(forms.size(), false);
      bool covered = true;
      for (auto& k : kept) {
        bool found = false;
        for (size_t i = 0; i < forms.size(); i++) {
          if (same_statement(forms[i], k)) {
            hit[i] = true;
            found = true;
          }
        }
        covered = covered && found;
      }
      if (!covered) {
        continue;
      }
      bool all = true;
      for (size_t i = 0; i < forms.size() && all; i++) {
        if (hit[i]) {
          continue;
        }
        size_t before = state(b).facts.size();
        Fact alt;
        alt.kind = F_EQ;
        alt.forms.push_back(forms[i]);
        alt.line = 0;
        state(b).facts.push_back(alt);
        all = order_contradiction(b);
        state(b).facts.resize(before);
      }
      if (all) {
        out.tactic = T_CASES;
        out.from = {line};
        return true;
      }
    }
    return false;
  }

  // gcd(A, B) = gcd(C, D), or gcd(A, B) = c with c a number.
  bool gcd_equation(int b, const Form& f, Check& out) {
    Scope s = scope(b);
    PolyScope ps;
    poly_scope(s, ps);
    auto pair_of = [&](const Expr* e, Poly& p, Poly& q) {
      const Node& x = e->n[e->root];
      if (x.k != N_CALL || x.text != "gcd" || x.kids.size() != 2 ||
          !integral(b, *e, x.kids[0]) || !integral(b, *e, x.kids[1])) {
        return false;
      }
      RatFun a, c;
      if (!ratfun_of(expr_sub(*e, x.kids[0]), pv, ps.sub, a) ||
          !ratfun_of(expr_sub(*e, x.kids[1]), pv, ps.sub, c) ||
          !a.den.empty() || !c.den.empty() || !poly_integral(a.num) ||
          !poly_integral(c.num)) {
        return false;
      }
      p = a.num;
      q = c.num;
      euclid(p, q);
      return true;
    };
    Poly pa, qa, pb, qb;
    bool l = pair_of(f.l, pa, qa), r = pair_of(f.r, pb, qb);
    bool ok = false;
    if (l && r) {
      ok = gcd_key(pa, qa) == gcd_key(pb, qb);
    } else if (l || r) {
      // gcd(...) = c: the pair reduces to (0, ±c), or to (·, ±1) for c = 1.
      Rat c;
      const Expr* other = l ? f.r : f.l;
      Poly& p = l ? pa : pb;
      Poly& q = l ? qa : qb;
      Rat kp, kq;
      if (rat_eval(*other, {}, c) == 1 && c.d == 1 && c.n >= 0) {
        bool pc = poly_constant(p, kp), qc = poly_constant(q, kq);
        auto unit = [](Rat k) {
          return k.d == 1 && (k.n == 1 || k.n == -1);
        };
        ok = (c.n == 1 && ((pc && unit(kp)) || (qc && unit(kq)))) ||
             (pc && kp.n == 0 && qc && (kq.n == c.n || kq.n == -c.n)) ||
             (qc && kq.n == 0 && pc && (kp.n == c.n || kp.n == -c.n));
      }
    }
    if (ok) {
      out.tactic = T_MODULO;
      out.note = "Euclid's algorithm";
    }
    return ok;
  }

  // ------------------------------------------- congruences, any modulus
  //
  // A modulus that is not a number (docs/proof-engine.md, 4n): l ≡ r
  // (mod M) holds when, for integer polynomials, l - r vanishes once M is
  // taken to be 0, with each known congruence a ≡ b (mod a multiple of M)
  // used as a = b. M must have a variable v with coefficient ±1, so that
  // l - r = M·Q + ... with Q an integer polynomial. Modulo a prime p,
  // Fermat (a^p ≡ a, a^(p-1) ≡ 1 when p does not divide a) and Wilson
  // ((p-1)! ≡ -1) rewrite the claim first.

  // Variables the proof has declared prime (p in PP, "p is a prime").
  std::set<std::string> prime_vars;

  // The variable of h with coefficient ±1 that occurs only to the first
  // power, as a plain integer variable, and h solved for it.
  bool unit_solve(const Poly& h, const std::set<int>& skip, int& v, Poly& def) {
    for (int x : poly_vars(h)) {
      const std::string& name = pv.names[x];
      if (skip.count(x) ||
          !((plain_name(name) && ints.count(name)) || integer_atom(name))) {
        continue;
      }
      Rat c{0, 1};
      bool linear = true;
      for (auto& kv : h.t) {
        for (auto& ve : kv.first) {
          if (ve.first != x) {
            continue;
          }
          if (kv.first.size() != 1 || ve.second != 1) {
            linear = false;
          } else {
            c = kv.second;
          }
        }
      }
      if (!linear || c.d != 1 || (c.n != 1 && c.n != -1)) {
        continue;
      }
      Poly cv, rest;
      if (!poly_scale(poly_var(x), c, cv) || !poly_sub(h, cv, rest) ||
          !poly_scale(rest, Rat{-c.n, 1}, def)) {
        continue;
      }
      v = x;
      return true;
    }
    return false;
  }

  // e mentions one of `names` inside an exponent, a function, a quotient
  // or the bounds of a sum, where taking it modulo M is not allowed.
  static bool hidden_use(const Expr& e, int id,
                         const std::set<std::string>& names, bool inside) {
    const Node& x = e.n[id];
    if (x.k == N_VAR) {
      return inside && names.count(x.text);
    }
    for (size_t k = 0; k < x.kids.size(); k++) {
      bool in = inside || x.k == N_CALL || (x.k == N_POW && k == 1) ||
                (x.k == N_DIV && k == 1) ||
                ((x.k == N_SUM || x.k == N_PROD) && k < 2);
      if (hidden_use(e, x.kids[k], names, in)) {
        return true;
      }
    }
    return false;
  }

  // e is an integer: integer constants and variables, +, -, ·, and powers
  // with exponents the branch shows nonnegative integers.
  bool integral(int b, const Expr& e, int id) {
    const Node& x = e.n[id];
    switch (x.k) {
      case N_NUM:
        return x.text.find('.') == std::string::npos;
      case N_VAR: {
        if (ints.count(x.text) > 0 || params.count(x.text) > 0) {
          return true;
        }
        // "Let d = gcd(a, b)": an integer by its definition.
        for (auto* bd : scope(b).binds) {
          if (bd->var == x.text) {
            return integral(b, *bd->def, bd->def->root);
          }
        }
        return false;
      }
      case N_ADD:
      case N_SUB:
      case N_MUL:
      case N_NEG:
        for (int k : x.kids) {
          if (!integral(b, e, k)) {
            return false;
          }
        }
        return true;
      case N_POW: {
        if (!integral(b, e, x.kids[0])) {
          return false;
        }
        Expr ex = expr_sub(e, x.kids[1]);
        if (!integral(b, ex, ex.root)) {
          return false;
        }
        Rat k;
        if (rat_eval(ex, {}, k) == 1) {
          return k.n >= 0;
        }
        Fact nn;
        nn.kind = F_ORD;
        nn.op = R_GE;
        nn.forms = {Form{own(ex), zero}};
        return prove_fact(b, nn);
      }
      case N_PROD:
        // n!: a product of the integers 1..n.
        return x.text == "#f" && integral(b, e, x.kids[1]);
      case N_CALL:
        if (x.text == "floor" || x.text == "ceil") {
          return true;
        }
        if (x.text == "gcd" || x.text == "lcm" || x.text == "abs") {
          for (int k : x.kids) {
            if (!integral(b, e, k)) {
              return false;
            }
          }
          return true;
        }
        return false;
      default:
        return false;
    }
  }

  // p does not divide a: a fact says so, or a is a nonzero integer smaller
  // in size than a known lower bound of p.
  bool coprime_to(int b, const Expr& a, const std::string& p) {
    Scope s = scope(b);
    for (auto* f : s.facts) {
      if (f->kind == F_NCONG && f->mod && f->mod->n[f->mod->root].k == N_VAR &&
          f->mod->n[f->mod->root].text == p && zero_expr(*f->forms[0].r) &&
          same_value(s, f->forms[0].l, &a)) {
        return true;
      }
    }
    Rat c;
    if (rat_eval(a, {}, c) != 1 || c.d != 1 || c.n == 0) {
      return false;
    }
    int64_t size = c.n < 0 ? -c.n : c.n;
    if (size == 1) {
      return true;
    }
    Fact big;
    big.kind = F_ORD;
    big.op = R_GT;
    big.forms = {Form{var_expr(p), num_expr(size)}};
    return prove_fact(b, big);
  }

  // e - (p + c) or e - (p - 1 + c) is 0 for a constant integer c >= 0:
  // c, and which of the two.
  bool exponent_offset(const Expr& ex, const std::string& p, int64_t& c,
                       bool& minus_one) {
    RatVals vals;
    for (auto& par : in.params) {
      vals.push_back({par.name, Rat{par.v, 1}});
    }
    std::set<std::string> fv;
    vars_rec(ex, ex.root, fv);
    if (fv.size() != 1 || !fv.count(p)) {
      return false;
    }
    Rat a, b2;
    vals.push_back({p, Rat{1000, 1}});
    if (rat_eval(ex, vals, a) != 1) {
      return false;
    }
    vals.back().second = Rat{2000, 1};
    if (rat_eval(ex, vals, b2) != 1 || a.d != 1 || b2.d != 1 ||
        b2.n - a.n != 1000) {
      return false;
    }
    int64_t off = a.n - 1000;  // e = p + off
    minus_one = off < 0;
    c = minus_one ? off + 1 : off;
    return c >= 0;
  }

  // Fermat and Wilson modulo the prime p, on a copy of e: a^(p + c) is
  // a^(1 + c), a^(p - 1 + c) is a^c when p does not divide a, and
  // (p - 1)! is -1. `used` names what was applied.
  Expr fermat(int b, const Expr& e, const std::string& p,
              std::set<std::string>& used) {
    Expr out = e;
    for (size_t id = 0; id < out.n.size(); id++) {
      const Node x = out.n[id];
      if (x.k == N_POW) {
        Expr ex = expr_sub(out, x.kids[1]);
        int64_t c;
        bool m1;
        if (!exponent_offset(ex, p, c, m1)) {
          continue;
        }
        Expr base = expr_sub(out, x.kids[0]);
        if (m1 && !coprime_to(b, base, p)) {
          continue;
        }
        int k = (int)out.n.size();
        out.n.push_back(Node(N_NUM, std::to_string(m1 ? c : c + 1), {}));
        out.n[id].kids[1] = k;
        used.insert("Fermat's little theorem");
      } else if (x.k == N_PROD && x.text == "#f") {
        Expr top = expr_sub(out, x.kids[1]);
        int64_t c;
        bool m1;
        if (!exponent_offset(top, p, c, m1) || !m1 || c != 0) {
          continue;
        }
        // (p - 1)! ≡ -1: the node becomes -1.
        int one = (int)out.n.size();
        out.n.push_back(Node(N_NUM, "1", {}));
        out.n[id] = Node(N_NEG, "", {one});
        used.insert("Wilson's theorem");
      }
    }
    return out;
  }

  // e as a rational function with sub applied to its atoms too: a gcd or
  // floor taken modulo itself is 0 like a variable would be.
  bool rf_sub(const Expr& e, const std::map<int, Poly>& sub, RatFun& out) {
    if (!ratfun_of(e, pv, sub, out) || !poly_subst(out.num, sub, out.num)) {
      return false;
    }
    for (auto& d : out.den) {
      if (!poly_subst(d, sub, d)) {
        return false;
      }
    }
    return true;
  }

  // M | B as polynomials over the rationals (docs/proof-engine.md, 4n):
  // M has a variable v to the first power with a number as coefficient,
  // and B with v set to M's root is 0 where the facts hold (x - 1 | x^3 -
  // 1; p(1) = 0 gives x - 1 | p(x)).
  bool polynomial_divides(int b, const Form& f, const Expr* mod) {
    Scope s = scope(b);
    PolyScope ps;
    poly_scope(s, ps);
    RatFun mr;
    if (!ratfun_of(*mod, pv, ps.sub, mr) || !mr.den.empty() ||
        poly_degree(mr.num) < 1) {
      return false;
    }
    for (int v : poly_vars(mr.num)) {
      if (!plain_name(pv.names[v])) {
        continue;
      }
      Rat c{0, 1};
      bool linear = true;
      for (auto& kv : mr.num.t) {
        for (auto& ve : kv.first) {
          if (ve.first != v) {
            continue;
          }
          if (kv.first.size() != 1 || ve.second != 1) {
            linear = false;
          } else {
            c = kv.second;
          }
        }
      }
      if (!linear || c.n == 0) {
        continue;
      }
      Poly cv, rest, def;
      Rat inv;
      if (!poly_scale(poly_var(v), c, cv) || !poly_sub(mr.num, cv, rest) ||
          !rat_div(Rat{-1, 1}, c, inv) || !poly_scale(rest, inv, def)) {
        continue;
      }
      std::map<int, Poly> sub = ps.sub;
      std::map<int, Poly> one{{v, def}};
      bool ok = true;
      for (auto& kv : sub) {
        ok = ok && poly_subst(kv.second, one, kv.second);
      }
      sub[v] = def;
      RatFun a, c2, d;
      if (ok && rf_sub(*f.l, sub, a) && rf_sub(*f.r, sub, c2) &&
          ratfun_sub(a, c2, d) && poly_is_zero(d.num)) {
        return true;
      }
    }
    return false;
  }

  // 1 verified, -1 undecided (`why` says why).
  int symbolic_congruence(int b, const Form& f0, const Expr* mod,
                          std::string& why) {
    if (vacuous(b)) {
      return 1;
    }
    // A known congruence, restated (a | lcm(a, b)).
    {
      Fact claim;
      claim.kind = F_CONG;
      claim.forms.push_back(f0);
      claim.mod = mod;
      Scope s0 = scope(b);
      for (auto* x : s0.facts) {
        if (x->kind == F_CONG && x->mod && same_congruence(*x, claim)) {
          sym_from = {x->line};
          sym_used.clear();
          return 1;
        }
      }
    }
    Form f = f0;
    std::set<std::string> used;
    const Node& mn = mod->n[mod->root];
    if (mn.k == N_VAR && prime_vars.count(mn.text)) {
      f.l = own(fermat(b, *f.l, mn.text, used));
      f.r = own(fermat(b, *f.r, mn.text, used));
    }
    if (!integral(b, *f.l, f.l->root) || !integral(b, *f.r, f.r->root) ||
        !integral(b, *mod, mod->root)) {
      // Not integers: divisibility of polynomials (the factor theorem).
      if (!in.spec.integers && polynomial_divides(b, f, mod)) {
        sym_used = {"the factor theorem"};
        return 1;
      }
      why = "a congruence modulo " + infix(*mod) +
            " is checked for integers only";
      return -1;
    }
    Scope s = scope(b);
    PolyScope ps;
    poly_scope(s, ps);
    RatFun mr;
    std::set<int> taken;
    for (auto& kv : ps.sub) {
      taken.insert(kv.first);
    }
    int mv;
    Poly mdef;
    if (!ratfun_of(*mod, pv, ps.sub, mr) || !mr.den.empty() ||
        !poly_integral(mr.num) || !unit_solve(mr.num, taken, mv, mdef)) {
      why =
          "the modulus must be an integer, or have a variable with "
          "coefficient 1";
      return -1;
    }
    std::set<std::string> modded{pv.names[mv]};
    std::map<int, Poly> sub = ps.sub;
    auto compose = [&](int v, const Poly& def) {
      std::map<int, Poly> one{{v, def}};
      for (auto& kv : sub) {
        if (!poly_subst(kv.second, one, kv.second)) {
          return false;
        }
      }
      sub[v] = def;
      taken.insert(v);
      return true;
    };
    if (!compose(mv, mdef)) {
      why = "this congruence is too large to check";
      return -1;
    }
    // Moduli are compared before any fact is applied: n := 0 would turn
    // gcd(n, n + 1) into another number.
    const std::map<int, Poly> sub0 = sub;
    // Equations hold modulo M too (a b = 6 gives a | 6): an equation that
    // reduces to a number k says M | k, one with a variable of coefficient
    // 1 is used to remove it.
    std::vector<std::pair<int64_t, int>> eq_consts;
    for (auto* x : s.facts) {
      if (x->kind != F_EQ || x->forms.size() != 1) {
        continue;
      }
      RatFun dl, dr, d;
      Rat k;
      if (!rf_sub(*x->forms[0].l, sub0, dl) ||
          !rf_sub(*x->forms[0].r, sub0, dr) || !ratfun_sub(dl, dr, d) ||
          !d.den.empty() || !poly_integral(d.num) || !poly_constant(d.num, k) ||
          k.d != 1 || k.n == 0) {
        continue;
      }
      eq_consts.push_back({k.n < 0 ? -k.n : k.n, x->line});
    }
    // Known congruences modulo a multiple of M, used as equations mod M.
    // One that reduces to a number k says M | k (n + 1 | n^2 + 1 gives
    // n + 1 | 2): the claim then holds if it reduces to a multiple of the
    // gcd of those numbers.
    std::vector<int> from;
    int64_t kgcd = 0;
    std::vector<int> kfrom;
    for (auto& ec : eq_consts) {
      kgcd = std::gcd(kgcd, ec.first);
      kfrom.push_back(ec.second);
    }
    for (auto* x : s.facts) {
      if (x->kind != F_CONG || !x->mod) {
        continue;
      }
      RatFun fm, dl, dr, d;
      if (!rf_sub(*x->mod, sub0, fm) || !fm.den.empty() ||
          !poly_is_zero(fm.num)) {
        continue;  // not a multiple of M
      }
      std::set<std::string> names = modded;
      if (hidden_use(*x->forms[0].l, x->forms[0].l->root, names, false) ||
          hidden_use(*x->forms[0].r, x->forms[0].r->root, names, false) ||
          !rf_sub(*x->forms[0].l, sub, dl) ||
          !rf_sub(*x->forms[0].r, sub, dr) || !ratfun_sub(dl, dr, d) ||
          !d.den.empty() || !poly_integral(d.num)) {
        continue;
      }
      Rat k;
      if (poly_constant(d.num, k)) {
        if (k.d == 1 && k.n != 0) {
          kgcd = std::gcd(kgcd, k.n < 0 ? -k.n : k.n);
          kfrom.push_back(x->line);
        }
        continue;
      }
      int u;
      Poly udef;
      if (!unit_solve(d.num, taken, u, udef) || !compose(u, udef)) {
        continue;
      }
      modded.insert(pv.names[u]);
      from.push_back(x->line);
    }
    if (hidden_use(*f.l, f.l->root, modded, false) ||
        hidden_use(*f.r, f.r->root, modded, false)) {
      why =
          "the modulus, or a number known only modulo it, appears in an "
          "exponent or a function";
      return -1;
    }
    RatFun a, c, d;
    Rat t;
    bool vanishes =
        rf_sub(*f.l, sub, a) && rf_sub(*f.r, sub, c) && ratfun_sub(a, c, d) &&
        d.den.empty() &&
        (poly_is_zero(d.num) ||
         (kgcd > 0 && poly_constant(d.num, t) && t.d == 1 && t.n % kgcd == 0));
    if (!vanishes) {
      why = "could not verify this congruence from the facts known here";
      return -1;
    }
    if (!poly_is_zero(d.num)) {
      from.insert(from.end(), kfrom.begin(), kfrom.end());
    }
    sym_from = from;
    sym_used.assign(used.begin(), used.end());
    return 1;
  }

  // What the last verified symbolic congruence used.
  std::vector<int> sym_from;
  std::vector<std::string> sym_used;

  static bool zero_expr(const Expr& e) {
    Rat v;
    return rat_eval(e, {}, v) == 1 && v.n == 0;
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
    // A modulus named by a definition ("Take $p = 7$. Then $p | 91$.").
    if (m == 0 && mod->n[mod->root].k == N_VAR) {
      for (auto* bd : scope(b).binds) {
        if (bd->var == mod->n[mod->root].text && const_int(bd->def) != 0) {
          mod = bd->def;
          m = const_int(mod);
        }
      }
    }
    if (m == 0) {
      // A modulus that is not a number: the algebra of section 4n.
      why.clear();
      if (!negated && symbolic_congruence(b, f, mod, why) == 1) {
        return 1;
      }
      if (why.empty()) {
        why = negated ? "a congruence that fails modulo a variable is not "
                        "checked automatically"
                      : "the modulus must be a nonzero integer constant";
      }
      return -1;
    }
    if (vacuous(b)) {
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

  // Moduli for which the proof has given the reason a divisibility passes
  // from a power to its base (cited, or proved by contradiction).
  std::set<int64_t> euclid_known;

  // "2 | a^2, so 2 | a", "a^2 = 2b^2, so 2 | a": a claim m | x about one
  // variable that follows only from facts in which x occurs squared or
  // higher. Residues check it mechanically, but it is Euclid's lemma, the
  // crux of many proofs, so the proof must say why. base: x.
  bool euclid_step(int b, const Form& f, int64_t m, std::string& base) {
    Poly p;
    if (m < 2 || !form_poly(f, {}, true, p) || p.t.size() != 1) {
      return false;
    }
    const Mono& mono = p.t.begin()->first;
    if (mono.size() != 1 || mono[0].second != 1) {
      return false;
    }
    int x = mono[0].first;
    base = pv.names[x];
    Scope s = scope(b);
    for (auto* bd : s.binds) {
      if (bd->var == base) {
        return false;
      }
    }
    Scope kept = s;
    kept.facts.clear();
    bool hidden = false;
    for (auto* k : s.facts) {
      // What a wrong step stated proves nothing, so it cannot stand in for
      // the lemma either.
      if (k->taint > 0) {
        continue;
      }
      bool only_powers = false;
      if ((k->kind == F_EQ || k->kind == F_CONG) && k->forms.size() == 1) {
        Poly q;
        if (form_poly(k->forms[0], {}, true, q)) {
          bool has = false, low = false;
          for (auto& term : q.t) {
            for (auto& ve : term.first) {
              if (ve.first == x) {
                has = true;
                low = low || ve.second < 2;
              }
            }
          }
          only_powers = has && !low;
        }
      }
      if (only_powers) {
        hidden = true;
      } else {
        kept.facts.push_back(k);
      }
    }
    if (!hidden) {
      return false;
    }
    std::set<std::string> fv;
    vars_of(f, fv);
    int64_t w = working_modulus(kept, m, fv.size());
    std::string why;
    int r = all_residues(
        kept, {f.l, f.r}, w,
        [&](const RatVals& v) {
          int64_t res = residue(f, v, m);
          return res < 0 ? -1 : (int)(res == 0);
        },
        why);
    return r == 0;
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

  // An integer point where l ≢ r modulo a modulus that is not a number
  // (or l ≡ r, for a negated claim).
  bool symbolic_counterexample(int b, const Fact& lf, bool negated, Step& st) {
    RatVals v;
    int64_t got = 0;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          Rat a, c, d, m;
          if (rat_eval(*lf.forms[0].l, vals, a) != 1 ||
              rat_eval(*lf.forms[0].r, vals, c) != 1 || !rat_sub(a, c, d) ||
              rat_eval(*lf.mod, vals, m) != 1 || d.d != 1 || m.d != 1 ||
              m.n == 0) {
            return false;
          }
          int64_t mm = m.n < 0 ? -m.n : m.n;
          int64_t r = ((d.n % mm) + mm) % mm;
          if (negated ? r != 0 : r == 0) {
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

  // A disjunction whose alternatives are congruences (or divisibility)
  // with number moduli: every residue class satisfies one of them. A
  // class where none holds is a counterexample.
  bool cong_disjunction(int b, const ProofClaim& cl, Step& st) {
    struct Alt {
      Form f;
      int64_t m;
      bool neg;
    };

    std::vector<Alt> alts;
    std::vector<const Expr*> exprs;
    int64_t w = 1;
    for (auto& ch : cl.stmt.any) {
      if (ch.terms.size() != 2 || ch.ops.size() != 1) {
        return false;
      }
      int op = ch.ops[0];
      Alt a;
      if (op == R_CONG || op == R_NCONG) {
        a.f = Form{&ch.terms[0], &ch.terms[1]};
        a.m = ch.has_mod ? const_int(&ch.modulus) : 0;
        a.neg = op == R_NCONG;
      } else if (op == R_DIV || op == R_NDIV) {
        a.f = Form{&ch.terms[1], zero};
        a.m = const_int(&ch.terms[0]);
        a.neg = op == R_NDIV;
      } else {
        return false;
      }
      if (a.m == 0) {
        return false;
      }
      a.m = a.m < 0 ? -a.m : a.m;
      w = lcm_of(w, a.m);
      exprs.push_back(a.f.l);
      exprs.push_back(a.f.r);
      alts.push_back(a);
    }
    if (vacuous(b)) {
      st.status = ST_OK;
      st.tactic = T_CONTRADICTION;
      return true;
    }
    Scope s = scope(b);
    std::set<std::string> fv;
    for (auto* e : exprs) {
      vars_rec(*e, e->root, fv);
    }
    int64_t wm = working_modulus(s, w, fv.size());
    std::string why;
    int r = all_residues(
        s, exprs, wm,
        [&](const RatVals& v) {
          for (auto& a : alts) {
            int64_t res = residue(a.f, v, a.m);
            if (res < 0) {
              return -1;
            }
            if (a.neg ? res != 0 : res == 0) {
              return 1;
            }
          }
          return 0;
        },
        why);
    if (r == 1) {
      st.status = ST_OK;
      st.tactic = T_RESIDUES;
      st.mod = w;
      if (goal_is_cong_or && cong_or_key(cl.stmt) == goal_cong_or_key) {
        cong_or_done.insert(b);
        // "So ..." after the cases still sits in the last case: the goal
        // holds wherever the same check passes without the case's
        // conditions, up to the root.
        int up = g.branches[b].parent;
        if (up >= 0 && !cong_or_done.count(up)) {
          Step outer;
          cong_disjunction(up, cl, outer);
        }
      }
      return true;
    }
    // An integer point where no alternative holds.
    RatVals v;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          for (auto& a : alts) {
            int64_t res = residue(a.f, vals, a.m);
            if (res < 0 || (a.neg ? res != 0 : res == 0)) {
              return false;
            }
          }
          return true;
        },
        v);
    if (found) {
      st.status = ST_WRONG;
      st.witness = vals_json(v);
      return true;
    }
    st.status = ST_REVIEW;
    st.reason = why.empty() ? "could not verify this disjunction of "
                              "congruences from the facts known here"
                            : why;
    return true;
  }

  // A claim with congruences or divisibility. '=' links in a congruence
  // chain must hold as equations.
  void number_claim(int b, const ProofClaim& cl, Step& st) {
    const Chain& ch = cl.stmt.any[0];
    std::vector<Fact> facts = facts_of(cl.stmt, cl.line);
    // A known fact restated: "since p does not divide a".
    if (facts.size() == 1 && ch.ops.size() == 1) {
      Scope s = scope(b);
      for (auto* f : s.facts) {
        if (f->kind == facts[0].kind && same_fact(*f, facts[0])) {
          st.status = ST_OK;
          st.tactic = T_FACT;
          st.from = {f->line};
          return;
        }
      }
    }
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
      std::string base;
      if (r == 1 && !negated && euclid_step(b, lf.forms[0], m, base)) {
        if (cl.euclid) {
          euclid_known.insert(m);
        } else if (!euclid_known.count(m)) {
          // True, but the step is the lemma itself: the rubric takes points,
          // or a person decides what it costs.
          std::string ms = std::to_string(m);
          st.reason = "concludes " + ms + " | " + base + " from a power of " +
                      base +
                      " without saying why: this is Euclid's lemma "
                      "(a prime dividing a^k divides a); cite it (\"since " +
                      ms + " is prime\") or prove it";
          st.status = ST_GAP;
          st.rule = "lemma_gap";
          st.rule_key = ms;
          st.mod = m;
          record(st, lf);
          add_fact(b, lf);
          return;
        }
      }
      if (r == 1) {
        st.status = ST_OK;
        if (m == 0) {
          // Modulo a variable: algebra, perhaps Fermat or Wilson.
          st.tactic = T_MODULO;
          for (int x : sym_from) {
            if (std::find(st.from.begin(), st.from.end(), x) == st.from.end()) {
              st.from.push_back(x);
            }
          }
          for (auto& u : sym_used) {
            if (st.reason.find(u) == std::string::npos) {
              st.reason += (st.reason.empty() ? "by " : " and ") + u;
            }
          }
        } else if (st.tactic != T_MODULO) {
          st.tactic = T_RESIDUES;
        }
        st.mod = std::max(st.mod, m);
        add_fact(b, lf);
        st.proven_cong.push_back(lf);
        continue;
      }
      if (ch.ops.size() > 1) {
        st.link = form_text(lf.forms[0]) + " (mod " +
                  canon_rec(*lf.mod, lf.mod->root) + ")";
      }
      if (m > 0 && congruence_counterexample(b, lf.forms[0], m, negated, st)) {
        st.status = ST_WRONG;
        st.mod = m;
        return;
      }
      if (m == 0 && !over_budget &&
          symbolic_counterexample(b, lf, negated, st)) {
        st.status = ST_WRONG;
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

  // Integers introduced by write_as, with the branch that introduced them:
  // a sibling case may introduce the same name again.
  std::map<std::string, int> written;

  // Branch a is b or one of its ancestors.
  bool encloses(int a, int b) const {
    for (int x = b; x >= 0; x = g.branches[x].parent) {
      if (x == a) {
        return true;
      }
    }
    return false;
  }

  // ------------------------------------------ described numbers, primes
  //
  // docs/proof-engine.md, section 4zb. "Let $p$ be the smallest divisor
  // of $n$ greater than $1$": p exists when n > 1 (n itself is such a
  // divisor), p | n and p > 1, and no d with 1 < d < p divides n, a fact
  // given wherever a claim says something about d | n.

  std::map<std::string, std::string> least_of;  // p -> n, as written
  std::map<std::string, int> least_branch;      // p -> where it was chosen
  std::map<std::string, bool> least_ok;         // p -> n > 1 was shown

  // Parses src into facts, keeping the statement alive.
  std::vector<Fact> facts_from(const std::string& src, int line) {
    kept_stmts.emplace_back();
    Statement& st = kept_stmts.back();
    std::string err;
    if (!parse_spec(src, "claim", st, err)) {
      return {};
    }
    return facts_of(st, line);
  }

  bool least_divisor_claim(int b, const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2) {
      return false;
    }
    const Expr& pe = sm.any[0].terms[0];
    if (pe.n[pe.root].k != N_VAR) {
      return false;
    }
    std::string p = pe.n[pe.root].text;
    const std::string& n = cl.least_divisor;
    if (!least_of.count(p)) {
      if (allowed.count(p) || params.count(p)) {
        return false;  // a number already known: nothing to describe
      }
      std::vector<Fact> big = facts_from("(" + n + ") > 1", cl.line);
      std::set<std::string> nv;
      for (auto& f : big) {
        for (auto& fm : f.forms) {
          vars_of(fm, nv);
        }
      }
      bool known = !big.empty();
      for (auto& v : nv) {
        known = known && (allowed.count(v) > 0 || params.count(v) > 0);
      }
      if (!known) {
        return false;
      }
      allowed.insert(p);
      ints.insert(p);
      written[p] = b;
      least_of[p] = n;
      least_branch[p] = b;
      least_ok[p] = prove_fact(b, big[0], cl.line);
      if (b == 0 && least_ok[p]) {
        described[p] = "the smallest divisor of " + n + " greater than 1";
      }
    }
    for (auto& f : facts_of(sm, cl.line)) {
      add_fact(b, f);
    }
    if (!least_ok[p]) {
      st.status = ST_REVIEW;
      st.reason = "the smallest divisor of " + n +
                  " greater than 1 exists only if " + n +
                  " > 1, which is not shown";
      return true;
    }
    st.status = ST_OK;
    st.tactic = T_KNOWN;
    st.reason = p + " is the smallest divisor of " + n +
                " greater than 1; it exists since " + n + " > 1";
    return true;
  }

  // "$a | n$" with 1 < a < p, p the smallest divisor of n greater than 1:
  // by minimality a does not divide n, a fact for the line.
  void least_divisor_line(size_t first, int line) {
    if (least_of.empty()) {
      return;
    }
    int b = g.claims[first].branch;
    for (size_t i = first; i < g.claims.size() && g.claims[i].line == line;
         i++) {
      const Statement& sm = g.claims[i].stmt;
      if (sm.kind != S_CHAIN) {
        continue;
      }
      for (auto& ch : sm.any) {
        for (size_t k = 0; k + 1 < ch.terms.size(); k++) {
          if (ch.ops[k] != R_DIV && ch.ops[k] != R_NDIV) {
            continue;
          }
          const Expr& d = ch.terms[k];
          const Expr& m = ch.terms[k + 1];
          for (auto& kv : least_of) {
            const std::string& p = kv.first;
            if (!least_ok[p] || !encloses(least_branch[p], b)) {
              continue;
            }
            std::vector<Fact> same =
                facts_from("(" + infix(m) + ") = (" + kv.second + ")", line);
            if (same.empty() || !prove_fact(b, same[0], line)) {
              continue;
            }
            std::string dt = infix(d);
            if (dt == p || !integral(b, d, d.root)) {
              continue;
            }
            std::vector<Fact> lo = facts_from("(" + dt + ") > 1", line);
            std::vector<Fact> hi = facts_from("(" + dt + ") < " + p, line);
            if (lo.empty() || hi.empty() || !prove_fact(b, lo[0], line) ||
                !prove_fact(b, hi[0], line)) {
              continue;
            }
            for (auto& f :
                 facts_from("(" + dt + ") !| (" + kv.second + ")", line)) {
              add_fact(b, f);
            }
            minimal_note[(int)i] = "by the minimality of " + p + ", " + dt +
                                   " does not divide " + kv.second + " (1 < " +
                                   dt + " < " + p + ")";
          }
        }
      }
    }
  }

  // ------------------------------------------- "no prime divisor" (4zc)
  //
  // "Suppose some $n >= 2$ has no prime divisor and take the smallest such
  // $n$": a contradiction block that assumes the goal exists p in PP: p | n
  // fails at n. Inside it, n is not prime (a prime divides itself), a prime
  // dividing n contradicts it, and by minimality each a < n meeting the
  // problem's conditions has a prime divisor. The block proves the goal.

  std::map<int, std::string> no_prime_at;  // block -> n
  int exists_contra_line = 0;              // where such a block proved it

  std::string no_prime_of(int b) {
    for (; b > 0; b = g.branches[b].parent) {
      auto it = no_prime_at.find(b);
      if (it != no_prime_at.end()) {
        return it->second;
      }
    }
    return "";
  }

  // The goal is "exists p in PP: p | n": n, or "" otherwise.
  std::string prime_goal_var() {
    if (!exists_goal || exist_set != "PP" || exist_vars.size() != 1 ||
        !goal_is_cong || !goal_cong.mod ||
        canon_of(goal_cong.mod) != exist_vars[0] ||
        canon_of(goal_cong.forms[0].r) != "0") {
      return "";
    }
    const Expr* l = goal_cong.forms[0].l;
    return l->n[l->root].k == N_VAR ? l->n[l->root].text : "";
  }

  // The goal holds by a contradiction block of this kind, at the root.
  bool exists_by_contradiction(const std::vector<Step>& all) const {
    if (exists_contra_line == 0) {
      return false;
    }
    for (auto& s : all) {
      if (s.line == exists_contra_line && s.status == ST_OK &&
          s.math.find("has a prime divisor") != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  // "$n$ has no prime divisor" as the block's assumption, and "$n$ is not
  // prime" inside it.
  bool no_prime_claim(int b, const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (!cl.no_prime.empty()) {
      if (cl.role != PR_CASE || g.branches[b].kind != B_CONTRA) {
        st.status = ST_REVIEW;
        st.reason = "that " + cl.no_prime +
                    " has no prime divisor is not checked automatically";
        return true;
      }
      no_prime_at[b] = cl.no_prime;
      if (sm.kind == S_CHAIN) {
        return false;  // "$n >= 2$ has no prime divisor": n >= 2 as well
      }
      st.status = ST_CASE;
      st.reason =
          "assumed for contradiction: " + cl.no_prime + " has no prime divisor";
      return true;
    }
    std::string np = no_prime_of(b);
    if (np.empty() || sm.kind != S_MEM || !sm.negated || sm.set != "PP" ||
        canon_of(own(sm.expr)) != np) {
      return false;
    }
    for (auto& f : facts_of(sm, cl.line)) {
      add_fact(b, f);
    }
    st.status = ST_OK;
    st.tactic = T_FACT;
    st.reason = np + " has no prime divisor, and a prime divides itself";
    return true;
  }

  // e < n and the problem's conditions on n at e: minimality reaches e.
  bool below_minimal(int b, const std::string& n, const Expr* e, int line) {
    if (!integral(b, *e, e->root)) {
      return false;
    }
    std::vector<Fact> lt = facts_from("(" + infix(*e) + ") < " + n, line);
    if (lt.empty() || !prove_fact(b, lt[0], line)) {
      return false;
    }
    for (auto& h : in.spec.hypotheses) {
      kept_stmts.emplace_back();
      Statement& hs = kept_stmts.back();
      std::string err;
      std::set<std::string> hv;
      if (!parse_spec(h, "hypothesis", hs, err)) {
        continue;
      }
      stmt_vars(hs, hv);
      if (!hv.count(n)) {
        continue;
      }
      for (auto& f : facts_of(hs, 0)) {
        if (!prove_fact(b, subst_fact(f, {{n, e}}, line), line)) {
          return false;
        }
      }
    }
    return true;
  }

  // "By minimality $a$ has a prime divisor $p$": p | a with p a new prime,
  // when a is below the smallest n with no prime divisor.
  bool prime_divisor_claim(int b, const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_DIV) {
      return false;
    }
    const std::string& p = cl.prime_divisor;
    if (allowed.count(p) || params.count(p)) {
      return false;
    }
    const Expr* a = &sm.any[0].terms[1];
    int cb = minimal_block(b);
    std::string n = cb < 0 ? "" : g.branches[cb].minimal;
    bool ok = cb >= 0 && no_prime_at.count(cb) && no_prime_at[cb] == n &&
              prime_goal_var() == n && below_minimal(b, n, a, cl.line);
    allowed.insert(p);
    ints.insert(p);
    prime_vars.insert(p);
    written[p] = b;
    for (auto& f : facts_from(p + " >= 2", cl.line)) {
      add_fact(b, f);
    }
    for (auto& f : facts_of(sm, cl.line)) {
      add_fact(b, f);
    }
    if (!ok) {
      st.status = ST_REVIEW;
      st.reason = "that " + infix(*a) + " has a prime divisor is not shown";
      return true;
    }
    st.status = ST_OK;
    st.tactic = T_KNOWN;
    st.reason =
        "by minimality: " + infix(*a) + " < " + n + " has a prime divisor " + p;
    return true;
  }

  // "Suppose $p$ is not prime. Then $p = a b$": with p >= 2 and p notin
  // PP, new integers a, b with p = a b and 1 < a, b < p. Each divisibility
  // p | X known here gives a | X and b | X.
  bool composite_split(int b, const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_EQ) {
      return false;
    }
    const Expr& v = sm.any[0].terms[0];
    const Expr& e = sm.any[0].terms[1];
    const Node& r = e.n[e.root];
    if (v.n[v.root].k != N_VAR || r.k != N_MUL || r.kids.size() != 2) {
      return false;
    }
    std::string p = v.n[v.root].text;
    const Node& xa = e.n[r.kids[0]];
    const Node& xb = e.n[r.kids[1]];
    if (xa.k != N_VAR || xb.k != N_VAR || xa.text == xb.text ||
        allowed.count(xa.text) || allowed.count(xb.text) || !ints.count(p)) {
      return false;
    }
    Scope s = scope(b);
    bool composite = false;
    for (auto* f : s.facts) {
      if (f->kind == F_NMEM && f->set == "PP" && canon_of(f->forms[0].l) == p) {
        composite = true;
      }
    }
    std::vector<Fact> two = facts_from(p + " >= 2", cl.line);
    if (!composite || two.empty() || !prove_fact(b, two[0], cl.line)) {
      return false;
    }
    std::vector<std::string> divides;  // X with p | X known here
    for (auto* f : s.facts) {
      if (f->kind == F_CONG && f->mod && canon_of(f->mod) == p &&
          canon_of(f->forms[0].r) == "0") {
        divides.push_back(infix(*f->forms[0].l));
      }
    }
    for (const std::string& x : {xa.text, xb.text}) {
      ints.insert(x);
      allowed.insert(x);
      written[x] = b;
    }
    for (auto& f : facts_of(sm, cl.line)) {
      add_fact(b, f);
    }
    for (const std::string& x : {xa.text, xb.text}) {
      for (auto& src : {x + " > 1", x + " < " + p}) {
        for (auto& f : facts_from(src, cl.line)) {
          add_fact(b, f);
        }
      }
      for (auto& d : divides) {
        for (auto& f : facts_from(x + " | (" + d + ")", cl.line)) {
          add_fact(b, f);
        }
      }
    }
    st.status = ST_OK;
    st.tactic = T_WRITE;
    st.reason = p + " >= 2 is not prime, so " + p + " = " + xa.text + " " +
                xb.text + " with 1 < " + xa.text + ", " + xb.text + " < " + p;
    return true;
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
        auto w = written.find(x);
        bool stale = w != written.end() && !encloses(w->second, b);
        if ((allowed.count(x) && !stale) || !k.empty()) {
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
      written[k] = b;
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
    // An integer atom solved by an equation (gcd(a, b) = -1) is replaced
    // too; roots and |x| stay atoms, their side facts need them.
    std::map<int, Poly> atoms;
    for (auto& kv : sub) {
      if (integer_atom(pv.names[kv.first])) {
        atoms.insert(kv);
      }
    }
    if (!atoms.empty()) {
      if (!poly_subst(d.num, atoms, d.num)) {
        return false;
      }
      for (auto& den : d.den) {
        if (!poly_subst(den, atoms, den)) {
          return false;
        }
      }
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

  // seed: variables written as powers of their roots (root_scope).
  void poly_scope(const Scope& s, PolyScope& ps,
                  const std::map<int, Poly>* seed = nullptr) {
    ps.sub = param_sub();
    if (seed) {
      for (auto& kv : *seed) {
        ps.sub[kv.first] = kv.second;
      }
    }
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
      const std::string& n = pv.names[v];
      // floor(E) and ceil(E) are integers whatever E is.
      bool rounded = n.rfind("floor(", 0) == 0 || n.rfind("ceil(", 0) == 0;
      if (!ints.count(n) && !rounded) {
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
    // A fact with a denominator that another fact shows positive, such as
    // S <= 2 - 1/k with k >= 1, also counts as its numerator alone:
    // 2k - 1 - kS >= 0 rather than k(2k - 1 - kS) >= 0.
    size_t base = out.size();
    for (auto it = s.facts.rbegin(); it != s.facts.rend() && base < 16; ++it) {
      Form f;
      bool strict = false;
      RatFun a, b, d;
      if (!oriented(**it, f, strict) || !ratfun_of(*f.l, pv, ps.sub, a) ||
          !ratfun_of(*f.r, pv, ps.sub, b) || !ratfun_sub(a, b, d) ||
          d.den.empty()) {
        continue;
      }
      bool ok = true;
      for (auto& gf : grouped(d.den)) {
        if (gf.second % 2 == 0) {
          continue;
        }
        bool pos = false;
        for (size_t i = 0; i < base && !pos; i++) {
          Poly diff;
          Rat k;
          pos = poly_sub(gf.first, out[i].p, diff) && poly_constant(diff, k) &&
                (k.n > 0 || (k.n == 0 && out[i].strict));
        }
        Rat k;
        pos = pos || (poly_constant(gf.first, k) && k.n > 0);
        ok = ok && pos;
      }
      if (!ok || poly_is_zero(d.num)) {
        continue;
      }
      Col c;
      c.p = d.num;
      c.kind = C_FACT;
      c.strict = strict;
      c.lines = {(*it)->line};
      bool dup = false;
      for (auto& o : out) {
        dup = dup || (poly_equal(o.p, c.p) && o.strict == c.strict);
      }
      if (!dup) {
        c.label = paren(c.p);
        out.push_back(std::move(c));
      }
    }
    return out;
  }

  // a = b or a = -b, compared term by term without building -b (this runs
  // for every pair of candidate squares).
  static bool same_up_to_sign(const Poly& a, const Poly& b) {
    if (a.t.size() != b.t.size()) {
      return false;
    }
    bool same = true, neg = true;
    for (auto i = a.t.begin(), j = b.t.begin(); i != a.t.end(); ++i, ++j) {
      if (i->first != j->first) {
        return false;
      }
      same = same && i->second.n == j->second.n && i->second.d == j->second.d;
      neg = neg && i->second.n == -j->second.n && i->second.d == j->second.d;
      if (!same && !neg) {
        return false;
      }
    }
    return true;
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

  // Facts about the atoms in use: sqrt(x) >= 0 and sqrt(x)^2 = x, 2^n > 0.
  void add_sides(PolyScope& ps, std::vector<Col>& facts, const Poly* t) {
    std::set<int> used;
    auto mark = [&](const Poly& p) {
      for (int v : poly_vars(p)) {
        used.insert(v);
      }
    };
    if (t) {
      mark(*t);
    }
    for (auto& f : facts) {
      mark(f.p);
    }
    for (auto& e : ps.eqs) {
      mark(e.first);
    }
    for (int round = 0; round < 2; round++) {
      for (auto& sd : pv.sides) {
        if (used.count(sd.var) && sd.has_eq) {
          mark(sd.eq);
        }
      }
    }
    for (auto& sd : pv.sides) {
      if (!used.count(sd.var)) {
        continue;
      }
      if (sd.has_eq && !poly_is_zero(sd.eq)) {
        bool dup = false;
        for (auto& e : ps.eqs) {
          dup = dup || poly_equal(e.first, sd.eq);
        }
        if (!dup) {
          ps.eqs.push_back({sd.eq, 0});
        }
      }
      if (sd.nonneg || sd.positive) {
        Col c;
        c.p = poly_var(sd.var);
        c.kind = C_FACT;
        c.strict = sd.positive;
        c.label = pv.names[sd.var];
        bool dup = false;
        for (auto& o : facts) {
          dup = dup || (poly_equal(o.p, c.p) && o.strict == c.strict);
        }
        if (!dup) {
          facts.push_back(c);
        }
      }
    }
  }

  static int tactic_rank(int t) {
    return t == T_SQUARES ? 3 : (t == T_PRODUCT ? 2 : (t == T_SUM ? 1 : 4));
  }

  // Verifies "claim" (an ordered fact) in branch b.
  // u mod p as a fraction a/b with |a|, |b| < 2^15, or false.
  static bool small_fraction(uint64_t u, uint64_t p, Rat& out) {
    const int64_t bound = 1 << 15;
    int64_t r0 = (int64_t)p, r1 = (int64_t)(u % p), t0 = 0, t1 = 1;
    while (r1 >= bound) {
      int64_t q = r0 / r1;
      int64_t r2 = r0 - q * r1, t2 = t0 - q * t1;
      r0 = r1;
      r1 = r2;
      t0 = t1;
      t1 = t2;
    }
    if (t1 == 0 || t1 >= bound || t1 <= -bound) {
      return false;
    }
    out = t1 < 0 ? Rat{-r1, -t1} : Rat{r1, t1};
    return true;
  }

  // The coefficients c with target = sum c_j terms[j] at every point, mod p:
  // Gauss-Jordan on the term columns, free columns set to 0. False when no
  // combination fits.
  bool solve_combination(const Scope& s, uint64_t p,
                         const std::vector<Term>& terms, const Term& target,
                         std::vector<uint64_t>& c) {
    std::vector<Term> all = terms;
    all.push_back(target);
    size_t n = terms.size();
    std::vector<std::vector<uint64_t>> a;
    if (!table(s, p, all, std::max<int>(24, (int)n + 13), a)) {
      return false;
    }
    std::vector<int> pivot_col;
    size_t r = 0;
    for (size_t col = 0; col < n && r < a.size(); col++) {
      size_t piv = r;
      while (piv < a.size() && a[piv][col] == 0) {
        piv++;
      }
      if (piv == a.size()) {
        continue;
      }
      std::swap(a[piv], a[r]);
      uint64_t inv = minv(a[r][col], p);
      for (auto& v : a[r]) {
        v = mmul(v, inv, p);
      }
      for (size_t i = 0; i < a.size(); i++) {
        if (i != r && a[i][col] != 0) {
          uint64_t f = a[i][col];
          for (size_t j = 0; j <= n; j++) {
            a[i][j] = msub(a[i][j], mmul(f, a[r][j], p), p);
          }
        }
      }
      pivot_col.push_back((int)col);
      r++;
    }
    for (size_t i = r; i < a.size(); i++) {
      if (a[i][n] != 0) {
        return false;
      }
    }
    c.assign(n, 0);
    for (size_t i = 0; i < pivot_col.size(); i++) {
      c[pivot_col[i]] = a[i][n];
    }
    return true;
  }

  // "S <= A and A <= B, so S <= B", whatever the denominators: the claim in
  // zero form is a combination of known facts with constant coefficients,
  // nonnegative on the inequalities (and positive on a strict one, for a
  // strict claim). Solved at random points modulo two primes, the
  // coefficients read as small fractions and checked against each other.
  bool fact_combination(const Scope& s, const Form& claim, bool strict,
                        Cert& out) {
    std::vector<const Fact*> facts;
    std::vector<Term> terms;
    std::vector<int> kind;  // 0 equation, 1 >= 0, 2 > 0
    for (auto it = s.facts.rbegin(); it != s.facts.rend(); ++it) {
      const Fact* f = *it;
      if (facts.size() >= 30) {
        break;
      }
      Form o;
      bool st = false;
      if (f->kind == F_EQ && f->forms.size() == 1) {
        o = f->forms[0];
      } else if (!oriented(*f, o, st)) {
        continue;
      }
      std::vector<std::vector<uint64_t>> probe;
      if (!table(s, p1, {Term{{o}, nullptr}}, 3, probe)) {
        continue;
      }
      facts.push_back(f);
      terms.push_back(Term{{o}, nullptr});
      kind.push_back(f->kind == F_EQ ? 0 : (st ? 2 : 1));
    }
    if (facts.empty()) {
      return false;
    }
    Term target{{claim}, nullptr};
    std::vector<uint64_t> c1, c2;
    if (!solve_combination(s, p1, terms, target, c1) ||
        !solve_combination(s, p2, terms, target, c2)) {
      return false;
    }
    bool strict_used = false, order_used = false;
    std::vector<std::pair<int, std::string>> parts;  // (line, "c * (line n)")
    std::vector<int> from;
    for (size_t j = 0; j < facts.size(); j++) {
      if (c1[j] == 0 && c2[j] == 0) {
        continue;
      }
      Rat q;
      if (!small_fraction(c1[j], p1, q)) {
        return false;
      }
      uint64_t back = mmul(mred(q.n, p2), minv(mred(q.d, p2), p2), p2);
      if (back != c2[j] || (kind[j] != 0 && q.n < 0)) {
        return false;
      }
      order_used = order_used || kind[j] != 0;
      strict_used = strict_used || kind[j] == 2;
      from.push_back(facts[j]->line);
      parts.push_back(
          {facts[j]->line,
           rat_text(q) + " * (line " + std::to_string(facts[j]->line) + ")"});
    }
    if (!order_used || (strict && !strict_used)) {
      return false;
    }
    std::sort(from.begin(), from.end());
    std::sort(parts.begin(), parts.end());
    std::string text;
    for (auto& pt : parts) {
      text += (text.empty() ? "" : " + ") + pt.second;
    }
    out.tactic = T_SUM;
    out.from = from;
    out.terms = 0;
    out.text = "the claim is " + text;
    return true;
  }

  // ------------------------------------------------------------- roots
  //
  // Inequalities with roots (docs/proof-engine.md, 4c). Roots of monomials:
  // a variable under a root is written as a power of a new variable, its
  // root (a = s^2 needs a >= 0; odd roots need nothing), so sqrt(ab) = st
  // and a + b >= 2 sqrt(ab) is (s - t)^2 >= 0. Any other square root is
  // removed by squaring.

  // What the facts say about the sign of variable v: 0 nothing, 1 >= 0,
  // 2 > 0.
  int var_sign(const Scope& s, const PolyScope& ps, int v) {
    int best = 0;
    for (auto* x : s.facts) {
      Form o;
      bool st = false;
      Poly p;
      if (!oriented(*x, o, st) || !form_poly(o, ps.sub, false, p) ||
          p.t.size() != 1) {
        continue;
      }
      const auto& term = *p.t.begin();
      if (term.first == Mono{{v, 1}} && term.second.n > 0) {
        best = std::max(best, st ? 2 : 1);
      }
    }
    return best;
  }

  static bool plain_name(const std::string& n) {
    return !n.empty() && n.find_first_of("(# ") == std::string::npos;
  }

  // The scope with each variable under a root of a monomial written as a
  // power of its root: the exponent is the least that makes every such
  // root a monomial. False when no variable qualifies.
  bool root_scope(const Scope& s, const Form& f, const PolyScope& base,
                  PolyScope& out, std::string& note) {
    std::vector<const Expr*> es{f.l, f.r};
    for (auto* x : s.facts) {
      for (auto& fm : x->forms) {
        es.push_back(fm.l);
        es.push_back(fm.r);
      }
    }
    for (auto* bd : s.binds) {
      es.push_back(bd->def);
    }
    std::map<int, int64_t> need;
    for (auto* e : es) {
      if (!e) {
        continue;
      }
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        if (x.k != N_CALL || x.kids.empty() ||
            (x.text != "sqrt" && x.text != "root")) {
          continue;
        }
        int64_t k = 2;
        RatFun idx, rad;
        if (x.text == "root") {
          Rat c;
          if (x.kids.size() != 2 ||
              !ratfun_of(expr_sub(*e, x.kids[0]), pv, base.sub, idx) ||
              !idx.den.empty() || !poly_constant(idx.num, c) || c.d != 1 ||
              c.n < 2 || c.n > 6) {
            continue;
          }
          k = c.n;
        }
        if (!ratfun_of(expr_sub(*e, x.kids.back()), pv, base.sub, rad) ||
            !rad.den.empty() || rad.num.t.size() != 1) {
          continue;
        }
        for (auto& ve : rad.num.t.begin()->first) {
          if (!plain_name(pv.names[ve.first])) {
            continue;
          }
          int64_t want = k / std::gcd(k, (int64_t)ve.second);
          int64_t& l = need[ve.first];
          l = l == 0 ? want : std::lcm(l, want);
        }
      }
    }
    std::map<int, Poly> seed;
    std::string parts;
    for (auto& kv : need) {
      int64_t l = kv.second;
      int sign = var_sign(s, base, kv.first);
      if (l < 2 || l > 6 || (l % 2 == 0 && sign == 0)) {
        continue;
      }
      std::string n = pv.names[kv.first];
      PolySide side;
      side.nonneg = sign >= 1;
      side.positive = sign == 2;
      std::string name = l == 2 ? "sqrt(" + n + ")"
                                : "root(" + std::to_string(l) + ", " + n + ")";
      int r = poly_atom(pv, name, side);
      Poly pw;
      if (!poly_pow(poly_var(r), (int)l, pw)) {
        continue;
      }
      seed[kv.first] = pw;
      parts += (parts.empty() ? "" : ", ") + n + " = " + name + "^" +
               std::to_string(l);
    }
    if (seed.empty()) {
      return false;
    }
    poly_scope(s, out, &seed);
    note = "with " + parts;
    return true;
  }

  // R when v is an atom with v^k = R (a root, |x|), nonnegative when k is
  // even.
  bool root_side(int v, int k, Poly& r) {
    for (auto& sd : pv.sides) {
      if (sd.var != v) {
        continue;
      }
      if (!sd.has_eq || (k % 2 == 0 && !(sd.nonneg || sd.positive))) {
        return false;
      }
      Poly sq;
      sq.t[Mono{{v, k}}] = Rat{1, 1};
      if (!poly_sub(sq, sd.eq, r)) {
        return false;
      }
      for (auto& kv : r.t) {
        for (auto& ve : kv.first) {
          if (ve.first == v) {
            return false;
          }
        }
      }
      return true;
    }
    return false;
  }

  // t = A + C v, with the powers of v reduced by v^k = R; false when a
  // power other than 0 and 1 remains.
  static bool split_root(const Poly& t, int v, int k, const Poly& r, Poly& a,
                         Poly& c) {
    for (auto& kv : t.t) {
      int e = 0;
      Mono rest;
      for (auto& ve : kv.first) {
        if (ve.first == v) {
          e = ve.second;
        } else {
          rest.push_back(ve);
        }
      }
      Poly term, rp;
      term.t[rest] = kv.second;
      if (e % k > 1 || !poly_pow(r, e / k, rp) || !poly_mul(term, rp, term)) {
        return false;
      }
      Poly& dst = e % k == 1 ? c : a;
      if (!poly_add(dst, term, dst)) {
        return false;
      }
    }
    return true;
  }

  // 2 when v is positive, 1 when nonnegative (atoms by their side facts,
  // variables by the facts), else 0.
  int sign_of(int v, const Scope& s, const PolyScope& ps) {
    for (auto& sd : pv.sides) {
      if (sd.var == v) {
        return sd.positive ? 2 : (sd.nonneg ? 1 : 0);
      }
    }
    return var_sign(s, ps, v);
  }

  // p divided by the monomial common to its terms, as far as the variables
  // of that monomial are positive (or nonnegative, for a claim that is not
  // strict): st(s - t)^2 >= 0 is (s - t)^2 >= 0.
  Poly without_content(const Poly& p, bool strict, const Scope& s,
                       const PolyScope& ps, std::string& note) {
    if (p.t.empty()) {
      return p;
    }
    std::map<int, int> common;
    for (auto& ve : p.t.begin()->first) {
      common[ve.first] = ve.second;
    }
    for (auto& kv : p.t) {
      std::map<int, int> here;
      for (auto& ve : kv.first) {
        here[ve.first] = ve.second;
      }
      for (auto& c : common) {
        c.second = std::min(c.second, here.count(c.first) ? here[c.first] : 0);
      }
    }
    Mono m;
    for (auto& c : common) {
      int sg = c.second > 0 ? sign_of(c.first, s, ps) : 0;
      if (sg == 2 || (sg == 1 && !strict)) {
        m.push_back({c.first, c.second});
      }
    }
    if (m.empty()) {
      return p;
    }
    Poly out;
    for (auto& kv : p.t) {
      std::map<int, int> e;
      for (auto& ve : kv.first) {
        e[ve.first] = ve.second;
      }
      for (auto& ve : m) {
        e[ve.first] -= ve.second;
      }
      Mono rest;
      for (auto& x : e) {
        if (x.second > 0) {
          rest.push_back({x.first, x.second});
        }
      }
      out.t[rest] = kv.second;
    }
    note = "dividing by " + mono_text(m, pv) + " > 0";
    return out;
  }

  // p with every square root and |x| of it to at most the first power:
  // sqrt(R)^2 = R, |x|^2 = x^2.
  Poly roots_reduced(const Poly& p0) {
    Poly p = p0;
    for (int round = 0; round < 3; round++) {
      bool changed = false;
      for (int v : poly_vars(p)) {
        Poly r, a, c, vc, next;
        bool high = false;
        for (auto& kv : p.t) {
          for (auto& ve : kv.first) {
            high = high || (ve.first == v && ve.second >= 2);
          }
        }
        if (!high || !root_side(v, 2, r) || !split_root(p, v, 2, r, a, c) ||
            !poly_mul(poly_var(v), c, vc) || !poly_add(a, vc, next)) {
          continue;
        }
        p = next;
        changed = true;
      }
      if (!changed) {
        break;
      }
    }
    return p;
  }

  bool nonneg_part(const Poly& p0, bool strict, int depth, const Scope& s,
                   const PolyScope& ps, const std::vector<Col>& facts,
                   Cert& out) {
    std::string note;
    Poly p = without_content(roots_reduced(p0), strict, s, ps, note);
    Rat k;
    bool ok;
    if (poly_constant(p, k)) {
      out = Cert{};
      out.tactic = T_SUM;
      ok = k.n > 0 || (k.n == 0 && !strict);
    } else {
      ok = staged(p, strict, 3, s, ps, facts, {}, out) ||
           by_squaring(p, strict, depth, s, ps, facts, out);
    }
    if (ok && !note.empty()) {
      out.text = note + (out.text.empty() ? "" : ": " + out.text);
    }
    return ok;
  }

  // t >= 0 with t = A + C sqrt(R): A >= 0 and A^2 - R C^2 >= 0 (so
  // A >= |C sqrt(R)|), or C sqrt(R) >= 0 and R C^2 - A^2 >= 0. Each part
  // may be squared again. Strict when the squared part is.
  bool by_squaring(const Poly& t0, bool strict, int depth, const Scope& s,
                   const PolyScope& ps, const std::vector<Col>& facts,
                   Cert& out) {
    if (depth <= 0 || over_budget) {
      return false;
    }
    Poly t = roots_reduced(t0);
    for (int v : poly_vars(t)) {
      Poly r, a, c;
      if (!root_side(v, 2, r) || !split_root(t, v, 2, r, a, c) ||
          poly_is_zero(c)) {
        continue;
      }
      Poly a2, csq, rc2, vc;
      if (!poly_mul(a, a, a2) || !poly_mul(c, c, csq) ||
          !poly_mul(r, csq, rc2) || !poly_mul(poly_var(v), c, vc)) {
        continue;
      }
      for (int way = 0; way < 2; way++) {
        Poly sq;
        const Poly& first = way == 0 ? a : vc;
        if (!(way == 0 ? poly_sub(a2, rc2, sq) : poly_sub(rc2, a2, sq))) {
          continue;
        }
        Cert c1, c2;
        if (!nonneg_part(first, false, depth - 1, s, ps, facts, c1) ||
            !nonneg_part(sq, strict, depth - 1, s, ps, facts, c2)) {
          continue;
        }
        out = Cert{};
        out.tactic = T_ROOTS;
        out.terms = c1.terms + c2.terms;
        out.from = c1.from;
        for (int x : c2.from) {
          if (std::find(out.from.begin(), out.from.end(), x) ==
              out.from.end()) {
            out.from.push_back(x);
          }
        }
        out.text = "squaring, " + pv.names[v] + "^2 = " + poly_text(r, pv);
        for (const Cert* part : {&c1, &c2}) {
          if (!part->text.empty()) {
            out.text += "; " + part->text;
          }
        }
        return true;
      }
    }
    return false;
  }

  // p = 0 where the facts hold: p >= 0 and -p >= 0.
  bool zero_poly(const Poly& p, const Scope& s, const PolyScope& ps,
                 const std::vector<Col>& facts, Cert& out) {
    if (poly_is_zero(p)) {
      return true;
    }
    Poly neg;
    Cert c1, c2;
    if (!poly_scale(p, Rat{-1, 1}, neg) ||
        !staged(p, false, 2, s, ps, facts, {}, c1) ||
        !staged(neg, false, 2, s, ps, facts, {}, c2)) {
      return false;
    }
    out.from = c1.from;
    out.from.insert(out.from.end(), c2.from.begin(), c2.from.end());
    return true;
  }

  // Every even root in t has a radicand the facts show nonnegative, without
  // the roots' own side facts: an equation such as sqrt(a) sqrt(b) =
  // sqrt(ab) needs a, b >= 0 from the problem, as in the evaluator.
  bool radicands_known(const Poly& t, const Scope& s, const PolyScope& ps0,
                       const std::vector<Col>& facts0) {
    for (int v : poly_vars(t)) {
      for (int k : {2, 4, 6}) {
        Poly r;
        if (!root_side(v, k, r)) {
          continue;
        }
        Rat c;
        Cert ignored;
        if (poly_constant(r, c)
                ? c.n < 0
                : !staged(r, false, 3, s, ps0, facts0, {}, ignored)) {
          return false;
        }
      }
    }
    return true;
  }

  // l = r with a root v, v^k = R, written l - r = A + C v: raised to the
  // k-th power. For k odd, C^k R = (-A)^k is enough (x -> x^k is one to
  // one); for k even C v and -A also need the same sign. Tried with the
  // variables as they are, then written as powers of their roots.
  bool root_equation(int b, const Form& f, Check& out) {
    if (vacuous(b)) {
      return false;
    }
    Scope s = scope(b);
    for (int pass = 0; pass < 2; pass++) {
      PolyScope ps;
      poly_scope(s, ps);
      if (pass == 1) {
        PolyScope rs;
        std::string note;
        if (!root_scope(s, f, ps, rs, note)) {
          return false;
        }
        ps = rs;
      }
      std::vector<Col> facts = fact_cols(s, ps);
      PolyScope ps0 = ps;
      std::vector<Col> facts0 = facts;
      add_sides(ps, facts, nullptr);
      Poly t;
      if (!form_poly(f, ps.sub, true, t) ||
          !radicands_known(t, s, ps0, facts0)) {
        continue;
      }
      if (pass == 1) {
        Cert z;
        if (zero_poly(t, s, ps, facts, z)) {
          out.tactic = T_ROOTS;
          out.from = z.from;
          return true;
        }
      }
      add_sides(ps, facts, &t);
      for (int v : poly_vars(t)) {
        for (int k = 2; k <= 6; k++) {
          Poly r, a, c;
          if (!root_side(v, k, r) || !split_root(t, v, k, r, a, c) ||
              poly_is_zero(c)) {
            continue;
          }
          Poly ck, rck, na, nak, diff;
          if (!poly_pow(c, k, ck) || !poly_mul(r, ck, rck) ||
              !poly_scale(a, Rat{-1, 1}, na) || !poly_pow(na, k, nak) ||
              !poly_sub(rck, nak, diff)) {
            continue;
          }
          Cert z;
          if (!zero_poly(diff, s, ps, facts, z)) {
            continue;
          }
          if (k % 2 == 0) {
            Poly vc, nvc;
            Cert s1, s2;
            bool same = poly_mul(poly_var(v), c, vc) &&
                        poly_scale(vc, Rat{-1, 1}, nvc) &&
                        ((nonneg_part(vc, false, 1, s, ps, facts, s1) &&
                          nonneg_part(na, false, 1, s, ps, facts, s2)) ||
                         (nonneg_part(nvc, false, 1, s, ps, facts, s1) &&
                          nonneg_part(a, false, 1, s, ps, facts, s2)));
            if (!same) {
              continue;
            }
            z.from.insert(z.from.end(), s1.from.begin(), s1.from.end());
            z.from.insert(z.from.end(), s2.from.begin(), s2.from.end());
          }
          out.tactic = T_ROOTS;
          out.from = z.from;
          std::sort(out.from.begin(), out.from.end());
          out.from.erase(std::unique(out.from.begin(), out.from.end()),
                         out.from.end());
          return true;
        }
      }
    }
    return false;
  }

  // The claim t >= 0 (from f) by squaring, then with the variables under
  // roots written as powers of their roots.
  bool roots_cert(const Form& f, bool strict, const Scope& s,
                  const PolyScope& ps, const std::vector<Col>& facts,
                  const Poly& t, Cert& out) {
    if (by_squaring(t, strict, 2, s, ps, facts, out)) {
      return true;
    }
    PolyScope rs;
    std::string note;
    if (over_budget || !root_scope(s, f, ps, rs, note)) {
      return false;
    }
    std::vector<Col> rfacts = fact_cols(s, rs);
    add_sides(rs, rfacts, nullptr);
    Poly rt;
    if (!claim_poly(f, s, rs, rfacts, rt)) {
      return false;
    }
    add_sides(rs, rfacts, &rt);
    Cert c;
    if (!nonneg_part(rt, strict, 2, s, rs, rfacts, c)) {
      return false;
    }
    out = c;
    out.tactic = T_ROOTS;
    out.text = note + (c.text.empty() ? "" : ": " + c.text);
    return true;
  }

  // ------------------------------------------------- monotone functions
  //
  // ln, log_b, exp, sqrt and roots keep (or, for log_b with b < 1,
  // reverse) the order of their arguments where they are defined
  // (docs/proof-engine.md, 4q).

  // e is f(arg) with f monotone: its direction (1 increasing, -1
  // decreasing), the argument, the least value the argument must exceed
  // (or reach) for f to be defined, and a key naming f.
  struct Mono1 {
    int dir = 0;
    const Expr* arg = nullptr;
    int domain = 0;  // 0 none, 1 arg >= 0, 2 arg > 0
    std::string key;
  };

  bool monotone_of(const Expr& e, Mono1& m) {
    const Node& x = e.n[e.root];
    if (x.k != N_CALL || x.kids.empty()) {
      return false;
    }
    m = Mono1();
    m.arg = own(expr_sub(e, x.kids.back()));
    if (x.text == "ln" && x.kids.size() == 1) {
      m.dir = 1;
      m.domain = 2;
      m.key = "ln";
    } else if (x.text == "exp" && x.kids.size() == 1) {
      m.dir = 1;
      m.key = "exp";
    } else if (x.text == "sqrt" && x.kids.size() == 1) {
      m.dir = 1;
      m.domain = 1;
      m.key = "sqrt";
    } else if ((x.text == "log" || x.text == "root") && x.kids.size() == 2) {
      Rat base;
      if (rat_eval(expr_sub(e, x.kids[0]), {}, base) != 1 || base.n <= 0) {
        return false;
      }
      m.key = x.text + "/" + rat_text(base);
      if (x.text == "log") {
        if (base.n == base.d) {
          return false;
        }
        m.dir = base.n > base.d ? 1 : -1;
        m.domain = 2;
      } else {
        if (base.d != 1) {
          return false;
        }
        m.dir = 1;
        m.domain = base.n % 2 == 0 ? 1 : 0;
      }
    } else {
      return false;
    }
    return true;
  }

  // The number whose image under f (as in `like`) is c, when it is a
  // rational: ln -> e^c only for c = 0, log_b -> b^c for integer c,
  // sqrt -> c^2 for c >= 0, exp -> only c = 1.
  const Expr* preimage(const Expr& like, Rat c) {
    const Node& x = like.n[like.root];
    if (x.text == "ln") {
      return c.n == 0 ? num_expr(1) : nullptr;
    }
    if (x.text == "exp") {
      return c.n == c.d ? num_expr(0) : nullptr;
    }
    if (x.text == "sqrt") {
      if (c.n < 0) {
        return nullptr;
      }
      Rat sq;
      if (!rat_mul(c, c, sq)) {
        return nullptr;
      }
      Expr out;
      ExprErr pe;
      return expr_parse(rat_text(sq), out, pe) ? own(out) : nullptr;
    }
    if (x.text == "log" && c.d == 1 && c.n >= -6 && c.n <= 30) {
      Expr p = join(expr_sub(like, x.kids[0]), *num_expr(c.n), N_POW);
      return own(p);
    }
    return nullptr;
  }

  // f(A) op f(B), or f(A) op c: the claim A op' B on the arguments (op'
  // = op, or reversed for a decreasing f), and what must hold for f to be
  // defined there.
  bool unwrap_order(const Fact& f, Fact& out, std::vector<Fact>& domain) {
    if (f.kind != F_ORD || f.forms.size() != 1) {
      return false;
    }
    const Form& fm = f.forms[0];
    Mono1 a, c;
    bool ma = monotone_of(*fm.l, a), mc = monotone_of(*fm.r, c);
    const Expr* la = nullptr;
    const Expr* rc = nullptr;
    int dir = 0;
    Mono1 any;
    if (ma && mc) {
      if (a.key != c.key) {
        return false;
      }
      la = a.arg;
      rc = c.arg;
      dir = a.dir;
      any = a;
    } else if (ma || mc) {
      Rat k;
      const Expr* other = ma ? fm.r : fm.l;
      if (rat_eval(*other, {}, k) != 1) {
        return false;
      }
      const Expr* pre = preimage(ma ? *fm.l : *fm.r, k);
      if (!pre) {
        return false;
      }
      any = ma ? a : c;
      la = ma ? a.arg : pre;
      rc = ma ? pre : c.arg;
      dir = any.dir;
    } else {
      return false;
    }
    out = f;
    out.forms = {Form{la, rc}};
    if (dir < 0) {
      out.op = f.op == R_LT   ? R_GT
               : f.op == R_LE ? R_GE
               : f.op == R_GT ? R_LT
                              : R_LE;
    }
    domain.clear();
    if (any.domain > 0) {
      for (const Expr* e : {la, rc}) {
        Fact d;
        d.kind = F_ORD;
        d.op = any.domain == 2 ? R_GT : R_GE;
        d.forms = {Form{e, zero}};
        d.line = f.line;
        domain.push_back(d);
      }
    }
    return true;
  }

  int monotone_depth = 0;

  // The claim from its arguments: f(A) <= f(B) from A <= B and the
  // domain conditions.
  bool monotone_cert(int b, const Fact& claim, int line, Cert& out) {
    Fact inner;
    std::vector<Fact> domain;
    if (monotone_depth > 2 || !unwrap_order(claim, inner, domain)) {
      return false;
    }
    monotone_depth++;
    Cert c = prove_order(b, inner, line);
    bool ok = c.tactic != T_NONE;
    std::vector<int> from = c.from;
    for (auto& d : domain) {
      if (!ok) {
        break;
      }
      Rat k;
      if (rat_eval(*d.forms[0].l, {}, k) == 1) {
        ok = d.op == R_GT ? k.n > 0 : k.n >= 0;
        continue;
      }
      Cert dc = prove_order(b, d, line);
      ok = dc.tactic != T_NONE;
      from.insert(from.end(), dc.from.begin(), dc.from.end());
    }
    monotone_depth--;
    if (!ok) {
      return false;
    }
    out = c;
    out.from = from;
    out.text = "the function is monotone: " + infix(*inner.forms[0].l) + " " +
               rel_op_text(inner.op) + " " + infix(*inner.forms[0].r) +
               (c.text.empty() ? "" : "; " + c.text);
    return true;
  }

  // A comparison of numbers alone that exact arithmetic cannot settle
  // (ln 2 < 1, e^2 > 7, pi > 3): 1 true, 0 false, -1 too close to tell.
  int numeric_order(const Fact& claim) {
    if (!closed_fact(claim)) {
      return -1;
    }
    Rat a, c;
    if (rat_eval(*claim.forms[0].l, {}, a) == 1 &&
        rat_eval(*claim.forms[0].r, {}, c) == 1) {
      return -1;  // exact: the certificates decide it
    }
    return closed_truth(claim);
  }

  // t >= 0 from t·g >= 0 when a fact says g > 0: dividing by g. So with
  // x + 1 > 0, x - 1 >= 0 follows from x^2 - 1 >= 0 (docs 4c).
  bool positive_factor(bool strict, const Scope& s, const PolyScope& ps,
                       const std::vector<Col>& facts, const Poly& t,
                       Cert& out) {
    int deg = poly_degree(t), tried = 0;
    for (auto& f : facts) {
      if (over_budget || tried >= 6) {
        return false;
      }
      if (!f.strict || f.kind != C_FACT || poly_degree(f.p) < 1 ||
          deg + poly_degree(f.p) > 6) {
        continue;
      }
      tried++;
      Poly tg;
      Cert c;
      if (!poly_mul(t, f.p, tg) ||
          !staged(tg, strict, 3, s, ps, facts, {}, c)) {
        continue;
      }
      out = c;
      out.text = "multiplying by " + f.label + " > 0: " + c.text;
      for (int x : f.lines) {
        if (std::find(out.from.begin(), out.from.end(), x) == out.from.end()) {
          out.from.push_back(x);
        }
      }
      return true;
    }
    return false;
  }

  // "A or B" with inequalities: one alternative follows once the others
  // are assumed false (x^2 >= 1 gives x <= -1 or x >= 1). Each is tried as
  // the one to prove.
  bool disjunction_claim(int b, const ProofClaim& cl, Step& st) {
    std::vector<Fact> alts;
    for (auto& ch : cl.stmt.any) {
      if (ch.terms.size() != 2 || ch.ops.size() != 1) {
        return false;
      }
      int op = ch.ops[0];
      Fact a;
      a.forms = {Form{&ch.terms[0], &ch.terms[1]}};
      a.line = cl.line;
      if (op == R_EQ) {
        a.kind = F_EQ;
      } else if (op == R_LT || op == R_LE || op == R_GT || op == R_GE) {
        a.kind = F_ORD;
        a.op = op;
      } else {
        return false;
      }
      alts.push_back(a);
    }
    for (size_t k = 0; k < alts.size(); k++) {
      if (over_budget) {
        break;
      }
      // The others, negated: not (a < b) is a >= b; not (a = b) is a != b.
      BranchState& bs = state(b);
      size_t before = bs.facts.size();
      for (size_t j = 0; j < alts.size(); j++) {
        if (j == k) {
          continue;
        }
        Fact n = alts[j];
        if (n.kind == F_EQ) {
          n.kind = F_NE;
        } else {
          n.op = n.op == R_LT   ? R_GE
                 : n.op == R_LE ? R_GT
                 : n.op == R_GT ? R_LE
                                : R_LT;
        }
        n.line = 0;
        bs.facts.push_back(n);
      }
      bool ok;
      Cert c;
      if (alts[k].kind == F_ORD) {
        c = prove_order(b, alts[k], cl.line);
        ok = c.tactic != T_NONE;
      } else {
        ok = prove_fact(b, alts[k], cl.line);
      }
      state(b).facts.resize(before);
      if (ok) {
        st.status = ST_OK;
        st.tactic = c.tactic != T_NONE ? c.tactic : T_CASES;
        st.from = c.from;
        st.cert = c.text;
        const Form& w = alts[k].forms[0];
        st.reason = "the other alternatives assumed false, " + infix(*w.l) +
                    " " +
                    (alts[k].kind == F_ORD ? rel_op_text(alts[k].op) : "=") +
                    " " + infix(*w.r) + " follows";
        return true;
      }
    }
    return false;
  }

  Cert prove_order(int b, const Fact& claim, int line) {
    Cert out;
    if (vacuous(b)) {
      out.tactic = T_CONTRADICTION;
      return out;
    }
    // Numbers alone: ln 2 < 1, pi > 3.
    if (numeric_order(claim) == 1) {
      out.tactic = T_NUMERIC;
      out.text = "numerically";
      return out;
    }
    Form f;
    bool strict = false;
    oriented(claim, f, strict);
    Scope s = scope(b);
    PolyScope ps;
    poly_scope(s, ps);
    std::vector<Col> facts = fact_cols(s, ps);
    add_sides(ps, facts, nullptr);
    Poly t;
    if (!claim_poly(f, s, ps, facts, t)) {
      if (fact_combination(s, f, strict, out)) {
        return out;
      }
      out.why = "this inequality is too large to check automatically";
      return out;
    }
    add_sides(ps, facts, &t);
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
    if (fact_combination(s, f, strict, out)) {
      return out;
    }
    if (roots_cert(f, strict, s, ps, facts, t, out)) {
      return out;
    }
    if (positive_factor(strict, s, ps, facts, t, out)) {
      return out;
    }
    if (difference_substitution(strict, facts, t, out)) {
      return out;
    }
    if (monotone_cert(b, claim, line, out)) {
      return out;
    }
    // By cases: every case of an exhaustive split under b proves it.
    for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.parent != b || gr.kind != G_CASES || gr.branches.empty() ||
          g.branches[gr.branches[0]].line >= line) {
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

  // Difference substitution (docs/proof-engine.md, 4c): for every order
  // x1 >= x2 >= ... >= xn >= 0 of the variables, written as sums of
  // nonnegative gaps (xn = t, x(n-1) = t + u, ...), the claim's polynomial
  // has no negative coefficient. Schur's inequality and most symmetric
  // inequalities in nonnegative variables check this way.
  bool difference_substitution(bool strict, const std::vector<Col>& facts,
                               const Poly& t, Cert& out) {
    std::vector<int> vs = poly_vars(t);
    if (vs.empty() || vs.size() > 4 || poly_degree(t) > 8) {
      return false;
    }
    // The variables the facts make >= 0 (true: > 0).
    std::map<int, bool> sign;
    for (auto& c : facts) {
      if (c.kind != C_FACT || c.p.t.size() != 1) {
        continue;
      }
      const auto& mt = *c.p.t.begin();
      if (mt.first.size() == 1 && mt.first[0].second == 1 && mt.second.n > 0) {
        int v = mt.first[0].first;
        sign[v] = sign[v] || c.strict;
      }
    }
    bool all_strict = true;
    for (int v : vs) {
      if (!sign.count(v)) {
        return false;
      }
      all_strict = all_strict && sign[v];
    }
    size_t n = vs.size();
    std::vector<int> gaps;
    for (size_t i = 0; i < n; i++) {
      gaps.push_back(pv.id("gap#" + std::to_string(i)));
    }
    std::vector<int> perm = vs;
    std::sort(perm.begin(), perm.end());
    do {
      // perm[0] is the largest, perm[n - 1] the smallest.
      std::map<int, Poly> sub;
      Poly acc = poly_var(gaps[n - 1]);
      for (size_t i = n; i-- > 0;) {
        if (i + 1 < n && !poly_add(acc, poly_var(gaps[i]), acc)) {
          return false;
        }
        sub[perm[i]] = acc;
      }
      Poly q;
      if (!poly_subst(t, sub, q)) {
        return false;
      }
      // Strict: the smallest variable is > 0 and a pure power of it has a
      // positive coefficient (or the constant is positive).
      bool pure = false;
      for (auto& m : q.t) {
        if (m.second.n < 0) {
          return false;
        }
        pure = pure || m.first.empty() ||
               (m.first.size() == 1 && m.first[0].first == gaps[n - 1]);
      }
      if (strict && !(all_strict && pure)) {
        return false;
      }
    } while (std::next_permutation(perm.begin(), perm.end()));
    out.tactic = T_CASES;
    out.text =
        "every order of the variables gives nonnegative coefficients "
        "(difference substitution)";
    return true;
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
    add_sides(ps, facts, nullptr);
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
      // Angles only inside sin, cos, ... may take half-angle points.
      bool found = with_half_angles(b, {f}, [&]() {
        return search(
            b,
            [&](const RatVals& vals) {
              Rat a, c;
              if (rat_eval(*f.l, vals, a) != 1 ||
                  rat_eval(*f.r, vals, c) != 1) {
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
      });
      if (found) {
        st.witness = vals_json(v);
        half_now.clear();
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
  // Bounds every real number satisfies, for the inequalities of a claim:
  // -1 <= sin A, cos A <= 1, sin^2 A + cos^2 A = 1, exp A > 0
  // (docs/proof-engine.md, 4i and 4j). Added once each, at the root, as
  // known facts (line 0: they state nothing the proof wrote).
  std::set<std::string> bounded;

  void add_bound(const Expr& lhs, int op, const Expr* rhs) {
    Fact f;
    f.kind = op == R_EQ ? F_EQ : F_ORD;
    f.op = op;
    f.forms = {Form{own(lhs), rhs}};
    f.line = 0;
    f.always = true;
    add_fact(0, f);
  }

  void elementary_bounds(const ProofClaim& cl) {
    std::vector<const Expr*> es;
    exprs_of(cl.stmt, es);
    std::map<std::string, std::pair<int, int>> pairs;  // arg -> sin, cos
    std::vector<Expr> calls;
    for (auto* e : es) {
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        if (x.k != N_CALL || x.kids.size() != 1 ||
            (x.text != "sin" && x.text != "cos" && x.text != "exp" &&
             x.text != "floor" && x.text != "ceil")) {
          continue;
        }
        std::string key = canon_rec(*e, (int)id);
        if (!bounded.insert(key).second) {
          continue;
        }
        Expr call = expr_sub(*e, (int)id);
        if (x.text == "exp") {
          add_bound(call, R_GT, zero);
          continue;
        }
        if (x.text == "floor" || x.text == "ceil") {
          // floor(E) <= E < floor(E) + 1 and ceil(E) - 1 < E <= ceil(E).
          bool fl = x.text == "floor";
          Expr arg = expr_sub(*e, x.kids[0]);
          Expr shifted = join(call, *num_expr(fl ? 1 : -1), N_ADD);
          add_bound(call, fl ? R_LE : R_GE, own(arg));
          add_bound(arg, fl ? R_LT : R_GT, own(shifted));
          continue;
        }
        add_bound(call, R_LE, num_expr(1));
        add_bound(call, R_GE, num_expr(-1));
        std::string arg = canon_rec(*e, x.kids[0]);
        auto& pr = pairs[arg];
        calls.push_back(call);
        (x.text == "sin" ? pr.first : pr.second) = (int)calls.size();
      }
    }
    for (auto& kv : pairs) {
      if (kv.second.first == 0 || kv.second.second == 0) {
        continue;
      }
      const Expr& s = calls[kv.second.first - 1];
      const Expr& c = calls[kv.second.second - 1];
      Expr s2 = join(s, *num_expr(2), N_POW), c2 = join(c, *num_expr(2), N_POW);
      add_bound(join(s2, c2, N_ADD), R_EQ, num_expr(1));
    }
  }

  // The value of floor(E) and ceil(E) when E, as the branch knows it, is an
  // integer polynomial plus a constant c: floor(k + 1/2) = k, and with
  // n = 2k, floor((n + 1)/2) = k (docs/proof-engine.md, 4m). Known facts
  // of branch b.
  void floor_values(int b, const ProofClaim& cl) {
    std::vector<const Expr*> es;
    exprs_of(cl.stmt, es);
    Scope s = scope(b);
    PolyScope ps;
    bool scoped = false;
    for (auto* e : es) {
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        if (x.k != N_CALL || x.kids.size() != 1 ||
            (x.text != "floor" && x.text != "ceil")) {
          continue;
        }
        if (!scoped) {
          poly_scope(s, ps);
          scoped = true;
        }
        RatFun rf;
        if (!ratfun_of(expr_sub(*e, x.kids[0]), pv, ps.sub, rf) ||
            !rf.den.empty()) {
          continue;
        }
        Rat c{0, 1};
        Poly rest = rf.num;
        auto it = rest.t.find(Mono{});
        if (it != rest.t.end()) {
          c = it->second;
          rest.t.erase(it);
        }
        bool plain = true;
        for (int v : poly_vars(rest)) {
          plain = plain && plain_name(pv.names[v]);
        }
        if (!plain || !poly_integral(rest) || !all_integer_vars(rest)) {
          continue;
        }
        int64_t q = c.n / c.d;
        if (c.n % c.d != 0) {
          q += x.text == "floor" ? (c.n < 0 ? -1 : 0) : (c.n > 0 ? 1 : 0);
        }
        Poly val;
        if (!poly_add(rest, poly_const(Rat{q, 1}), val)) {
          continue;
        }
        std::string text = poly_text(val, pv);
        Expr ve;
        ExprErr pe;
        if (!expr_parse(text.empty() ? "0" : text, ve, pe)) {
          continue;
        }
        Fact f;
        f.kind = F_EQ;
        f.forms = {Form{own(expr_sub(*e, (int)id)), own(ve)}};
        f.line = 0;
        add_fact(b, f);
      }
    }
  }

  void order_claim(int b, const ProofClaim& cl, Step& st) {
    elementary_bounds(cl);
    floor_values(b, cl);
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
      if (c.tactic == T_NONE && !over_budget && geo_claim(lf.forms)) {
        int t = geometry_check(b, {GeoRel{lf.forms[0].l, lf.forms[0].r, lf.op}},
                               false, st);
        if (t != 1) {
          st.link = multi ? order_text(lf) : "";
          st.status = t == 0 ? ST_WRONG : ST_REVIEW;
          st.reason = t == 0 ? kGeoFalse : kGeoUnknown;
          return;
        }
        c.tactic = T_NUMERIC;
        if (st.reason.empty()) {
          st.reason = kGeoTrue;
        }
      }
      if (c.tactic == T_NONE) {
        st.link = multi ? order_text(lf) : "";
        if (over_budget) {
          st.status = ST_REVIEW;
          st.reason = "the proof is too large to check automatically";
          return;
        }
        if (numeric_order(lf) == 0) {
          long double x = 0, y = 0;
          approx(*lf.forms[0].l, lf.forms[0].l->root, x);
          approx(*lf.forms[0].r, lf.forms[0].r->root, y);
          char buf[64];
          snprintf(buf, sizeof buf, "%.6Lg", x);
          st.lhs = buf;
          snprintf(buf, sizeof buf, "%.6Lg", y);
          st.rhs = buf;
          st.status = ST_WRONG;
          st.reason =
              "false: the two sides are about " + st.lhs + " and " + st.rhs;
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
      if (limit > 0 && c.terms > limit && cl.cite.empty() &&
          !fact_is_goal(lf) && !claim_is_goal(cl)) {
        // True, but too big to leave unexplained: a rule takes a point.
        st.rule = "unexplained_inequality";
        st.reason = "a large inequality step (" + std::to_string(c.terms) +
                    " products or squares) with no reason given; name the "
                    "inequality (\"By AM-GM\") or add an intermediate step";
        add_fact(b, lf);
        st.proven_ord.push_back(lf);
        continue;
      }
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

  // ------------------------------------------------------ small builders

  const Expr* var_expr(const std::string& v) {
    Expr e;
    e.n.push_back(Node{N_VAR, v, {}});
    e.root = 0;
    return own(e);
  }

  const Expr* num_expr(int64_t v) {
    Expr e;
    e.n.push_back(Node{N_NUM, std::to_string(v < 0 ? -v : v), {}});
    e.root = 0;
    if (v < 0) {
      e.n.push_back(Node{N_NEG, "", {0}});
      e.root = 1;
    }
    return own(e);
  }

  // (sum of c * e, plus k) / d.
  const Expr* lin_comb(const std::vector<std::pair<int64_t, const Expr*>>& ts,
                       int64_t k, int64_t d) {
    Expr out;
    std::vector<int> parts;
    auto num = [&](int64_t v) {
      out.n.push_back(Node{N_NUM, std::to_string(v < 0 ? -v : v), {}});
      int x = (int)out.n.size() - 1;
      if (v < 0) {
        out.n.push_back(Node{N_NEG, "", {x}});
        x = (int)out.n.size() - 1;
      }
      return x;
    };
    for (auto& t : ts) {
      int x = (int)out.n.size();
      Expr c = expr_sub(*t.second, t.second->root);
      for (auto& nd : c.n) {
        for (auto& kid : nd.kids) {
          kid += x;
        }
        out.n.push_back(nd);
      }
      int r = c.root + x;
      if (t.first != 1) {
        out.n.push_back(Node{N_MUL, "", {num(t.first), r}});
        r = (int)out.n.size() - 1;
      }
      parts.push_back(r);
    }
    if (k != 0 || parts.empty()) {
      parts.push_back(num(k));
    }
    int r = parts[0];
    if (parts.size() > 1) {
      out.n.push_back(Node{N_ADD, "", parts});
      r = (int)out.n.size() - 1;
    }
    if (d != 1) {
      out.n.push_back(Node{N_DIV, "", {r, num(d)}});
      r = (int)out.n.size() - 1;
    }
    out.root = r;
    return simplified(own(out));
  }

  // e collected into a polynomial when it is one over single-letter
  // variables: (k + 1 - 1) / 1 reads k.
  const Expr* simplified(const Expr* e) {
    std::set<std::string> vs;
    vars_rec(*e, e->root, vs);
    for (auto& v : vs) {
      if (v.size() != 1) {
        return e;
      }
    }
    PolyVars names;
    RatFun rf;
    if (!ratfun_of(*e, names, {}, rf) || !rf.den.empty()) {
      return e;
    }
    std::string text = poly_text(rf.num, names);
    if (text.empty()) {
      text = "0";
    }
    Expr out;
    ExprErr pe;
    if (!expr_parse(text, out, pe)) {
      return e;
    }
    return own(out);
  }

  Fact subst_fact(const Fact& f, const std::map<std::string, const Expr*>& sub,
                  int line) {
    Fact out = f;
    out.line = line;
    for (auto& fm : out.forms) {
      fm.l = own(expr_subst(*fm.l, sub));
      fm.r = own(expr_subst(*fm.r, sub));
    }
    if (out.mod) {
      out.mod = own(expr_subst(*out.mod, sub));
    }
    return out;
  }

  std::string fact_text(const Fact& f) {
    const Form& x = f.forms[0];
    switch (f.kind) {
      case F_EQ:
        return infix(*x.l) + " = " + infix(*x.r);
      case F_NE:
        return infix(*x.l) + " != " + infix(*x.r);
      case F_ORD:
        return infix(*x.l) + " " + rel_op_text(f.op) + " " + infix(*x.r);
      case F_CONG:
      case F_NCONG:
        return infix(*x.l) + (f.kind == F_CONG ? " equiv " : " !equiv ") +
               infix(*x.r) + " (mod " + infix(*f.mod) + ")";
      case F_MEM:
      case F_NMEM:
        return infix(*x.l) + (f.kind == F_MEM ? " in " : " notin ") + f.set;
      case F_OR: {
        std::string s;
        for (size_t i = 0; i < f.forms.size(); i++) {
          s += (i ? " or " : "") + infix(*f.forms[i].l) + " = " +
               infix(*f.forms[i].r);
        }
        return s;
      }
    }
    return "";
  }

  // The step records what it established, for milestones and the goal.
  void record(Step& st, const Fact& f) {
    switch (f.kind) {
      case F_EQ:
        st.proven.push_back(f.forms[0]);
        break;
      case F_CONG:
        st.proven_cong.push_back(f);
        break;
      case F_ORD:
        st.proven_ord.push_back(f);
        break;
      default:
        st.proven_other.push_back(f);
    }
  }

  // Proves one fact in branch b with whatever tactic fits; no step limits.
  bool prove_fact(int b, const Fact& f, int line = INT_MAX) {
    switch (f.kind) {
      case F_EQ:
      case F_OR: {
        Check c = verify(b, f.forms, line);
        return c.tactic != T_NONE && c.tactic != T_DIVIDE;
      }
      case F_CONG:
      case F_NCONG: {
        int64_t m;
        std::string why;
        return congruence(b, f.forms[0], f.mod, f.kind == F_NCONG, m, why) == 1;
      }
      case F_ORD:
        return prove_order(b, f, line).tactic != T_NONE;
      case F_NE: {
        int64_t m;
        std::string cert;
        return prove_ne(b, f.forms[0], line, m, cert) != T_NONE;
      }
      case F_MEM:
      case F_NMEM: {
        std::string why;
        return prove_mem(b, f, why) != T_NONE;
      }
    }
    return false;
  }

  // ------------------------------------------------ rationals, membership
  //
  // docs/proof-engine.md, section 4d. Integers and rationals are closed
  // under + - * (and / for QQ); the k-th root of a positive rational that is
  // not a perfect k-th power is irrational.

  // Canonical text of an expression a fact refers to; facts never change,
  // so it is built once.
  std::map<const Expr*, std::string> canon_memo;

  const std::string& canon_of(const Expr* e) {
    auto it = canon_memo.find(e);
    if (it != canon_memo.end()) {
      return it->second;
    }
    return canon_memo[e] = canon_rec(*e, e->root);
  }

  bool rational_expr(const Scope& s, const Expr& e, int id, bool integer,
                     int depth = 0) {
    if (depth > 40) {
      return false;
    }
    const Node& x = e.n[id];
    // The node's canonical text, built only if a fact may match it.
    std::string text;
    bool have_text = false;
    auto node_text = [&]() -> const std::string& {
      if (!have_text) {
        text = canon_rec(e, id);
        have_text = true;
      }
      return text;
    };
    for (auto* f : s.facts) {
      if (f->kind == F_MEM &&
          (f->set == "ZZ" || f->set == "NN" || f->set == "PP" ||
           (!integer && f->set == "QQ")) &&
          canon_of(f->forms[0].l) == node_text()) {
        return true;
      }
      if (f->kind == F_EQ && x.k != N_NUM && x.k != N_VAR) {
        // sqrt(2) = p/q: sqrt(2) is as rational as p/q.
        for (int side = 0; side < 2; side++) {
          const Expr* a = side == 0 ? f->forms[0].l : f->forms[0].r;
          const Expr* o = side == 0 ? f->forms[0].r : f->forms[0].l;
          if (canon_of(a) == node_text() &&
              rational_expr(s, *o, o->root, integer, depth + 1)) {
            return true;
          }
        }
      }
    }
    switch (x.k) {
      case N_NUM:
        return !integer || x.text.find('.') == std::string::npos;
      case N_VAR: {
        if (ints.count(x.text) || (!integer && rats.count(x.text))) {
          return true;
        }
        for (auto& p : in.params) {
          if (p.name == x.text) {
            return true;  // parameters are integers
          }
        }
        for (auto* bd : s.binds) {
          if (bd->var == x.text) {
            return rational_expr(s, *bd->def, bd->def->root, integer,
                                 depth + 1);
          }
        }
        return false;
      }
      case N_ADD:
      case N_SUB:
      case N_MUL:
      case N_NEG:
      case N_DIV:
        if (x.k == N_DIV && integer) {
          return false;
        }
        for (int k : x.kids) {
          if (!rational_expr(s, e, k, integer, depth + 1)) {
            return false;
          }
        }
        return true;
      case N_POW: {
        Rat k;
        if (literal_int(e, x.kids[1]) && rat_eval(e, x.kids[1], {}, k) == 1) {
          return (!integer || k.n >= 0) &&
                 rational_expr(s, e, x.kids[0], integer, depth + 1);
        }
        return !integer && rational_expr(s, e, x.kids[0], false, depth + 1) &&
               rational_expr(s, e, x.kids[1], true, depth + 1);
      }
      case N_CALL: {
        if (x.text == "floor" || x.text == "ceil") {
          return true;
        }
        if (x.text == "abs" || x.text == "gcd" || x.text == "lcm") {
          for (int k : x.kids) {
            if (!rational_expr(s, e, k, x.text != "abs" || integer,
                               depth + 1)) {
              return false;
            }
          }
          return true;
        }
        std::set<std::string> fv;
        vars_rec(e, id, fv);
        Rat v;
        return fv.empty() && rat_eval(e, id, {}, v) == 1 &&
               (!integer || v.d == 1);
      }
      default: {
        // A sum or product of rationals over integer bounds.
        if (expr_has(e, x.kids[2], N_CALL)) {
          return false;
        }
        std::set<std::string> fv;
        vars_rec(e, id, fv);
        for (auto& v : fv) {
          if (!ints.count(v) && (integer || !rats.count(v))) {
            return false;
          }
        }
        return !integer || !expr_has(e, x.kids[2], N_DIV);
      }
    }
  }

  // sqrt(c), root(k, c), c^(p/q) with c a rational constant that is not a
  // perfect power: irrational.
  bool known_irrational(const Expr& e, int id) {
    std::set<std::string> fv;
    vars_rec(e, id, fv);
    if (!fv.empty()) {
      return false;
    }
    const Node& x = e.n[id];
    int rad = -1;
    if (x.k == N_CALL && (x.text == "sqrt" || x.text == "root")) {
      rad = x.kids.back();
    } else if (x.k == N_POW && e.n[x.kids[1]].k == N_DIV) {
      rad = x.kids[0];
    } else {
      return false;
    }
    Rat r, v;
    return rat_eval(e, rad, {}, r) == 1 && r.n != 0 &&
           rat_eval(e, id, {}, v) == -1;
  }

  bool is_goal_fact(const Fact& f) {
    return goal_is_fact && same_fact(f, goal_fact);
  }

  int prove_mem(int b, const Fact& f, std::string& why) {
    if (vacuous(b)) {
      return T_CONTRADICTION;
    }
    Scope s = scope(b);
    const Expr& e = *f.forms[0].l;
    for (auto* k : s.facts) {
      if (k->kind == f.kind && k->set == f.set &&
          same_value(s, k->forms[0].l, &e)) {
        return T_FACT;
      }
    }
    if (f.set == "PP") {
      // A declared prime, or a number tested by trial division.
      const Node& x = e.n[e.root];
      bool known = x.k == N_VAR && prime_vars.count(x.text);
      Rat v;
      bool number = rat_eval(e, {}, v) == 1 && v.d == 1;
      bool prime = number && v.n >= 2;
      for (int64_t d = 2; prime && d <= v.n / d; d++) {
        prime = v.n % d != 0;
      }
      if (f.kind == F_MEM ? (known || prime) : (number && !prime)) {
        return T_KNOWN;
      }
      why = f.kind == F_MEM ? "could not show that this is a prime"
                            : "could not show that this is not a prime";
      return T_NONE;
    }
    if (f.kind == F_MEM) {
      if ((f.set == "QQ" && rational_expr(s, e, e.root, false)) ||
          (f.set == "ZZ" && rational_expr(s, e, e.root, true))) {
        return T_CLOSURE;
      }
      if (f.set == "NN" && rational_expr(s, e, e.root, true)) {
        Fact o;
        o.kind = F_ORD;
        o.op = R_GE;
        o.forms = {Form{&e, zero}};
        if (prove_order(b, o, INT_MAX).tactic != T_NONE) {
          return T_CLOSURE;
        }
      }
      why = "could not show that " + infix(e) + " is in " + f.set;
      return T_NONE;
    }
    if (f.set == "QQ" && known_irrational(e, e.root)) {
      if (is_goal_fact(f)) {
        why =
            "this is what the problem asks you to prove; it is not taken as "
            "known";
        return T_NONE;
      }
      return T_KNOWN;
    }
    why = "could not show that " + infix(e) + " is not in " + f.set;
    return T_NONE;
  }

  // x is irrational in scope s: a known fact, or a root that is.
  bool irrational(const Scope& s, const Expr* x) {
    for (auto* f : s.facts) {
      if (f->kind == F_NMEM && f->set == "QQ" &&
          same_value(s, f->forms[0].l, x)) {
        return true;
      }
    }
    Fact f;
    f.kind = F_NMEM;
    f.set = "QQ";
    f.forms = {Form{x, zero}};
    return known_irrational(*x, x->root) && !is_goal_fact(f);
  }

  // l != r: a known fact, a nonzero constant difference, an irrational
  // against a rational, a strict inequality, or different residues.
  int prove_ne(int b, const Form& f, int line, int64_t& mod,
               std::string& cert) {
    if (vacuous(b)) {
      return T_CONTRADICTION;
    }
    Scope s = scope(b);
    Term t{{f}, nullptr};
    for (auto* k : s.facts) {
      if (k->kind == F_NE && proportional2(s, t, Term{k->forms, nullptr})) {
        return T_FACT;
      }
    }
    if (nonzero_constant2(s, t)) {
      return T_IDENTITY;
    }
    for (int side = 0; side < 2; side++) {
      const Expr* x = side == 0 ? f.l : f.r;
      const Expr* y = side == 0 ? f.r : f.l;
      if (irrational(s, x) && rational_expr(s, *y, y->root, false)) {
        return T_KNOWN;
      }
    }
    if (over_budget) {
      return T_NONE;
    }
    for (int op : {R_GT, R_LT}) {
      Fact o;
      o.kind = F_ORD;
      o.op = op;
      o.forms = {f};
      Cert c = prove_order(b, o, line);
      if (c.tactic != T_NONE && c.tactic != T_CASES) {
        cert = c.text;
        return c.tactic;
      }
    }
    std::set<std::int64_t> mods = {2, 3, 4, 5, 7, 8, 9};
    for (auto* k : s.facts) {
      if (k->kind == F_CONG || k->kind == F_NCONG) {
        int64_t m = const_int(k->mod);
        if (m > 1 && m <= 1000) {
          mods.insert(m);
        }
      }
    }
    std::set<std::string> fv;
    vars_of(f, fv);
    bool integer = !fv.empty();
    for (auto& v : fv) {
      integer = integer && (ints.count(v) > 0 || params.count(v) > 0);
    }
    if (integer) {
      for (int64_t m : mods) {
        int64_t got = 0;
        std::string why;
        if (congruence(b, f, num_expr(m), true, got, why) == 1) {
          mod = m;
          return T_RESIDUES;
        }
        if (over_budget) {
          break;
        }
      }
    }
    return T_NONE;
  }

  // ------------------------------------------------- rational numbers p/q

  struct Intro {
    bool on = false;
    int line = 0;
    int claim = -1;
    std::string a, b;  // numerator and denominator, new integers
    const Expr* e = nullptr;
    // "where $a, b in ZZ$ and $gcd(a, b) = 1$" on the next line: the claim
    // that may continue the choices, and the line it is on.
    int next = -1;
    int cont = 0;
    bool coprime = false;  // gcd(a, b) = 1 already added
  };

  Intro intro;

  // "sqrt(2) = p/q" with p, q new, on the line starting at claim `first`:
  // a rational number is a fraction of integers, which may be taken in
  // lowest terms with a positive denominator.
  void prepare_line(size_t first) {
    Intro old = intro;
    intro = Intro();
    int line = g.claims[first].line;
    find_intro(first, line);
    if (!intro.on && old.on && old.next == (int)first) {
      intro = old;
      intro.cont = line;
    }
    minimal_line(first, line);
    least_divisor_line(first, line);
  }

  // ------------------------------------------- minimal counterexample
  //
  // docs/proof-engine.md, section 4za. "Suppose not, and let $n$ be the
  // smallest index with $a_n != 2^n - 1$": inside that block the goal
  // holds at every e < n that meets the problem's conditions on n (by
  // minimality), and n is no value at which the goal is shown to hold
  // (base values). Both are facts the block may use; its contradiction
  // then proves the goal, as for any assumption of the contrary.

  std::map<int, std::string> minimal_note;  // claim -> what minimality gave
  std::deque<Statement> kept_stmts;         // statements its facts point to

  // The minimal-counterexample block that holds branch b, or -1.
  int minimal_block(int b) {
    for (; b > 0; b = g.branches[b].parent) {
      if (g.branches[b].kind == B_CONTRA && !g.branches[b].minimal.empty()) {
        return b;
      }
    }
    return -1;
  }

  // The block assumes the goal fails at its variable n, an integer the goal
  // is about: then "smallest" means the goal holds below n.
  bool minimal_ready(int cb, std::string& n, Fact& goal) {
    n = g.branches[cb].minimal;
    if (!ints.count(n) || !goal_as_fact(goal)) {
      return false;
    }
    std::set<std::string> gv;
    for (auto& fm : goal.forms) {
      vars_of(fm, gv);
    }
    if (goal.mod) {
      vars_rec(*goal.mod, goal.mod->root, gv);
    }
    Fact neg;
    std::string why;
    return gv.count(n) > 0 && contra_negation(cb, neg, why) &&
           same_fact(neg, goal);
  }

  // p (the goal, with variable v) matches t at those nodes, v bound to one
  // subtree of t.
  bool unify(const Expr& p, int pi, const Expr& t, int ti, const std::string& v,
             std::string& bound, int& bound_id) {
    const Node& a = p.n[pi];
    if (a.k == N_VAR && a.text == v) {
      std::string c = canon_rec(t, ti);
      if (bound.empty()) {
        bound = c;
        bound_id = ti;
        return true;
      }
      return c == bound;
    }
    const Node& x = t.n[ti];
    if (a.k != x.k || a.text != x.text || a.kids.size() != x.kids.size()) {
      return false;
    }
    for (size_t k = 0; k < a.kids.size(); k++) {
      if (!unify(p, a.kids[k], t, x.kids[k], v, bound, bound_id)) {
        return false;
      }
    }
    return true;
  }

  // e is an integer constant (no variables).
  bool int_value(const Expr& e, int64_t& out) {
    Rat r;
    if (rat_eval(e, {}, r) != 1 || r.d != 1) {
      return false;
    }
    out = r.n;
    return true;
  }

  // The subtree at id contains the variable v.
  bool expr_has_var(const Expr& e, int id, const std::string& v) {
    const Node& x = e.n[id];
    if (x.k == N_VAR && x.text == v) {
      return true;
    }
    for (int k : x.kids) {
      if (expr_has_var(e, k, v)) {
        return true;
      }
    }
    return false;
  }

  // The statement at n := e, from a fact of the problem.
  Fact at_value(const Fact& f, const std::string& n, const Expr* e, int line) {
    return subst_fact(f, {{n, e}}, line);
  }

  void minimal_line(size_t first, int line) {
    int b = g.claims[first].branch;
    int cb = minimal_block(b);
    std::string n;
    Fact goal;
    if (cb < 0 || !minimal_ready(cb, n, goal)) {
      return;
    }
    // The problem's conditions on n (n >= 1, n in NN), to hold at e.
    std::vector<Fact> conds;
    // Facts point into their statements, which must outlive them.
    for (auto& h : in.spec.hypotheses) {
      kept_stmts.emplace_back();
      Statement& st = kept_stmts.back();
      std::string err;
      std::set<std::string> hv;
      if (parse_spec(h, "hypothesis", st, err)) {
        stmt_vars(st, hv);
      }
      if (hv.count(n)) {
        for (auto& f : facts_of(st, 0)) {
          conds.push_back(f);
        }
      }
    }
    auto order = [&](const std::string& src, Fact& out) {
      kept_stmts.emplace_back();
      Statement& st = kept_stmts.back();
      std::string err;
      if (!parse_spec(src, "condition", st, err)) {
        return false;
      }
      std::vector<Fact> fs = facts_of(st, line);
      if (fs.size() != 1) {
        return false;
      }
      out = fs[0];
      return true;
    };
    for (size_t i = first; i < g.claims.size() && g.claims[i].line == line;
         i++) {
      const Statement& sm = g.claims[i].stmt;
      std::string& note = minimal_note[(int)i];
      if (sm.kind != S_CHAIN) {
        continue;
      }
      // Base values: "so $n >= 2$" when the goal holds at 1.
      if (sm.any.size() == 1 && sm.any[0].terms.size() == 2 &&
          (sm.any[0].ops[0] == R_GE || sm.any[0].ops[0] == R_GT)) {
        const Expr& l = sm.any[0].terms[0];
        const Expr& r = sm.any[0].terms[1];
        int64_t c;
        if (l.n[l.root].k == N_VAR && l.n[l.root].text == n &&
            int_value(r, c)) {
          int64_t want = sm.any[0].ops[0] == R_GT ? c + 1 : c;
          int64_t lo = want;
          for (int64_t v = want - 1; v >= want - 8; v--) {
            Fact f;
            if (order(n + " >= " + std::to_string(v), f) && prove_fact(b, f)) {
              lo = v;
              break;
            }
          }
          bool all = lo < want;
          for (int64_t v = lo; all && v < want; v++) {
            all = prove_fact(0, at_value(goal, n, num_expr(v), 0));
          }
          Fact f;
          if (all && order(n + " >= " + std::to_string(want), f)) {
            add_fact(b, f);
            note = "the goal holds at " + n + " = " + std::to_string(lo) +
                   (want - lo > 1 ? " to " + std::to_string(want - 1) : "") +
                   ", and " + n + " is a counterexample";
          }
        }
      }
      // By minimality: values e of n at which the goal appears in the claim.
      std::vector<const Expr*> pats, cand;
      std::set<std::string> seen;
      for (auto& fm : goal.forms) {
        pats.push_back(fm.l);
        pats.push_back(fm.r);
      }
      if (goal.mod) {
        pats.push_back(goal.mod);
      }
      for (auto& ch : sm.any) {
        std::vector<const Expr*> ts;
        for (auto& t : ch.terms) {
          ts.push_back(&t);
        }
        if (ch.has_mod) {
          ts.push_back(&ch.modulus);
        }
        for (const Expr* t : ts) {
          for (const Expr* p : pats) {
            for (int pi = 0; pi < (int)p->n.size(); pi++) {
              if ((p->n[pi].k == N_VAR && p->n[pi].text == n) ||
                  !expr_has_var(*p, pi, n)) {
                continue;
              }
              for (int ti = 0; ti < (int)t->n.size() && cand.size() < 6; ti++) {
                std::string bound;
                int bid = -1;
                if (unify(*p, pi, *t, ti, n, bound, bid) && bound != n &&
                    seen.insert(bound).second) {
                  cand.push_back(own(expr_sub(*t, bid)));
                }
              }
            }
          }
        }
      }
      for (const Expr* e : cand) {
        Fact lt;
        if (!integral(b, *e, e->root) ||
            !order("(" + infix(*e) + ") < " + n, lt) || !prove_fact(b, lt)) {
          continue;
        }
        bool ok = true;
        for (auto& cf : conds) {
          ok = ok && prove_fact(b, at_value(cf, n, e, line));
        }
        if (!ok) {
          continue;
        }
        Fact inst = at_value(goal, n, e, line);
        add_fact(b, inst);
        note += std::string(note.empty() ? "" : "; ") + "by minimality " +
                fact_text(inst) + ", since " + infix(*e) + " < " + n;
      }
    }
  }

  void find_intro(size_t first, int line) {
    for (size_t i = first; i < g.claims.size() && g.claims[i].line == line;
         i++) {
      const ProofClaim& cl = g.claims[i];
      const Statement& sm = cl.stmt;
      if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
          sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_EQ) {
        continue;
      }
      for (int side = 0; side < 2; side++) {
        const Expr& fr = sm.any[0].terms[side];
        const Expr& e = sm.any[0].terms[1 - side];
        const Node& r = fr.n[fr.root];
        if (r.k != N_DIV) {
          continue;
        }
        const Node& na = fr.n[r.kids[0]];
        const Node& nb = fr.n[r.kids[1]];
        if (na.k != N_VAR || nb.k != N_VAR || na.text == nb.text ||
            allowed.count(na.text) || allowed.count(nb.text) ||
            params.count(na.text) || params.count(nb.text)) {
          continue;
        }
        std::set<std::string> ev;
        vars_rec(e, e.root, ev);
        bool known = true;
        for (auto& v : ev) {
          known = known && (allowed.count(v) > 0 || params.count(v) > 0);
        }
        if (!known) {
          continue;
        }
        Scope s = scope(cl.branch);
        bool rational =
            cl.role == PR_CASE || rational_expr(s, e, e.root, false);
        std::string et = canon_rec(e, e.root);
        for (size_t k = first; k < i; k++) {
          const Statement& m = g.claims[k].stmt;
          rational =
              rational || (m.kind == S_MEM && !m.negated && m.set == "QQ" &&
                           canon_rec(m.expr, m.expr.root) == et);
        }
        if (!rational) {
          continue;
        }
        intro.on = true;
        intro.line = line;
        intro.claim = (int)i;
        intro.a = na.text;
        intro.b = nb.text;
        intro.e = &e;
        return;
      }
    }
  }

  // A claim on the line of a rational form: the form itself, or what is
  // chosen about the new numbers (q > 0, gcd(p, q) = 1, p, q in ZZ).
  bool handle_intro(int ci, Step& st) {
    const ProofClaim& cl = g.claims[ci];
    int b = cl.branch;
    const Statement& sm = cl.stmt;
    std::set<std::string> vs(sm.vars.begin(), sm.vars.end());
    if (sm.kind == S_MEM || sm.kind == S_EXPR) {
      vars_rec(sm.expr, sm.expr.root, vs);
    }
    for (auto& c : sm.any) {
      for (auto& t : c.terms) {
        vars_rec(t, t.root, vs);
      }
    }
    if (!vs.count(intro.a) && !vs.count(intro.b)) {
      return false;
    }
    for (auto* v : {&intro.a, &intro.b}) {
      allowed.insert(*v);
      ints.insert(*v);
    }
    int ok_status = cl.role == PR_CASE ? ST_CASE : ST_OK;
    if (ci == intro.claim) {
      for (auto& f : facts_of(sm, cl.line)) {
        add_fact(b, f);
      }
      Fact nz;
      nz.kind = F_NE;
      nz.forms = {Form{var_expr(intro.b), zero}};
      nz.line = cl.line;
      add_fact(b, nz);
      // "... as an irreducible fraction:" just before the display.
      const ProofClaim* before = ci > 0 ? &g.claims[ci - 1] : nullptr;
      if (cl.coprime || (before && before->coprime && before->line < cl.line &&
                         before->line >= cl.line - 2)) {
        add_fact(b, coprime_fact(cl.line));
        intro.coprime = true;
      }
      if (cl.role == PR_CASE) {
        branch_conds_intro[b] = ci;
      }
      st.status = ok_status;
      st.tactic = T_RATIONAL;
      st.reason = "writes " + infix(*intro.e) + " as a fraction of integers " +
                  intro.a + "/" + intro.b;
      return true;
    }
    if (cl.coprime && !intro.coprime) {
      add_fact(b, coprime_fact(cl.line));
      intro.coprime = true;
    }
    if (sm.kind == S_DECL) {
      st.status = ST_NOTE;
      return true;
    }
    for (auto& v : vs) {
      if (v != intro.a && v != intro.b) {
        return false;
      }
    }
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2) {
      return false;
    }
    Fact f = facts_of(sm, cl.line)[0];
    bool ok = false;
    const Expr *ga = nullptr, *gb = nullptr;
    if (gcd_fact(f, &ga, &gb)) {
      std::string x = canon_rec(*ga, ga->root), y = canon_rec(*gb, gb->root);
      ok = (x == intro.a && y == intro.b) || (x == intro.b && y == intro.a);
    } else if (f.kind == F_ORD || f.kind == F_NE) {
      // q > 0, q >= 1, 0 < q, q != 0
      Form o = f.forms[0];
      bool strict = f.kind == F_NE;
      if (f.kind == F_ORD) {
        oriented(f, o, strict);
      }
      std::map<int, Poly> sub = param_sub();
      Poly p, q = poly_var(pv.id(intro.b)), q1;
      poly_sub(q, poly_const(Rat{1, 1}), q1);
      if (form_poly(o, sub, false, p)) {
        Poly neg;
        poly_scale(p, Rat{-1, 1}, neg);
        ok = (strict &&
              (poly_equal(p, q) || (f.kind == F_NE && poly_equal(neg, q)))) ||
             (!strict && poly_equal(p, q1));
      }
    }
    if (!ok) {
      return false;
    }
    add_fact(b, f);
    st.status = ok_status;
    st.tactic = T_RATIONAL;
    std::string fr = "the fraction " + intro.a + "/" + intro.b;
    if (ga) {
      st.reason = fr + " may be taken in lowest terms";
    } else if (f.kind == F_NE) {
      st.reason = "the denominator of " + fr.substr(4) + " is not zero";
    } else {
      st.reason = fr + " may be taken with a positive denominator";
    }
    return true;
  }

  std::map<int, int> branch_conds_intro;  // contradiction block -> its p/q

  Fact coprime_fact(int line) {
    Expr g2;
    ExprErr pe;
    expr_parse("gcd(" + intro.a + ", " + intro.b + ")", g2, pe);
    Fact f;
    f.kind = F_EQ;
    f.forms = {Form{own(g2), num_expr(1)}};
    f.line = line;
    return f;
  }

  // --------------------------------------------- universal hypotheses
  //
  // Functional equations and recurrences (docs/proof-engine.md, section 4f).
  // A hypothesis that holds for all x, y is used through its instances.

  bool is_func(const std::string& n) {
    return std::find(popts.funcs.begin(), popts.funcs.end(), n) !=
           popts.funcs.end();
  }

  using Calls = std::vector<std::pair<std::string, std::vector<const Expr*>>>;

  void calls_of(const Expr& e, int id, Calls& out) {
    const Node& x = e.n[id];
    if (x.k == N_CALL && is_func(x.text)) {
      std::vector<const Expr*> args;
      for (int k : x.kids) {
        args.push_back(own(expr_sub(e, k)));
      }
      out.push_back({x.text, args});
    }
    for (int k : x.kids) {
      calls_of(e, k, out);
    }
  }

  // The instance of u with "@x" replaced as in sub; variables left out
  // become the proof's own variables of the same name.
  Fact instance_of(const Univ& u, const std::map<std::string, const Expr*>& sub,
                   int line) {
    std::map<std::string, const Expr*> full = sub;
    for (auto& v : u.vars) {
      if (!full.count("@" + v)) {
        full["@" + v] = var_expr(v);
      }
    }
    return subst_fact(u.f, full, line);
  }

  bool guards_hold(int b, const Univ& u,
                   const std::map<std::string, const Expr*>& sub, int line) {
    for (auto& gd : u.guards) {
      Univ gu{gd, u.vars, {}};
      if (!prove_fact(b, instance_of(gu, sub, 0), line)) {
        return false;
      }
    }
    return true;
  }

  std::string sub_text(const Univ& u,
                       const std::map<std::string, const Expr*>& sub) {
    std::string s;
    for (auto& v : u.vars) {
      auto it = sub.find("@" + v);
      if (it != sub.end()) {
        s += (s.empty() ? "" : ", ") + v + " = " + infix(*it->second);
      }
    }
    return s;
  }

  // e = a*v + c in the single variable v, with integers a != 0 and c.
  bool linear_in(const Expr& e, const std::string& v, int64_t& a, int64_t& c) {
    std::set<std::string> vs;
    vars_rec(e, e.root, vs);
    if (vs.size() != 1 || !vs.count(v)) {
      return false;
    }
    Rat y0, y1, y2;
    if (rat_eval(e, {{v, Rat{0, 1}}}, y0) != 1 ||
        rat_eval(e, {{v, Rat{1, 1}}}, y1) != 1 ||
        rat_eval(e, {{v, Rat{2, 1}}}, y2) != 1 || y0.d != 1 || y1.d != 1 ||
        y2.d != 1) {
      return false;
    }
    a = y1.n - y0.n;
    c = y0.n;
    return a != 0 && y2.n - y1.n == a;
  }

  // e = ai*vi + ak*vk + c with ai, ak in {1, -1}.
  bool unit_pair(const Expr& e, const std::string& vi, const std::string& vk,
                 int64_t& ai, int64_t& ak, int64_t& c) {
    std::set<std::string> vs;
    vars_rec(e, e.root, vs);
    if (vs.size() != 2 || !vs.count(vi) || !vs.count(vk)) {
      return false;
    }
    Rat y00, y10, y01, y11;
    auto at = [&](int64_t a, int64_t b, Rat& out) {
      return rat_eval(e, {{vi, Rat{a, 1}}, {vk, Rat{b, 1}}}, out) == 1 &&
             out.d == 1;
    };
    if (!at(0, 0, y00) || !at(1, 0, y10) || !at(0, 1, y01) || !at(1, 1, y11)) {
      return false;
    }
    c = y00.n;
    ai = y10.n - c;
    ak = y01.n - c;
    return (ai == 1 || ai == -1) && (ak == 1 || ak == -1) &&
           y11.n == c + ai + ak;
  }

  // The claim is a combination of recent facts and one instance of a
  // universal hypothesis. Substitutions are guessed from the arguments of
  // the functions in the claim (f(2x) against f(x + y) suggests x = y = x).
  bool instance(int b, const Form& target, Check& out) {
    Calls tc;
    calls_of(*target.l, target.l->root, tc);
    calls_of(*target.r, target.r->root, tc);
    if (tc.empty()) {
      return false;
    }
    Scope s = scope(b);
    std::vector<const Fact*> recent;
    for (auto it = s.facts.rbegin(); it != s.facts.rend() && recent.size() < 8;
         ++it) {
      if ((*it)->kind == F_EQ) {
        recent.push_back(*it);
      }
    }
    std::reverse(recent.begin(), recent.end());
    std::set<std::string> tv;
    vars_of(target, tv);
    for (auto& u : univ) {
      Calls pc;
      for (auto& fm : u.f.forms) {
        calls_of(*fm.l, fm.l->root, pc);
        calls_of(*fm.r, fm.r->root, pc);
      }
      size_t nv = u.vars.size();
      std::vector<std::vector<const Expr*>> cand(nv);
      auto add = [&](size_t i, const Expr* e) {
        if (cand[i].size() >= 6) {
          return;
        }
        std::string t = canon_rec(*e, e->root);
        for (auto* c : cand[i]) {
          if (canon_rec(*c, c->root) == t) {
            return;
          }
        }
        cand[i].push_back(e);
      };
      for (int pass = 0; pass < 2; pass++) {
        for (auto& p : pc) {
          for (auto& t : tc) {
            if (p.first != t.first || p.second.size() != t.second.size()) {
              continue;
            }
            for (size_t j = 0; j < p.second.size(); j++) {
              for (size_t i = 0; i < nv; i++) {
                int64_t a, c;
                if (pass == 0 &&
                    linear_in(*p.second[j], "@" + u.vars[i], a, c)) {
                  add(i, lin_comb({{1, t.second[j]}}, -c, a));
                }
                for (size_t k = 0; pass == 1 && k < nv; k++) {
                  int64_t ai, ak;
                  if (k == i || cand[i].empty() ||
                      !unit_pair(*p.second[j], "@" + u.vars[i], "@" + u.vars[k],
                                 ai, ak, c)) {
                    continue;
                  }
                  std::vector<const Expr*> base = cand[i];
                  for (auto* ci : base) {
                    // ai*ci + ak*vk + c = arg
                    add(k, lin_comb({{ak, t.second[j]}, {-ai * ak, ci}},
                                    -c * ak, 1));
                  }
                }
              }
            }
          }
        }
      }
      for (size_t i = 0; i < nv; i++) {
        add(i, num_expr(0));
        for (auto& v : tv) {
          add(i, var_expr(v));
        }
      }
      std::vector<size_t> idx(nv, 0);
      for (int combos = 0; combos < 64; combos++) {
        std::map<std::string, const Expr*> sub;
        for (size_t i = 0; i < nv; i++) {
          sub["@" + u.vars[i]] = cand[i][idx[i]];
        }
        Fact inst = instance_of(u, sub, 0);
        Scope s2 = s;
        s2.facts = recent;
        s2.facts.push_back(&inst);
        std::vector<const Fact*> used;
        if (span(s2, p1, Term{{target}, nullptr}, used) > 0 &&
            span(s2, p2, Term{{target}, nullptr}, used) > 0 &&
            guards_hold(b, u, sub, INT_MAX)) {
          out.tactic = T_INSTANCE;
          out.instance = {inst};
          out.note = sub_text(u, sub);
          out.from.clear();
          for (auto* f : used) {
            if (f != &inst) {
              out.from.push_back(f->line);
            }
          }
          return true;
        }
        if (over_budget) {
          return false;
        }
        size_t i = 0;
        while (i < nv && idx[i] + 1 == cand[i].size()) {
          idx[i] = 0;
          i++;
        }
        if (i == nv) {
          break;
        }
        idx[i]++;
      }
    }
    return false;
  }

  // "Setting x = y = 0": substitutes into every hypothesis that holds for
  // all x, y. Returns true if the claim was such a substitution.
  bool substitution(int b, const ProofClaim& cl, Step& st) {
    if (forall_vars.empty() || cl.role != PR_ASSUME) {
      return false;
    }
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1) {
      return false;
    }
    const Chain& ch = sm.any[0];
    for (int op : ch.ops) {
      if (op != R_EQ) {
        return false;
      }
    }
    std::map<std::string, const Expr*> sub;
    for (size_t i = 0; i + 1 < ch.terms.size(); i++) {
      const Expr& t = ch.terms[i];
      if (t.n[t.root].k != N_VAR || !forall_vars.count(t.n[t.root].text)) {
        return false;
      }
      sub["@" + t.n[t.root].text] = &ch.terms.back();
    }
    std::string bad;
    std::set<std::string> vs;
    vars_rec(ch.terms.back(), ch.terms.back().root, vs);
    for (auto& v : vs) {
      if (!allowed.count(v) && !params.count(v)) {
        st.status = ST_PARSE;
        st.reason = "unknown variable '" + v + "'";
        return true;
      }
    }
    int added = 0;
    std::string text;
    for (auto& u : univ) {
      bool touches = false;
      for (auto& v : u.vars) {
        touches = touches || sub.count("@" + v) > 0;
      }
      if (!touches) {
        continue;
      }
      text = sub_text(u, sub);
      if (!guards_hold(b, u, sub, cl.line)) {
        continue;
      }
      add_fact(b, instance_of(u, sub, cl.line));
      added++;
    }
    if (added == 0) {
      st.status = ST_REVIEW;
      st.reason = text.empty() ? "nothing to substitute into"
                               : "the substitution " + text +
                                     " does not meet the conditions of the "
                                     "hypothesis";
      return true;
    }
    st.status = ST_NOTE;
    st.reason = "substitutes " + text + " into the hypothesis";
    return true;
  }

  // --------------------------------------------------- contradiction
  //
  // docs/proof-engine.md, section 4e. A block opened by "Suppose, for
  // contradiction, ..." proves the negation of its assumption once its
  // facts cannot hold together.

  // Groups closed so far.
  std::vector<char> group_done;

  bool inside(int b, int anc) {
    for (int x = b; x >= 0; x = g.branches[x].parent) {
      if (x == anc) {
        return true;
      }
    }
    return false;
  }

  bool in_group(int b, int gid) {
    for (int x : g.groups[gid].branches) {
      if (inside(b, x)) {
        return true;
      }
    }
    return false;
  }

  // The last line of a block: its closing line, or its last claim.
  int group_end(int gid) {
    const ProofGroup& gr = g.groups[gid];
    int last = gr.close_line;
    for (int x : gr.branches) {
      last = std::max(last, g.branches[x].line);
    }
    for (auto& c : g.claims) {
      if (in_group(c.branch, gid)) {
        last = std::max(last, c.line);
      }
    }
    return last;
  }

  // What a contradiction block proves: the negation of its assumption.
  bool contra_negation(int cb, Fact& out, std::string& why) {
    const std::vector<int>& conds = branch_conds[cb];
    if (conds.empty()) {
      if (goal_as_fact(out)) {
        return true;
      }
      why = "say what is assumed for contradiction";
      return false;
    }
    // "sqrt(2) = p/q with p, q coprime integers": sqrt(2) is irrational.
    auto it = branch_conds_intro.find(cb);
    if (it != branch_conds_intro.end()) {
      const Statement& sm = g.claims[it->second].stmt;
      for (int side = 0; side < 2; side++) {
        const Expr& fr = sm.any[0].terms[side];
        if (fr.n[fr.root].k == N_DIV) {
          out = Fact();
          out.kind = F_NMEM;
          out.set = "QQ";
          out.forms = {Form{&sm.any[0].terms[1 - side], zero}};
          return true;
        }
      }
    }
    // "Suppose p is odd, p = 2m + 1": an equation that only names the
    // assumed number with a new variable is a definition, not a second
    // assumption.
    std::set<std::string> before;
    for (int ci = 0; ci < conds[0]; ci++) {
      stmt_vars(g.claims[ci].stmt, before);
    }
    std::vector<Fact> all;
    for (int ci : conds) {
      std::set<std::string> vs;
      stmt_vars(g.claims[ci].stmt, vs);
      bool fresh = false;
      for (auto& v : vs) {
        fresh = fresh || (!before.count(v) && !params.count(v));
      }
      for (auto& f : facts_of(g.claims[ci].stmt, g.claims[ci].line)) {
        if (!(fresh && f.kind == F_EQ && !all.empty())) {
          all.push_back(f);
        }
      }
      before.insert(vs.begin(), vs.end());
    }
    // "Let $n$ be the smallest counterexample": only a name is chosen, and
    // what it fails is the goal.
    if (all.empty() && !g.branches[cb].minimal.empty() && goal_as_fact(out)) {
      return true;
    }
    if (all.size() == 1 && negate(all[0], out)) {
      return true;
    }
    why = all.empty()
              ? "say what is assumed for contradiction"
              : "the assumption has several parts; assume one statement for "
                "contradiction";
    return false;
  }

  // The step reported when a contradiction block ends.
  void finish_contra(int gid, Step& st) {
    const ProofGroup& gr = g.groups[gid];
    int cb = gr.branches[0];
    int end = group_end(gid);
    st.line = end;
    st.col = 1;
    st.role = PR_DERIVE;
    // "Suppose $n$ has no prime divisor ...": the block proves that n has
    // one (4zc), not the negation of a side condition such as n >= 2.
    if (no_prime_at.count(cb)) {
      const std::string& n = no_prime_at[cb];
      st.math = n + " has a prime divisor";
      check_contradiction(cb, nullptr);
      std::string at = std::to_string(g.branches[cb].line);
      if (state(cb).contradictory) {
        st.status = ST_OK;
        st.tactic = T_CONTRADICTION;
        st.from = {g.branches[cb].line};
        st.reason =
            "the assumption on line " + at + " leads to a contradiction";
        if (gr.parent == 0 && prime_goal_var() == n) {
          exists_contra_line = end;
        }
      } else {
        st.status = ST_REVIEW;
        st.reason =
            "the contradiction is not shown: the facts after the assumption "
            "on line " +
            at + " do not visibly conflict";
      }
      return;
    }
    Fact neg;
    std::string why;
    if (!contra_negation(cb, neg, why)) {
      st.math = "contradiction";
      st.status = ST_REVIEW;
      st.reason = why;
      return;
    }
    st.math = fact_text(neg);
    check_contradiction(cb, nullptr);
    std::string at = std::to_string(g.branches[cb].line);
    if (state(cb).contradictory) {
      st.status = ST_OK;
      st.tactic = T_CONTRADICTION;
      st.from = {g.branches[cb].line};
      st.reason = "the assumption on line " + at + " leads to a contradiction";
    } else {
      st.status = ST_REVIEW;
      st.reason =
          "the contradiction is not shown: the facts after the "
          "assumption on line " +
          at + " do not visibly conflict";
    }
    neg.line = end;
    // "If a were odd, a^2 would be odd": the lemma, proved for this modulus.
    if (st.status == ST_OK && neg.kind == F_CONG && neg.forms.size() == 1) {
      int64_t m = const_int(neg.mod);
      Poly p;
      if (m > 1 && form_poly(neg.forms[0], {}, true, p) && p.t.size() == 1 &&
          p.t.begin()->first.size() == 1) {
        euclid_known.insert(m);
      }
    }
    add_fact(gr.parent, neg);
    record(st, neg);
  }

  // ------------------------------------------------------- induction
  //
  // docs/proof-engine.md, section 4g. An induction proves its statement
  // P(n) for every integer n from its first base case on.

  struct Ind {
    std::string var;  // n
    bool have_target = false;
    Fact target;                                // P(n)
    std::vector<std::pair<int, int64_t>> base;  // (branch, value of n)
    std::string step_var;                       // k
    std::set<int64_t> ih;                       // P(k + i) assumed
    std::set<int> ih_lines;                     // where it is assumed
    bool have_min = false;
    int64_t step_min = 0;  // the step assumes k >= step_min
    bool setup = false;
  };

  std::vector<Ind> ind;

  int ind_group(int b) {
    const ProofBranch& pb = g.branches[b];
    if (pb.group < 0 || g.groups[pb.group].kind != G_INDUCTION) {
      return -1;
    }
    return pb.group;
  }

  void ind_setup(int gid) {
    Ind& d = ind[gid];
    if (d.setup) {
      return;
    }
    d.setup = true;
    if (!d.have_target) {
      d.have_target = goal_as_fact(d.target);
    }
    if (d.var.empty() && d.have_target) {
      std::set<std::string> vs;
      for (auto& fm : d.target.forms) {
        vars_of(fm, vs);
      }
      std::vector<std::string> cand, integer;
      for (auto& v : vs) {
        if (!params.count(v)) {
          cand.push_back(v);
          if (ints.count(v)) {
            integer.push_back(v);
          }
        }
      }
      if (integer.size() == 1) {
        d.var = integer[0];
      } else if (cand.size() == 1) {
        d.var = cand[0];
      }
    }
  }

  Fact target_at(const Ind& d, const Expr* val, int line) {
    return subst_fact(d.target, {{d.var, val}}, line);
  }

  // e - u as an integer constant (e = u + i).
  bool offset_of(const Expr& e, const std::string& u, int64_t& i) {
    std::set<std::string> vs;
    vars_rec(e, e.root, vs);
    if (vs.size() != 1 || !vs.count(u)) {
      return false;
    }
    Rat a, b;
    if (rat_eval(e, {{u, Rat{0, 1}}}, a) != 1 ||
        rat_eval(e, {{u, Rat{1, 1}}}, b) != 1 || a.d != 1 || b.d != 1 ||
        b.n - a.n != 1) {
      return false;
    }
    Rat c;
    if (rat_eval(e, {{u, Rat{7, 1}}}, c) != 1 || c.n != 7 + a.n) {
      return false;
    }
    i = a.n;
    return true;
  }

  // "n = c" with c an integer constant, on a base case's line.
  bool lone_equation(const Statement& sm, std::string& v, const Expr*& other) {
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_EQ) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr& x = sm.any[0].terms[side];
      if (x.n[x.root].k == N_VAR) {
        v = x.n[x.root].text;
        other = &sm.any[0].terms[1 - side];
        return true;
      }
    }
    return false;
  }

  // Claims inside a base case or the inductive step that shape the
  // induction: the value of a base case, the induction hypothesis, the
  // range of the step. Returns true if the claim was one of them.
  bool induction_claim(int ci, Step& st) {
    const ProofClaim& cl = g.claims[ci];
    int b = cl.branch;
    int gid = ind_group(b);
    if (gid < 0) {
      return false;
    }
    ind_setup(gid);
    Ind& d = ind[gid];
    const ProofBranch& pb = g.branches[b];
    std::string v;
    const Expr* other = nullptr;
    bool lone = lone_equation(cl.stmt, v, other);
    if (pb.kind == B_BASE) {
      Rat c;
      std::set<std::string> ov;
      if (lone) {
        vars_rec(*other, other->root, ov);
      }
      bool has = false;
      for (auto& bv : d.base) {
        has = has || bv.first == b;
      }
      if (lone && !has && ov.empty() && (d.var.empty() || v == d.var) &&
          rat_eval(*other, {}, c) == 1 && c.d == 1) {
        d.var = v;
        d.base.push_back({b, c.n});
        for (auto& f : facts_of(cl.stmt, cl.line)) {
          add_fact(b, f);
        }
        st.status = ST_CASE;
        st.reason = "base case " + v + " = " + rat_text(c);
        return true;
      }
      return false;
    }
    if (pb.kind != B_STEP || d.var.empty() || !d.have_target) {
      return false;
    }
    // "Suppose it holds for n = k": the hypothesis P(k).
    if (lone && v == d.var) {
      std::set<std::string> ov;
      vars_rec(*other, other->root, ov);
      std::string u;
      for (auto& x : ov) {
        if (!params.count(x)) {
          u = ov.size() == 1 ? x : "";
        }
      }
      int64_t i = 0;
      if (u.empty() || !offset_of(*other, u, i) ||
          (!d.step_var.empty() && d.step_var != u)) {
        return false;
      }
      if (cl.role == PR_ASSUME || cl.role == PR_CASE) {
        d.step_var = u;
        allowed.insert(u);
        ints.insert(u);
        d.ih.insert(i);
        d.ih_lines.insert(cl.line);
        add_fact(b, target_at(d, other, cl.line));
        st.status = ST_CASE;
        st.reason = "induction hypothesis: the statement for " + v + " = " +
                    infix(*other);
        return true;
      }
      st.status = ST_NOTE;
      st.reason = "the statement for " + v + " = " + infix(*other);
      return true;
    }
    // "k >= 1": the range of the step.
    std::vector<Fact> fs = facts_of(cl.stmt, cl.line);
    if ((cl.role == PR_ASSUME || cl.role == PR_CASE) && fs.size() == 1 &&
        fs[0].kind == F_ORD) {
      const Form& x = fs[0].forms[0];
      bool left = x.l->n[x.l->root].k == N_VAR;
      const Expr* ve = left ? x.l : x.r;
      const Expr* ce = left ? x.r : x.l;
      int op = fs[0].op;
      if (!left) {
        op = op == R_LT ? R_GT : op == R_LE ? R_GE : op == R_GT ? R_LT : R_LE;
      }
      Rat c;
      if (ve->n[ve->root].k == N_VAR && (op == R_GE || op == R_GT) &&
          rat_eval(*ce, {}, c) == 1 && c.d == 1) {
        std::string u = ve->n[ve->root].text;
        if (d.step_var.empty() && !allowed.count(u)) {
          d.step_var = u;
          allowed.insert(u);
          ints.insert(u);
        }
        if (u == d.step_var) {
          d.have_min = true;
          d.step_min = c.n + (op == R_GT ? 1 : 0);
          add_fact(b, fs[0]);
          st.status = ST_CASE;
          st.reason = "the step for " + u + " >= " + std::to_string(d.step_min);
          return true;
        }
      }
    }
    // The hypothesis written out: P(k) (or P(k + i)) with k new.
    if (fs.empty()) {
      return false;
    }
    std::set<std::string> cv;
    for (auto& fm : fs[0].forms) {
      vars_of(fm, cv);
    }
    std::vector<std::string> fresh;
    for (auto& x : cv) {
      if (!allowed.count(x) && !params.count(x)) {
        fresh.push_back(x);
      }
    }
    std::vector<std::string> us;
    if (fresh.size() == 1) {
      us.push_back(fresh[0]);
    } else if (fresh.empty() && (cl.role == PR_ASSUME || cl.role == PR_CASE)) {
      us.push_back(d.step_var.empty() ? d.var : d.step_var);
    }
    for (auto& u : us) {
      if (!d.step_var.empty() && u != d.step_var) {
        continue;
      }
      for (int64_t i = 0; i <= 3; i++) {
        const Expr* val = lin_comb({{1, var_expr(u)}}, i, 1);
        if (same_fact(fs[0], target_at(d, val, 0))) {
          d.step_var = u;
          allowed.insert(u);
          ints.insert(u);
          d.ih.insert(i);
          d.ih_lines.insert(cl.line);
          for (auto& f : fs) {
            add_fact(b, f);
          }
          st.status = ST_CASE;
          st.reason = "induction hypothesis";
          return true;
        }
        if (d.ih.empty()) {
          break;  // the first hypothesis is P(k)
        }
      }
    }
    return false;
  }

  // The step reported when an induction ends.
  void finish_induction(int gid, Step& st) {
    ind_setup(gid);
    Ind& d = ind[gid];
    const ProofGroup& gr = g.groups[gid];
    int end = group_end(gid);
    st.line = end;
    st.col = 1;
    st.role = PR_DERIVE;
    st.math = d.have_target ? fact_text(d.target) : "induction";
    auto review = [&](const std::string& why) {
      st.status = ST_REVIEW;
      st.reason = why;
      if (d.have_target) {
        Fact t = d.target;
        t.line = end;
        add_fact(gr.parent, t);
      }
    };
    if (!d.have_target) {
      return review("say what is proved by induction");
    }
    if (d.var.empty()) {
      return review(
          "say which variable the induction is on: \"by induction on $n$\"");
    }
    if (!ints.count(d.var)) {
      return review("induction needs an integer variable; '" + d.var +
                    "' is not known to be one (declare it: Let $" + d.var +
                    " in NN$)");
    }
    // Base cases.
    std::vector<int64_t> vals;
    for (int x : gr.branches) {
      if (g.branches[x].kind != B_BASE) {
        continue;
      }
      // The values this base case checks: the one it names, or every small
      // value whose statement it shows ("Base cases: a_1 = 1 and a_2 = 3").
      std::vector<int64_t> here;
      for (auto& bv : d.base) {
        if (bv.first == x) {
          here.push_back(bv.second);
        }
      }
      for (int64_t t = 0; here.empty() && t <= 5; t++) {
        for (int64_t u = t; u <= 5; u++) {
          if (stated(x, target_at(d, num_expr(u), 0))) {
            here.push_back(u);
          }
        }
        break;
      }
      if (here.empty()) {
        return review("the base case does not say which value of " + d.var +
                      " it checks; write \"Base case: $" + d.var + " = 1$\"");
      }
      for (int64_t c : here) {
        Fact tc = target_at(d, num_expr(c), g.branches[x].line);
        if (!stated(x, tc) && !prove_fact(x, tc)) {
          if (over_budget) {
            return review("the proof is too large to check automatically");
          }
          return review("the base case " + d.var + " = " + std::to_string(c) +
                        " is not verified");
        }
        vals.push_back(c);
      }
    }
    // No base case: if the first value the problem allows is true, the
    // proof only skipped checking it (a rule takes a point).
    bool no_base = false;
    if (vals.empty()) {
      for (int64_t t = 5; t >= -5; t--) {
        Fact low;
        low.kind = F_ORD;
        low.op = R_GE;
        low.forms = {Form{var_expr(d.var), num_expr(t)}};
        if (!prove_fact(gr.parent, low)) {
          continue;
        }
        if (prove_fact(gr.parent, target_at(d, num_expr(t), 0))) {
          vals.push_back(t);
          no_base = true;
        }
        break;
      }
    }
    if (vals.empty()) {
      return review("the induction has no base case");
    }
    int step = -1;
    for (int x : gr.branches) {
      if (g.branches[x].kind == B_STEP) {
        step = x;
      }
    }
    if (step < 0) {
      return review("the induction has no inductive step");
    }
    if (d.step_var.empty() || d.ih.empty()) {
      return review(
          "the inductive step does not state its hypothesis, the statement "
          "for " +
          d.var + " = k");
    }
    int64_t top = *d.ih.rbegin();
    int64_t reach = -1;
    for (int64_t k = top + 1; k <= top + 3 && reach < 0; k++) {
      const Expr* val = lin_comb({{1, var_expr(d.step_var)}}, k, 1);
      // Stated by a step of its own: for sums P(k + 1) and P(k) agree in
      // zero form, so the hypothesis itself does not count.
      if (stated(step, target_at(d, val, 0), &d.ih_lines)) {
        reach = k;
      }
    }
    if (reach < 0) {
      return review("the inductive step does not reach the statement for " +
                    d.var + " = " + d.step_var + " + " +
                    std::to_string(top + 1));
    }
    int64_t n0 = *std::min_element(vals.begin(), vals.end());
    for (int64_t t = n0; t < n0 + reach; t++) {
      if (std::find(vals.begin(), vals.end(), t) == vals.end()) {
        return review("the step goes from " + d.step_var + " to " + d.step_var +
                      " + " + std::to_string(reach) +
                      ", so it needs the base case " + d.var + " = " +
                      std::to_string(t) + " too");
      }
    }
    if (d.have_min && d.step_min > n0) {
      return review("the step assumes " + d.step_var +
                    " >= " + std::to_string(d.step_min) +
                    ", but the induction starts at " + d.var + " = " +
                    std::to_string(n0));
    }
    Fact low;
    low.kind = F_ORD;
    low.op = R_GE;
    low.forms = {Form{var_expr(d.var), num_expr(n0)}};
    if (!prove_fact(gr.parent, low)) {
      return review("the induction proves the statement for " + d.var +
                    " >= " + std::to_string(n0) +
                    " only; the problem does not exclude smaller values");
    }
    st.status = ST_OK;
    st.tactic = T_INDUCTION;
    st.reason = "base case " + d.var + " = " + std::to_string(n0) +
                (reach > 1 ? " to " + std::to_string(n0 + reach - 1) : "") +
                "; step from " + d.step_var + " to " + d.step_var + " + " +
                std::to_string(reach);
    if (no_base) {
      st.status = ST_GAP;
      st.rule = "missing_base_case";
      st.reason = "the base case " + d.var + " = " + std::to_string(n0) +
                  " is true but the proof never checks it; " + st.reason;
    }
    Fact t = d.target;
    t.line = end;
    add_fact(gr.parent, t);
    record(st, t);
  }

  // A claim on the line that starts an induction: its variable ($n$) or its
  // statement.
  void induction_marker(int ci, Step& st) {
    const ProofClaim& cl = g.claims[ci];
    st.status = ST_NOTE;
    for (size_t gid = 0; gid < g.groups.size(); gid++) {
      const ProofGroup& gr = g.groups[gid];
      if (gr.kind != G_INDUCTION || gr.open_line != cl.line ||
          gr.parent != cl.branch) {
        continue;
      }
      Ind& d = ind[gid];
      const Statement& sm = cl.stmt;
      if (sm.kind == S_EXPR && sm.expr.n[sm.expr.root].k == N_VAR) {
        d.var = sm.expr.n[sm.expr.root].text;
        st.reason = "induction on " + d.var;
        return;
      }
      std::vector<Fact> fs = facts_of(sm, cl.line);
      if (!fs.empty()) {
        d.target = fs.back();
        d.have_target = true;
        st.reason = "statement proved by induction";
      }
      return;
    }
  }

  // ------------------------------------------------------- primes

  static bool prime32(uint64_t n) {
    if (n < 2) {
      return false;
    }
    for (uint64_t p : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37}) {
      if (n % p == 0) {
        return n == p;
      }
    }
    uint64_t d = n - 1;
    int s = 0;
    while ((d & 1) == 0) {
      d >>= 1;
      s++;
    }
    for (uint64_t a : {2, 7, 61}) {
      uint64_t x = mpow(a, d, n);
      if (x == 1 || x == n - 1) {
        continue;
      }
      bool comp = true;
      for (int r = 1; r < s && comp; r++) {
        x = mmul(x, x, n);
        comp = x != n - 1;
      }
      if (comp) {
        return false;
      }
    }
    return true;
  }

  static void prime_factors(uint64_t n, std::set<int64_t>& out) {
    for (uint64_t p = 2; p * p <= n && p <= 1000000; p++) {
      while (n % p == 0) {
        out.insert((int64_t)p);
        n /= p;
      }
    }
    if (n > 1) {
      out.insert((int64_t)n);
    }
  }

  // Roots in the proof: square roots of constants need primes where the
  // radicands are squares, odd roots need gcd(k, p - 1) = 1. Roots of
  // variables multiply the rows of every test (root_factor).
  void choose_primes(const std::vector<const Expr*>& all) {
    std::set<int64_t> sq, odd;
    std::set<std::string> varroots;
    for (auto* e : all) {
      for (size_t id = 0; id < e->n.size(); id++) {
        const Node& x = e->n[id];
        int64_t k = 0;
        int rad = -1;
        if (x.k == N_CALL && x.text == "sqrt") {
          k = 2;
          rad = x.kids[0];
        } else if (x.k == N_CALL && x.text == "root") {
          Rat kr;
          if (rat_eval(*e, x.kids[0], {}, kr) == 1 && kr.d == 1) {
            k = kr.n;
          }
          rad = x.kids[1];
        } else if (x.k == N_CALL && x.text == "abs") {
          varroots.insert(canon_rec(*e, (int)id));
          continue;
        } else if (x.k == N_POW && e->n[x.kids[1]].k == N_DIV) {
          Rat q;
          if (rat_eval(*e, x.kids[1], {}, q) == 1) {
            k = q.d;
          }
          rad = x.kids[0];
        }
        if (k < 2 || rad < 0) {
          continue;
        }
        int64_t kk = k;
        while (kk % 2 == 0) {
          kk /= 2;
        }
        if (kk > 1) {
          prime_factors((uint64_t)kk, odd);
        }
        std::set<std::string> fv;
        vars_rec(*e, rad, fv);
        Rat r;
        if (fv.empty() && rat_eval(*e, rad, {}, r) == 1) {
          if (k % 2 == 0) {
            i128 nd = (i128)(r.n < 0 ? -r.n : r.n) * r.d;
            if (nd > 0 && nd < ((i128)1 << 40)) {
              std::set<int64_t> ps;
              prime_factors((uint64_t)nd, ps);
              sq.insert(ps.begin(), ps.end());
            }
          }
        } else {
          varroots.insert(canon_rec(*e, (int)id));
        }
      }
    }
    if (!varroots.empty()) {
      root_factor = 1 << std::min<size_t>(varroots.size(), 3);
    }
    // Odd roots need p - 1 prime to their degree; roots of unity need the
    // opposite. Roots win, and trig falls back to arbitrary values.
    for (int64_t r : odd) {
      if (trig_n % r == 0) {
        trig_n = 0;
      }
    }
    if (sq.empty() && odd.empty() && trig_n == 0 && complex_vars.empty()) {
      return;
    }
    auto fits = [&](uint64_t p) {
      if (trig_n && (p - 1) % (uint64_t)trig_n != 0) {
        return false;
      }
      // The imaginary unit needs p = 1 (mod 4).
      if (!complex_vars.empty() && (p - 1) % 4 != 0) {
        return false;
      }
      for (int64_t r : odd) {
        if ((p - 1) % (uint64_t)r == 0) {
          return false;
        }
      }
      for (int64_t q : sq) {
        if ((uint64_t)q % p == 0 ||
            mpow((uint64_t)q % p, (p - 1) / 2, p) != 1) {
          return false;
        }
      }
      return true;
    };
    if (fits(P) && fits(P2)) {
      return;
    }
    uint64_t m = 8;
    for (int64_t q : sq) {
      if (q != 2) {
        m *= (uint64_t)q;
      }
      if (m > 100000000) {
        return;  // such roots are left to review
      }
    }
    if (trig_n) {
      m = (uint64_t)lcm64((int64_t)m, trig_n);
      if (m > 100000000) {
        trig_n = 0;
        return;
      }
    }
    std::vector<uint64_t> found;
    uint64_t top = ((1ULL << 31) - 2) / m * m + 1;
    for (uint64_t p = top; p > (1ULL << 29) && found.size() < 2; p -= m) {
      if (prime32(p) && fits(p)) {
        found.push_back(p);
      }
    }
    if (found.size() == 2) {
      p1 = found[0];
      p2 = found[1];
    } else {
      trig_n = 0;
    }
  }

  // ------------------------------------------------------- claim handling

  bool uses_known_vars(const Statement& stmt, std::string& bad) {
    std::set<std::string> vs;
    if (stmt.kind == S_EXPR || stmt.kind == S_MEM) {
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
    if (stmt.kind == S_EXPR || stmt.kind == S_MEM) {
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

  // A != B: verified, refuted by a point where A = B, or left to review.
  void ne_claim(int b, const ProofClaim& cl, Step& st) {
    const Chain& ch = cl.stmt.any[0];
    Form f{&ch.terms[0], &ch.terms[1]};
    int64_t mod = 0;
    std::string cert;
    int t = prove_ne(b, f, cl.line, mod, cert);
    if (t != T_NONE) {
      st.status = ST_OK;
      st.tactic = t;
      st.mod = mod;
      st.cert = cert;
      Fact nf = facts_of(cl.stmt, cl.line)[0];
      add_fact(b, nf);
      record(st, nf);
      return;
    }
    if (over_budget) {
      st.status = ST_REVIEW;
      st.reason = "the proof is too large to check automatically";
      return;
    }
    RatVals v;
    Rat both;
    bool found = search(
        b,
        [&](const RatVals& vals) {
          Rat x, y;
          if (rat_eval(*f.l, vals, x) != 1 || rat_eval(*f.r, vals, y) != 1 ||
              rat_cmp(x, y) != 0) {
            return false;
          }
          both = x;
          return true;
        },
        v);
    if (found) {
      st.status = ST_WRONG;
      st.witness = vals_json(v);
      st.lhs = st.rhs = rat_text(both);
      return;
    }
    st.status = ST_REVIEW;
    st.reason = "could not verify this != claim from the facts known here";
  }

  // Verifies a derived (or restated) statement; on success its facts join
  // branch b. Returns the step status.
  void derive(int b, const ProofClaim& cl, Step& st) {
    const Statement& stmt = cl.stmt;
    gcd_facts(b, cl);
    if (stmt.kind == S_MEM) {
      Fact f = facts_of(stmt, cl.line)[0];
      std::string why;
      int t = prove_mem(b, f, why);
      if (t == T_NONE) {
        st.status = ST_REVIEW;
        st.reason = why;
        return;
      }
      st.status = ST_OK;
      st.tactic = t;
      add_fact(b, f);
      record(st, f);
      return;
    }
    if (stmt.kind != S_CHAIN) {
      st.status = ST_NOTE;
      return;
    }
    // "A = B in QQ": B must be in QQ.
    if (!stmt.any[0].mem_set.empty()) {
      Fact f;
      f.kind = stmt.any[0].mem_neg ? F_NMEM : F_MEM;
      f.set = stmt.any[0].mem_set;
      f.forms = {Form{&stmt.any[0].terms.back(), zero}};
      f.line = cl.line;
      std::string why;
      if (prove_mem(b, f, why) == T_NONE) {
        st.status = ST_REVIEW;
        st.reason = why;
        return;
      }
    }
    // "n^2 equiv 0 (mod 4) or n^2 equiv 1 (mod 4)": by residues.
    if (stmt.any.size() > 1 && cong_disjunction(b, cl, st)) {
      return;
    }
    for (int op : stmt.any[0].ops) {
      if (op == R_CONG || op == R_DIV || op == R_NDIV || op == R_NCONG) {
        number_claim(b, cl, st);
        return;
      }
    }
    // A != B.
    if (stmt.any.size() == 1 && stmt.any[0].terms.size() == 2 &&
        stmt.any[0].ops[0] == R_NE) {
      ne_claim(b, cl, st);
      return;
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
      if (!cl.pigeon.empty()) {
        // The pigeonhole principle (docs/proof-engine.md, 4u).
        if (st.status == ST_OK && st.rule == nullptr) {
          st.reason = "the pigeonhole principle: " + cl.pigeon;
        } else if (st.status == ST_WRONG) {
          st.reason = "the pigeonhole principle does not give this (" +
                      cl.pigeon + "): it needs " + cl.math +
                      ", more objects than boxes times one less than the "
                      "count, and that is false";
        } else if (st.status == ST_REVIEW) {
          st.reason = "the pigeonhole principle (" + cl.pigeon + ") needs " +
                      cl.math + ", which is not shown here";
        }
      }
      return;
    }
    if (ordered && !ne && disjunction_claim(b, cl, st)) {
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
      if (c.tactic == T_NONE && !over_budget) {
        or_elimination(b, forms, c);
      }
      if (c.tactic == T_NONE && !over_budget) {
        trig_interval(b, forms, c);
      }
      if (c.tactic == T_NONE && !over_budget) {
        trig_family(b, forms, c);
      }
      if ((c.tactic == T_NONE || c.tactic == T_DIVIDE) && !over_budget &&
          geo_claim(forms) && !geometry_forms(b, forms, true, c, st)) {
        return;
      }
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
    floor_values(b, cl);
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
    if (c.tactic == T_NONE && !over_budget) {
      root_equation(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      gcd_equation(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      or_elimination(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      binomial_sum(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      trig_interval(b, {f}, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      trig_family(b, {f}, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      power_of_zero(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget && distinct_roots(b)) {
      c = verify(b, {f}, cl.line);
      if (c.tactic != T_NONE) {
        c.note = "the roots are distinct: (P(x) - P(y))/(x - y) = 0";
        c.size = 0;  // Vieta's relations, a named step
      }
    }
    if (c.tactic == T_NONE && !over_budget && substituted_facts(b)) {
      c = verify(b, {f}, cl.line);
    }
    if (c.tactic == T_NONE && !over_budget) {
      multiplied_combination(b, f, c);
    }
    if (c.tactic == T_NONE && !over_budget) {
      // Numbers only, evaluated exactly: gcd(5, 6) = 1, which the field
      // evaluation sees as an unknown function.
      std::set<std::string> vs;
      vars_of(f, vs);
      Rat x, y;
      if (vs.empty() && rat_eval(*f.l, {}, x) == 1 &&
          rat_eval(*f.r, {}, y) == 1 && rat_cmp(x, y) == 0) {
        c.tactic = T_IDENTITY;
      }
    }
    if (c.tactic == T_NONE && !over_budget) {
      // Both sides as exact rational functions, where roots of constants
      // simplify: 2 sqrt(a/b * b/a) = 2.
      Scope s = scope(b);
      PolyScope ps;
      poly_scope(s, ps);
      RatFun lf, rf, df;
      if (ratfun_of(*f.l, pv, ps.sub, lf) && ratfun_of(*f.r, pv, ps.sub, rf) &&
          ratfun_sub(lf, rf, df) && poly_is_zero(df.num)) {
        c.tactic = T_IDENTITY;
      }
    }
    if (c.tactic == T_NONE && !over_budget &&
        recurrence_closed_form(f, c, st) == 0) {
      st.link = multi ? form_text(f) : "";
      return false;
    }
    if ((c.tactic == T_NONE || (c.tactic == T_DIVIDE && !c.divisor_ok)) &&
        !over_budget && geo_claim({f}) &&
        !geometry_forms(b, {f}, false, c, st)) {
      st.link = multi ? form_text(f) : "";
      return false;
    }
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
    if (c.tactic == T_NUMERIC && !c.note.empty() && st.reason.empty()) {
      st.reason = c.note;
    }
    if (c.tactic == T_INSTANCE) {
      for (auto inst : c.instance) {
        inst.line = cl.line;
        add_fact(b, inst);
      }
      st.reason = "uses the hypothesis with " + c.note;
    }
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
    if (forms.size() == 1 && refuted_by_facts(b, forms[0])) {
      st.status = ST_WRONG;
      st.reason =
          "false: the facts make the two sides differ by a nonzero constant";
      return;
    }
    // The facts order the two sides strictly: a^2 = 3 b^2 when a^2 = 2 b^2
    // and b > 0.
    if (forms.size() == 1 && !over_budget) {
      for (int op : {R_LT, R_GT}) {
        Fact o;
        o.kind = F_ORD;
        o.op = op;
        o.forms = {forms[0]};
        if (prove_order(b, o, 1 << 30).tactic != T_NONE) {
          st.status = ST_WRONG;
          st.reason = std::string("false: the facts give ") +
                      (op == R_LT ? "the left side < the right side"
                                  : "the left side > the right side");
          return;
        }
      }
    }
    st.status = ST_REVIEW;
    st.reason = c.cases_note.empty()
                    ? "could not verify this step automatically"
                    : "could not verify this step: " + c.cases_note;
  }

  // A declaration: "Let $x in ZZ$", "$n in NN$", "f: RR -> RR".
  void declare(int b, const Statement& sm, int line) {
    if (sm.set == "->") {
      return;  // functions are known to the parser already
    }
    if (sm.set == "PP") {
      // "p in PP": an integer p >= 2 with no divisor but 1 and itself.
      // A variable the problem already has does not become prime by the
      // proof saying so: only the problem's own hypotheses declare that.
      for (auto& v : sm.vars) {
        if (line != 0 && allowed.count(v) && !prime_vars.count(v)) {
          continue;
        }
        prime_vars.insert(v);
        ints.insert(v);
        Fact f;
        f.kind = F_ORD;
        f.op = R_GE;
        f.forms = {Form{var_expr(v), num_expr(2)}};
        f.line = line;
        add_fact(b, f);
      }
    }
    allowed.insert(sm.vars.begin(), sm.vars.end());
    if (sm.set == "ZZ" || sm.set == "NN") {
      ints.insert(sm.vars.begin(), sm.vars.end());
    } else if (sm.set == "QQ") {
      rats.insert(sm.vars.begin(), sm.vars.end());
    }
    if (sm.set == "NN") {
      for (auto& v : sm.vars) {
        Fact f;
        f.kind = F_ORD;
        f.op = R_GE;
        f.forms = {Form{var_expr(v), zero}};
        f.line = line;
        add_fact(b, f);
      }
    }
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
    if (cl.marker) {
      induction_marker(ci, st);
      return;
    }
    if (intro.on && (cl.line == intro.line || cl.line == intro.cont)) {
      if (handle_intro(ci, st)) {
        intro.next = ci + 1;
        return;
      }
      intro.next = -1;
    }
    if (induction_claim(ci, st)) {
      return;
    }
    // The point of equality of a minimum is a choice, not a deduction.
    if (ext_points.count({cl.line, cl.col})) {
      st.status = ST_NOTE;
      st.reason = "the point where the bound is attained";
      return;
    }
    // "So $p$ is prime" of a described number (4zb) is a claim to check,
    // not a declaration: the smallest divisor is prime only by an argument.
    if (cl.stmt.kind == S_DECL && cl.stmt.set == "PP" &&
        cl.stmt.vars.size() == 1 && least_of.count(cl.stmt.vars[0])) {
      Fact pf;
      pf.kind = F_MEM;
      pf.set = "PP";
      pf.forms = {Form{var_expr(cl.stmt.vars[0]), zero}};
      pf.line = cl.line;
      std::string why;
      if (prove_mem(b, pf, why) != T_NONE || stated(b, pf)) {
        st.status = ST_OK;
        st.tactic = T_FACT;
        add_fact(b, pf);
      } else {
        st.status = ST_REVIEW;
        st.reason = "that " + cl.stmt.vars[0] +
                    " is prime is not shown (the smallest divisor of " +
                    least_of[cl.stmt.vars[0]] +
                    " greater than 1 is prime, but the proof must say why)";
        add_fact(b, pf);
      }
      return;
    }
    if (cl.stmt.kind == S_DECL) {
      declare(b, cl.stmt, cl.line);
      st.status = ST_NOTE;
      return;
    }
    // The assumption of a contradiction block may introduce variables
    // ("Suppose there are integers p, q with ...").
    if (cl.role == PR_CASE && g.branches[b].kind == B_CONTRA) {
      std::set<std::string> vs;
      uses_known_vars(cl.stmt, bad);
      if (cl.stmt.kind == S_MEM || cl.stmt.kind == S_EXPR) {
        vars_rec(cl.stmt.expr, cl.stmt.expr.root, vs);
      }
      for (auto& c : cl.stmt.any) {
        for (auto& t : c.terms) {
          vars_rec(t, t.root, vs);
        }
      }
      for (auto& v : vs) {
        if (!params.count(v)) {
          allowed.insert(v);
        }
      }
    }
    if (cl.role == PR_ASSUME) {
      if (cl.stmt.kind == S_EXPR) {
        std::set<std::string> vs;
        vars_rec(cl.stmt.expr, cl.stmt.expr.root, vs);
        allowed.insert(vs.begin(), vs.end());
        st.status = ST_NOTE;
        return;
      }
      if (substitution(b, cl, st)) {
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
    introduce_parameters(cl);
    if (!cl.least_divisor.empty() && least_divisor_claim(b, cl, st)) {
      return;
    }
    if (!cl.prime_divisor.empty() && prime_divisor_claim(b, cl, st)) {
      return;
    }
    if (no_prime_claim(b, cl, st)) {
      return;
    }
    // "p is not prime, so p = a b with 1 < a < p": new integers a, b.
    if (!uses_known_vars(cl.stmt, bad) && composite_split(b, cl, st)) {
      return;
    }
    if (!uses_known_vars(cl.stmt, bad) && cl.charac &&
        charac_claim(b, cl, st)) {
      return;
    }
    if (!uses_known_vars(cl.stmt, bad) && fresh_identity(cl, bad, st)) {
      return;
    }
    // "If n is even, then n = 2k": a new integer written in, as with
    // "Write n = 2k".
    if (!uses_known_vars(cl.stmt, bad) && write_as(b, cl, st)) {
      return;
    }
    if (!uses_known_vars(cl.stmt, bad)) {
      st.status = ST_PARSE;
      st.reason = "unknown variable '" + bad +
                  "'; introduce it first, for example \"Let " + bad +
                  " = ...\"";
      return;
    }
    if (cl.satisfies && satisfies_claim(cl, st)) {
      return;
    }
    if (cl.role == PR_CASE) {
      for (auto& f : facts_of(cl.stmt, cl.line)) {
        add_fact(b, f);
      }
      st.status = ST_CASE;
      if (g.branches[b].kind == B_CONTRA) {
        st.reason = "assumed for contradiction";
      }
      return;
    }
    derive(b, cl, st);
    if (cl.role == PR_ASSUME && st.status != ST_OK && st.status != ST_NOTE) {
      // An assumption that does not follow from what is known.
      st.witness.clear();
      st.lhs.clear();
      st.rhs.clear();
      std::string vs;
      if (claim_is_goal(cl)) {
        st.status = ST_CIRCULAR;
        st.reason = "assumes what is to be proved (circular reasoning)";
      } else if (wlog_order(cl, vs)) {
        st.status = ST_CASE;
        st.tactic = T_NONE;
        st.reason =
            "without loss of generality: the problem is symmetric in " + vs;
        for (auto& f : facts_of(cl.stmt, cl.line)) {
          add_fact(b, f);
        }
      } else {
        st.status = ST_REVIEW;
        st.reason = "assumes something the problem does not give";
      }
    }
  }

  // ------------------------------------------------------------ the run

  bool parse_spec(const std::string& src, const char* what, Statement& st,
                  std::string& err) {
    ExprErr pe;
    if (!stmt_parse(src, st, pe, &popts)) {
      err = std::string(what) + " '" + src + "': " + pe.msg;
      return false;
    }
    return true;
  }

  // A single congruence or divisibility claim (a goal or a milestone).
  static bool is_congruence(const Statement& st) {
    return st.kind == S_CHAIN && st.any.size() == 1 &&
           st.any[0].terms.size() == 2 &&
           (st.any[0].ops[0] == R_CONG || st.any[0].ops[0] == R_DIV ||
            st.any[0].ops[0] == R_NDIV || st.any[0].ops[0] == R_NCONG);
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

  // ------------------------------------------------------ "find all"
  //
  // A problem that asks for the values of an unknown (proof_spec.find,
  // docs/proof-engine.md, 4o). The proof's answer is its last claim of the
  // form x = a (or x = a or x = b ...), with constants on the right. It
  // becomes the goal, so the proof must derive it from the conditions
  // (nothing else is a solution: a missing value makes that step false).
  // Then each value must satisfy the conditions (no extra value), which
  // the judge checks itself, exactly.
  bool find_goal = false;
  std::string find_var;
  std::vector<const Expr*> find_vals;  // the answer's values
  std::string find_answer, find_why;
  int find_line = 0, find_col = 0;
  // Several unknowns (a system): one value each, from the last claim that
  // pins it (x = 1, or x = y = 1). Each value is a goal of its own, and
  // the values are checked together.
  std::vector<std::string> find_srcs;  // "y = 2", ... after the first
  std::deque<Statement> find_extra_stmts;
  std::vector<std::vector<Form>> find_extra;
  std::vector<std::pair<std::string, const Expr*>> find_tuple;

  // The answer claim: the last one that sets the unknown to constants.
  // "There is no solution": the answer is the empty set (4o).
  bool find_none = false;

  bool says_no_solution() {
    std::string t = proof_fold_prose(in.text);
    for (const char* p :
         {"no solution", "no real solution", "no integer solution", "no such",
          "has no solutions", "nu are solutii", "nu are solutie", "nu exista",
          "nicio solutie", "niciun", "empty set", "multimea vida"}) {
      if (t.find(p) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  // A system: for each unknown, the last claim that sets it (alone, or in
  // a chain with other unknowns) to a number.
  // Answers given by cases: the last case split at the top level of the
  // proof whose every branch sets every unknown to a number ("Case 1: …
  // x = 2, y = 3. Case 2: … x = 3, y = 2."). The split must be
  // exhaustive, each branch must derive its values, and each tuple is a
  // solution to check.
  int find_gid = -1;
  std::vector<int> find_case_branch;
  std::vector<std::vector<std::string>> find_case_srcs;  // per branch
  std::vector<std::pair<int, int>> find_case_pos;        // line, col
  std::deque<Statement> find_case_stmts;
  std::vector<std::vector<std::vector<Form>>> find_case_goals;
  std::vector<std::vector<std::pair<std::string, const Expr*>>> find_case_sols;
  int find_fail = -1;  // the solution that failed, for marking its step

  // The unknowns that claim c sets to a number: "x = 2", "x = y = 1".
  void pins_of(const ProofClaim& c, const std::set<std::string>& want,
               std::map<std::string, std::string>& pinned, int& line,
               int& col) {
    if (c.stmt.kind != S_CHAIN || c.stmt.any.size() != 1) {
      return;
    }
    const Chain& ch = c.stmt.any[0];
    for (int op : ch.ops) {
      if (op != R_EQ) {
        return;
      }
    }
    int cst = -1;
    for (size_t k = 0; k < ch.terms.size(); k++) {
      const Expr& t = ch.terms[k];
      if (t.n[t.root].k == N_VAR && want.count(t.n[t.root].text)) {
        continue;
      }
      std::set<std::string> fv;
      vars_rec(t, t.root, fv);
      for (auto& p : in.params) {
        fv.erase(p.name);
      }
      for (auto& v : fv) {
        if (!want.count(v)) {
          return;
        }
      }
      if (fv.empty() && cst < 0) {
        cst = (int)k;
      }
    }
    if (cst < 0) {
      return;
    }
    for (const Expr& t : ch.terms) {
      if (t.n[t.root].k == N_VAR && want.count(t.n[t.root].text) &&
          !pinned.count(t.n[t.root].text)) {
        pinned[t.n[t.root].text] =
            t.n[t.root].text + " = " + infix(ch.terms[cst]);
        if (line == 0) {
          line = c.line;
          col = c.col;
        }
      }
    }
  }

  bool pick_cases(std::string& src, std::string& why) {
    ProofGraph pg;
    proof_parse(in.text, pg, &popts);
    std::set<std::string> want(in.spec.find.begin(), in.spec.find.end());
    auto inside = [&](int at, int top) {
      for (int x = at; x >= 0; x = pg.branches[x].parent) {
        if (x == top) {
          return true;
        }
      }
      return false;
    };
    for (int gid = (int)pg.groups.size() - 1; gid >= 0; gid--) {
      const ProofGroup& gr = pg.groups[gid];
      if (gr.kind != G_CASES || gr.parent != 0 || gr.branches.size() < 2) {
        continue;
      }
      std::vector<std::vector<std::string>> srcs;
      std::vector<std::pair<int, int>> pos;
      bool all = true;
      for (int bid : gr.branches) {
        std::map<std::string, std::string> pinned;
        int line = 0, col = 0;
        for (size_t i = pg.claims.size(); i-- > 0;) {
          if (inside(pg.claims[i].branch, bid)) {
            pins_of(pg.claims[i], want, pinned, line, col);
          }
        }
        if (pinned.size() < want.size()) {
          all = false;
          break;
        }
        std::vector<std::string> one;
        for (auto& v : in.spec.find) {
          one.push_back(pinned[v]);
        }
        srcs.push_back(one);
        pos.push_back({line, col});
      }
      if (!all) {
        continue;
      }
      find_gid = gid;
      find_case_branch = gr.branches;
      find_case_srcs = srcs;
      find_case_pos = pos;
      find_var = in.spec.find[0];
      src = srcs[0][0];
      return true;
    }
    why += "; nor does a case split give every unknown a value in each case";
    return false;
  }

  // Each branch of the split derives its values, and the split is
  // exhaustive.
  bool cases_reached() {
    std::string why;
    if (!exhaustive(find_gid, why)) {
      find_why = why;
      return false;
    }
    for (size_t k = 0; k < find_case_branch.size(); k++) {
      for (auto& goal : find_case_goals[k]) {
        if (!goal_stated(find_case_branch[k], goal)) {
          return false;
        }
      }
    }
    return true;
  }

  bool pick_system(std::string& src, std::string& why) {
    ProofGraph pg;
    proof_parse(in.text, pg, &popts);
    std::set<std::string> want(in.spec.find.begin(), in.spec.find.end());
    std::map<std::string, std::string> pinned;
    for (size_t i = pg.claims.size(); i-- > 0 && pinned.size() < want.size();) {
      const ProofClaim& c = pg.claims[i];
      if (c.branch != 0) {
        continue;  // a value inside a case is not the answer
      }
      if (c.stmt.kind != S_CHAIN || c.stmt.any.size() != 1) {
        continue;
      }
      const Chain& ch = c.stmt.any[0];
      bool eqs = !ch.ops.empty();
      for (int op : ch.ops) {
        eqs = eqs && op == R_EQ;
      }
      if (!eqs) {
        continue;
      }
      int cst = -1;
      bool plain = true;
      for (size_t k = 0; k < ch.terms.size(); k++) {
        const Expr& t = ch.terms[k];
        if (t.n[t.root].k == N_VAR && want.count(t.n[t.root].text)) {
          continue;
        }
        std::set<std::string> fv;
        vars_rec(t, t.root, fv);
        for (auto& p : in.params) {
          fv.erase(p.name);
        }
        bool only_unknowns = true;
        for (auto& v : fv) {
          only_unknowns = only_unknowns && want.count(v) > 0;
        }
        if (!only_unknowns) {
          plain = false;
        } else if (fv.empty() && cst < 0) {
          cst = (int)k;
        }
      }
      if (!plain || cst < 0) {
        continue;
      }
      for (const Expr& t : ch.terms) {
        if (t.n[t.root].k != N_VAR || !want.count(t.n[t.root].text)) {
          continue;
        }
        const std::string& v = t.n[t.root].text;
        if (!pinned.count(v)) {
          pinned[v] = v + " = " + infix(ch.terms[cst]);
          if (find_line == 0) {
            find_line = c.line;
            find_col = c.col;
          }
        }
      }
    }
    if (pinned.size() < want.size()) {
      std::string missing;
      for (auto& v : in.spec.find) {
        if (!pinned.count(v)) {
          missing += (missing.empty() ? "" : ", ") + v;
        }
      }
      why = "the proof does not give a value to " + missing;
      return pick_cases(src, why);
    }
    find_var = in.spec.find[0];
    src = pinned[find_var];
    for (size_t k = 1; k < in.spec.find.size(); k++) {
      find_srcs.push_back(pinned[in.spec.find[k]]);
    }
    return true;
  }

  bool pick_answer(std::string& src, std::string& why) {
    if (in.spec.find.size() > 1) {
      return pick_system(src, why);
    }
    find_var = in.spec.find[0];
    ProofGraph pg;
    proof_parse(in.text, pg, &popts);
    for (size_t i = pg.claims.size(); i-- > 0;) {
      const ProofClaim& c = pg.claims[i];
      if (c.branch != 0) {
        continue;  // a value inside a case is not the answer
      }
      if (c.stmt.kind != S_CHAIN || c.stmt.any.empty()) {
        continue;
      }
      bool ok = true;
      for (auto& ch : c.stmt.any) {
        if (ch.terms.size() != 2 || ch.ops.size() != 1 || ch.ops[0] != R_EQ) {
          ok = false;
          break;
        }
        int side = -1;
        for (int s = 0; s < 2; s++) {
          const Expr& t = ch.terms[s];
          if (t.n[t.root].k == N_VAR && t.n[t.root].text == find_var) {
            side = s;
          }
        }
        std::set<std::string> fv;
        if (side >= 0) {
          vars_rec(ch.terms[1 - side], ch.terms[1 - side].root, fv);
        }
        for (auto& p : in.params) {
          fv.erase(p.name);
        }
        // An integer parameter the line declares: x = pi/6 + 2 k pi.
        for (auto it = fv.begin(); it != fv.end();) {
          bool param = it->size() == 1 && line_says_integer(c.line);
          for (auto& o : pg.claims) {
            const Statement& sm = o.stmt;
            param = param ||
                    (o.line == c.line && sm.kind == S_DECL &&
                     (sm.set == "ZZ" || sm.set == "NN") &&
                     std::find(sm.vars.begin(), sm.vars.end(), *it) !=
                         sm.vars.end()) ||
                    (o.line == c.line && sm.kind == S_MEM && !sm.negated &&
                     sm.set == "ZZ" && sm.expr.n[sm.expr.root].k == N_VAR &&
                     sm.expr.n[sm.expr.root].text == *it);
          }
          it = param ? fv.erase(it) : std::next(it);
        }
        ok = ok && side >= 0 && fv.empty();
      }
      if (ok) {
        src = c.math;
        find_line = c.line;
        find_col = c.col;
        return true;
      }
    }
    why = "the proof does not state its answer as " + find_var +
          " = ... (or several values joined by \"or\")";
    return pick_cases(src, why);
  }

  // A number's approximate value, for signs that exact arithmetic cannot
  // settle (sqrt(2) > 1).
  static bool approx(const Expr& e, int id, long double& out,
                     const RatVals* vals = nullptr) {
    const Node& x = e.n[id];
    if (x.k == N_SUM || x.k == N_PROD) {
      return false;
    }
    std::vector<long double> a;
    for (int k : x.kids) {
      long double v;
      if (!approx(e, k, v, vals)) {
        return false;
      }
      a.push_back(v);
    }
    switch (x.k) {
      case N_NUM:
        out = std::strtold(x.text.c_str(), nullptr);
        return true;
      case N_VAR:
        if (vals) {
          for (auto& kv : *vals) {
            if (kv.first == x.text) {
              out = (long double)kv.second.n / (long double)kv.second.d;
              return true;
            }
          }
        }
        return false;
      case N_ADD:
        out = 0;
        for (auto v : a) {
          out += v;
        }
        return true;
      case N_SUB:
        out = a[0];
        for (size_t i = 1; i < a.size(); i++) {
          out -= a[i];
        }
        return true;
      case N_MUL:
        out = 1;
        for (auto v : a) {
          out *= v;
        }
        return true;
      case N_DIV:
        if (a[1] == 0) {
          return false;
        }
        out = a[0] / a[1];
        return true;
      case N_NEG:
        out = -a[0];
        return true;
      case N_POW:
        out = std::pow(a[0], a[1]);
        return std::isfinite(out);
      case N_CALL:
        if (x.text == "pi" && a.empty()) {
          out = 3.14159265358979323846L;
          return true;
        }
        if (a.size() == 1) {
          long double v = a[0];
          if (x.text == "sqrt" && v >= 0) {
            out = std::sqrt(v);
          } else if (x.text == "abs") {
            out = std::fabs(v);
          } else if (x.text == "sin") {
            out = std::sin(v);
          } else if (x.text == "cos") {
            out = std::cos(v);
          } else if (x.text == "tan") {
            out = std::tan(v);
          } else if (x.text == "ln" && v > 0) {
            out = std::log(v);
          } else if (x.text == "exp") {
            out = std::exp(v);
          } else if (x.text == "floor") {
            out = std::floor(v);
          } else if (x.text == "ceil") {
            out = std::ceil(v);
          } else {
            return false;
          }
          return std::isfinite(out);
        }
        if (a.size() == 2 && x.text == "root" && a[1] >= 0) {
          out = std::pow(a[1], 1 / a[0]);
          return true;
        }
        if (a.size() == 2 && x.text == "log" && a[0] > 0 && a[1] > 0) {
          out = std::log(a[1]) / std::log(a[0]);
          return true;
        }
        return false;
      default:
        return false;
    }
  }

  // "$x = 2$ works": the value put into the problem's hypotheses that
  // mention x. True if it decides them (st says how); no fact is added.
  bool satisfies_claim(const ProofClaim& cl, Step& st) {
    const Statement& sm = cl.stmt;
    if (sm.kind != S_CHAIN || sm.any.size() != 1 ||
        sm.any[0].terms.size() != 2 || sm.any[0].ops[0] != R_EQ) {
      return false;
    }
    for (int side = 0; side < 2; side++) {
      const Expr& v = sm.any[0].terms[side];
      const Expr& val = sm.any[0].terms[1 - side];
      std::set<std::string> vv;
      vars_rec(val, val.root, vv);
      if (v.n[v.root].k != N_VAR || !vv.empty()) {
        continue;
      }
      const std::string& name = v.n[v.root].text;
      std::map<std::string, const Expr*> sub{{name, &val}};
      int seen = 0;
      for (auto* f : scope(0).facts) {
        std::set<std::string> fv;
        for (auto& fm : f->forms) {
          vars_of(fm, fv);
        }
        if (f->line != 0 || !fv.count(name)) {
          continue;
        }
        int t = closed_truth(subst_fact(*f, sub, 0));
        if (t < 0) {
          return false;
        }
        if (t == 0) {
          st.status = ST_WRONG;
          st.reason = cl.math + " does not satisfy the conditions";
          return true;
        }
        seen++;
      }
      if (seen == 0) {
        return false;
      }
      st.status = ST_NOTE;
      st.reason = cl.math + " satisfies the conditions";
      return true;
    }
    return false;
  }

  // A statement about numbers only: 1 true, 0 false, -1 undecided.
  int closed_truth(const Fact& f) {
    if (f.kind == F_OR) {
      bool unknown = false;
      for (auto& fm : f.forms) {
        Fact one = f;
        one.kind = F_EQ;
        one.forms = {fm};
        int t = closed_truth(one);
        if (t == 1) {
          return 1;
        }
        unknown = unknown || t < 0;
      }
      return unknown ? -1 : 0;
    }
    const Form& fm = f.forms[0];
    Rat a, c;
    bool exact = rat_eval(*fm.l, {}, a) == 1 && rat_eval(*fm.r, {}, c) == 1;
    long double x = 0, y = 0;
    bool near =
        !exact && approx(*fm.l, fm.l->root, x) && approx(*fm.r, fm.r->root, y);
    auto cmp = [&]() -> int {  // -2 when unknown
      if (exact) {
        return rat_cmp(a, c);
      }
      if (!near) {
        return -2;
      }
      long double d = x - y, scale = 1 + std::fabs(x) + std::fabs(y);
      if (std::fabs(d) < 1e-12L * scale) {
        return -2;  // too close to tell
      }
      return d < 0 ? -1 : 1;
    };
    switch (f.kind) {
      case F_EQ:
      case F_NE: {
        int eq = -1;
        if (exact) {
          eq = rat_cmp(a, c) == 0;
        } else {
          Scope none;
          if (same_value(none, fm.l, fm.r)) {
            eq = 1;
          } else if (cmp() != -2) {
            eq = 0;  // apart by more than rounding
          }
        }
        return eq < 0 ? -1 : (f.kind == F_EQ ? eq : 1 - eq);
      }
      case F_ORD: {
        int s = cmp();
        if (s == -2) {
          return -1;
        }
        bool holds = (f.op == R_LT && s < 0) || (f.op == R_LE && s <= 0) ||
                     (f.op == R_GT && s > 0) || (f.op == R_GE && s >= 0);
        return holds ? 1 : 0;
      }
      case F_CONG:
      case F_NCONG: {
        Rat m, d;
        if (!exact || rat_eval(*f.mod, {}, m) != 1 || m.d != 1 || m.n == 0 ||
            !rat_sub(a, c, d) || d.d != 1) {
          return -1;
        }
        bool div = d.n % m.n == 0;
        return f.kind == F_CONG ? div : !div;
      }
      case F_MEM:
      case F_NMEM: {
        Rat v;
        if (rat_eval(*fm.l, {}, v) != 1) {
          return f.set == "RR" ? f.kind == F_MEM : -1;
        }
        bool prime = v.d == 1 && v.n >= 2;
        for (int64_t k = 2; prime && k <= v.n / k; k++) {
          prime = v.n % k != 0;
        }
        bool in_set =
            f.set == "RR" || f.set == "QQ" || (f.set == "ZZ" && v.d == 1) ||
            (f.set == "NN" && v.d == 1 && v.n >= 0) || (f.set == "PP" && prime);
        return f.kind == F_MEM ? in_set : !in_set;
      }
      default:
        return -1;
    }
  }

  // Each value of the answer satisfies every condition on the unknown:
  // 1 yes, 0 a value fails (find_why says which), -1 undecided.
  int answers_ok(const std::vector<Statement>& hyps) {
    // The solutions: each value of one unknown, or the system's one tuple.
    std::vector<std::vector<std::pair<std::string, const Expr*>>> sols =
        find_case_sols;
    if (!find_tuple.empty()) {
      sols.push_back(find_tuple);
    }
    for (const Expr* val : find_vals) {
      sols.push_back({{find_var, val}});
    }
    std::vector<std::string> shown;
    int result = 1;
    for (auto& sol : sols) {
      std::string text;
      std::map<std::string, const Expr*> sub;
      for (auto& kv : sol) {
        text +=
            (text.empty() ? "" : ", ") + kv.first + " = " + infix(*kv.second);
        sub[kv.first] = kv.second;
      }
      shown.push_back(text);
      for (auto& h : hyps) {
        for (const Fact& f : facts_of(h, 0)) {
          std::set<std::string> fv;
          for (auto& fm : f.forms) {
            vars_rec(*fm.l, fm.l->root, fv);
            vars_rec(*fm.r, fm.r->root, fv);
          }
          bool mentions = false;
          for (auto& kv : sol) {
            mentions = mentions || fv.count(kv.first) > 0;
          }
          if (!mentions) {
            continue;
          }
          Fact at = subst_fact(f, sub, 0);
          for (auto& p : in.params) {
            std::map<std::string, const Expr*> ps{{p.name, num_expr(p.v)}};
            at = subst_fact(at, ps, 0);
          }
          // A family x = c + p k: the conditions hold for every k tried.
          std::set<std::string> left;
          for (auto& fm : at.forms) {
            vars_rec(*fm.l, fm.l->root, left);
            vars_rec(*fm.r, fm.r->root, left);
          }
          int t = 1;
          if (left.size() == 1) {
            for (int64_t kv = -3; kv <= 3 && t == 1; kv++) {
              std::map<std::string, const Expr*> ks{
                  {*left.begin(), num_expr(kv)}};
              t = closed_truth(subst_fact(at, ks, 0));
            }
          } else {
            t = closed_truth(at);
          }
          if (t == 0) {
            find_why = text + " does not satisfy " + fact_text(f);
            find_fail = (int)shown.size() - 1;
            return 0;
          }
          if (t < 0) {
            find_why = "could not check " + text + " in " + fact_text(f);
            result = -1;
          }
        }
      }
    }
    find_answer.clear();
    for (size_t i = 0; i < shown.size(); i++) {
      find_answer += (i ? " or " : "") + shown[i];
    }
    return result;
  }

  // ------------------------------------------------- minimum, maximum
  //
  // "Find the minimum of E" (proof_spec.minimize, or maximize;
  // docs/proof-engine.md, 4r). The proof's answer is its last top-level
  // claim E ... >= m (<= m for a maximum) with m a number: that bound
  // becomes the goal. The value must also be attained: the point the
  // proof gives after "equality" ("with equality for x = 1") is checked
  // in the conditions and must give E = m. Without such a point the bound
  // alone is not the minimum, and a rule takes points.
  bool ext_goal = false, ext_max = false;
  const Expr* ext_expr = nullptr;
  const Expr* ext_value = nullptr;
  std::string ext_answer, ext_why;
  std::vector<std::pair<std::string, const Expr*>> ext_witness;
  std::set<std::pair<int, int>> ext_points;  // (line, col) of the witness
  int ext_line = 0;
  int ext_attained = -1;  // 1 shown, 0 wrong, -1 not given

  static std::string fold_line(const std::string& s) {
    return proof_fold_prose(s);
  }

  bool pick_extremum(std::string& src, std::string& why) {
    ext_max = !in.spec.maximize.empty();
    const std::string& want = ext_max ? in.spec.maximize : in.spec.minimize;
    Expr e;
    ExprErr pe;
    if (!expr_parse(want, e, pe)) {
      why = "the expression to optimize does not parse";
      return false;
    }
    ext_expr = own(e);
    std::string ce = canon_rec(e, e.root);
    ProofGraph pg;
    proof_parse(in.text, pg, &popts);
    // The prose of each line, for "equality".
    std::vector<std::string> lines{""};
    size_t at = 0;
    while (at <= in.text.size()) {
      size_t nl = in.text.find('\n', at);
      lines.push_back(fold_line(in.text.substr(
          at, nl == std::string::npos ? std::string::npos : nl - at)));
      if (nl == std::string::npos) {
        break;
      }
      at = nl + 1;
    }
    std::set<std::string> vars;
    vars_rec(e, e.root, vars);
    for (auto& p : in.params) {
      vars.erase(p.name);
    }
    const ProofClaim* bound = nullptr;
    for (size_t i = pg.claims.size(); i-- > 0;) {
      const ProofClaim& c = pg.claims[i];
      const std::string& prose =
          c.line < (int)lines.size() ? lines[c.line] : lines[0];
      bool equality = prose.find("equal") != std::string::npos ||
                      prose.find("egalitat") != std::string::npos ||
                      prose.find("attain") != std::string::npos ||
                      prose.find("achiev") != std::string::npos ||
                      prose.find("atins") != std::string::npos ||
                      prose.find("atinge") != std::string::npos;
      if (c.stmt.kind != S_CHAIN || c.stmt.any.size() != 1) {
        continue;
      }
      const Chain& ch = c.stmt.any[0];
      // The point: "x = 1" (or x = y = 1) on a line about equality.
      if (equality) {
        std::map<std::string, std::string> pinned;
        int l = 0, col = 0;
        pins_of(c, vars, pinned, l, col);
        if (!pinned.empty()) {
          ext_points.insert({c.line, c.col});
          for (auto& kv : pinned) {
            bool have = false;
            for (auto& w : ext_witness) {
              have = have || w.first == kv.first;
            }
            Expr ve;
            ExprErr pe2;
            std::string val = kv.second.substr(kv.second.find('=') + 2);
            if (!have && expr_parse(val, ve, pe2)) {
              ext_witness.push_back({kv.first, own(ve)});
            }
          }
          continue;
        }
      }
      // The bound: E ... >= m, the relations all = and >= (or <=).
      if (bound || c.branch != 0 || ch.terms.size() < 2 ||
          canon_rec(ch.terms[0], ch.terms[0].root) != ce) {
        continue;
      }
      bool ok = true;
      for (int op : ch.ops) {
        ok = ok && (op == R_EQ || op == (ext_max ? R_LE : R_GE));
      }
      std::set<std::string> fv;
      vars_rec(ch.terms.back(), ch.terms.back().root, fv);
      for (auto& p : in.params) {
        fv.erase(p.name);
      }
      if (ok && fv.empty()) {
        bound = &c;
        ext_line = c.line;
        ext_value = own(ch.terms.back());
      }
    }
    if (!bound) {
      why = std::string("the proof does not state its answer as ") + infix(e) +
            (ext_max ? " <= " : " >= ") + "a number";
      return false;
    }
    src = infix(e) + (ext_max ? " <= " : " >= ") + infix(*ext_value);
    ext_answer =
        std::string(ext_max ? "maximum " : "minimum ") + infix(*ext_value);
    // Every variable of E needs a value at the point.
    if (!ext_witness.empty()) {
      for (auto& v : vars) {
        bool have = false;
        for (auto& w : ext_witness) {
          have = have || w.first == v;
        }
        if (!have) {
          ext_witness.clear();
          ext_why = "the point of equality does not give " + v;
          break;
        }
      }
    }
    return true;
  }

  // The point is allowed and gives E = m: 1, 0 (ext_why), -1 undecided.
  int attained(const std::vector<Statement>& hyps) {
    std::map<std::string, const Expr*> sub;
    for (auto& w : ext_witness) {
      sub[w.first] = w.second;
    }
    for (auto& p : in.params) {
      sub[p.name] = num_expr(p.v);
    }
    for (auto& h : hyps) {
      for (const Fact& f : facts_of(h, 0)) {
        int t = closed_truth(subst_fact(f, sub, 0));
        if (t == 0) {
          ext_why = "the point of equality does not satisfy " + fact_text(f);
          return 0;
        }
        if (t < 0) {
          ext_why = "could not check the point of equality in " + fact_text(f);
          return -1;
        }
      }
    }
    Fact eq;
    eq.kind = F_EQ;
    eq.forms = {Form{own(expr_subst(*ext_expr, sub)), ext_value}};
    int t = closed_truth(eq);
    if (t == 0) {
      ext_why =
          "at the point of equality the expression is not " + infix(*ext_value);
    } else if (t < 0) {
      ext_why = "could not check the value at the point of equality";
    }
    return t;
  }

  ProofCheckOut error(const std::string& msg) {
    ProofCheckOut o;
    o.verdict = "judge_error";
    o.report = "{\"engine\":\"proof/1\",\"error\":" + json_quote(msg) + "}";
    return o;
  }

  // A single != claim (a goal or a milestone).
  static bool is_ne(const Statement& st) {
    return st.kind == S_CHAIN && st.any.size() == 1 &&
           st.any[0].terms.size() == 2 && st.any[0].ops[0] == R_NE;
  }

  // "f: RR -> RR" anywhere in the proof declares f.
  void prescan_functions(const std::string& text) {
    size_t i = 0;
    while ((i = text.find('$', i)) != std::string::npos) {
      size_t j = text.find('$', i + 1);
      if (j == std::string::npos) {
        break;
      }
      std::string seg = text.substr(i + 1, j - i - 1);
      size_t colon = seg.find(':');
      if (colon != std::string::npos) {
        std::string name;
        for (size_t k = 0; k < colon; k++) {
          if (seg[k] != ' ') {
            name += seg[k];
          }
        }
        std::string rest = seg.substr(colon + 1);
        bool arrow = rest.find("->") != std::string::npos ||
                     rest.find("\xE2\x86\x92") != std::string::npos ||
                     rest.find(" to ") != std::string::npos;
        if (name.size() == 1 && isalpha((unsigned char)name[0]) && arrow &&
            !is_func(name)) {
          popts.funcs.push_back(name);
        }
      }
      i = j + 1;
    }
  }

  void exprs_of(const Statement& st, std::vector<const Expr*>& out) {
    if (st.kind == S_EXPR || st.kind == S_MEM) {
      out.push_back(&st.expr);
    }
    for (auto& c : st.any) {
      for (auto& t : c.terms) {
        out.push_back(&t);
      }
      if (c.has_mod) {
        out.push_back(&c.modulus);
      }
    }
  }

  ProofCheckOut run() {
    popts.geometry = in.spec.geometry;
    // Declared functions: the problem's, and "f: RR -> RR" in the proof.
    for (auto& f : in.spec.functions) {
      popts.funcs.push_back(f);
    }
    prescan_functions(in.text);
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
    std::vector<Statement> wheres;
    for (auto& w : in.spec.forall_where) {
      Statement st;
      if (!parse_spec(w, "condition", st, err)) {
        return error(err);
      }
      wheres.push_back(std::move(st));
    }
    Statement goal;
    std::string goal_src = in.spec.goal, body;
    if (goal_src.empty() && !in.spec.find.empty()) {
      // "Find all x": the proof's answer is the goal (4o).
      std::string why;
      if (!pick_answer(goal_src, why)) {
        if (!says_no_solution()) {
          ProofCheckOut o;
          o.review = true;
          o.report =
              "{\"engine\":\"proof/1\",\"reason\":" + json_quote(why) + "}";
          return o;
        }
        // "No solution": the proof must make the conditions contradictory,
        // which is exactly when 0 = 1 holds at the top level.
        find_none = true;
        find_var = in.spec.find[0];
        goal_src = "0 = 1";
      }
      find_goal = true;
    }
    if (goal_src.empty() &&
        (!in.spec.minimize.empty() || !in.spec.maximize.empty())) {
      // "Find the minimum of E": the proof's bound is the goal (4r).
      std::string why;
      if (!pick_extremum(goal_src, why)) {
        ProofCheckOut o;
        o.review = true;
        o.report =
            "{\"engine\":\"proof/1\",\"reason\":" + json_quote(why) + "}";
        return o;
      }
      ext_goal = true;
    }
    if (goal_src.empty()) {
      return error("the problem has no goal");
    }
    if (parse_exists(goal_src, body, err)) {
      goal_src = body;
    } else if (!err.empty()) {
      return error(err);
    }
    if (!parse_spec(goal_src, "goal", goal, err)) {
      return error(err);
    }
    if (is_congruence(goal)) {
      goal_is_cong = true;
      goal_cong = facts_of(goal, 0)[0];
    } else if (is_order(goal)) {
      goal_is_ord = true;
      goal_ord = facts_of(goal, 0)[0];
    } else if (is_ne(goal) || goal.kind == S_MEM) {
      goal_is_fact = true;
      goal_fact = facts_of(goal, 0)[0];
    } else if (equations_only(goal)) {
      for (auto& c : goal.any) {
        goal_eq.push_back(Form{&c.terms[0], &c.terms[1]});
        if (find_goal && (find_gid >= 0 || find_none)) {
          // answers by cases: set up below; no solution: nothing to check
        } else if (find_goal && in.spec.find.size() == 1) {
          const Expr& l = c.terms[0];
          bool var_left =
              l.n[l.root].k == N_VAR && l.n[l.root].text == find_var;
          find_vals.push_back(var_left ? &c.terms[1] : &c.terms[0]);
        } else if (find_goal) {
          find_tuple.push_back({find_var, &c.terms[1]});
        }
      }
    } else if (!cong_or_key(goal).empty()) {
      goal_is_cong_or = true;
      goal_cong_or_key = cong_or_key(goal);
    } else {
      return error(
          "the goal must be an equation, a disjunction of equations, a "
          "congruence, an inequality, a != claim or a membership such as "
          "sqrt(2) notin QQ");
    }
    // Answers by cases: every branch's values are goals of that branch.
    for (size_t k = 0; k < find_case_srcs.size(); k++) {
      std::vector<std::vector<Form>> goals;
      std::vector<std::pair<std::string, const Expr*>> sol;
      for (auto& src : find_case_srcs[k]) {
        Statement st;
        if (!parse_spec(src, "goal", st, err)) {
          return error(err);
        }
        find_case_stmts.push_back(std::move(st));
        Chain& c = find_case_stmts.back().any[0];
        goals.push_back({Form{&c.terms[0], &c.terms[1]}});
        sol.push_back({c.terms[0].n[c.terms[0].root].text, &c.terms[1]});
      }
      find_case_goals.push_back(goals);
      find_case_sols.push_back(sol);
    }
    // A system: the other unknowns' values are goals too.
    for (auto& src : find_srcs) {
      Statement st;
      if (!parse_spec(src, "goal", st, err)) {
        return error(err);
      }
      find_extra_stmts.push_back(std::move(st));
      Statement& kept = find_extra_stmts.back();
      Chain& c = kept.any[0];
      find_extra.push_back({Form{&c.terms[0], &c.terms[1]}});
      find_tuple.push_back({c.terms[0].n[c.terms[0].root].text, &c.terms[1]});
    }
    std::vector<Statement> miles;
    for (auto& m : in.milestones) {
      Statement st;
      if (!parse_spec(m.relation, "milestone", st, err)) {
        return error(err);
      }
      if (!is_congruence(st) && !is_order(st) && !is_ne(st) &&
          st.kind != S_MEM && (!equations_only(st) || st.any.size() != 1)) {
        return error("milestone " + std::to_string(m.ordinal) +
                     " must be a single equation, congruence, inequality, "
                     "!= claim or membership");
      }
      miles.push_back(std::move(st));
    }

    proof_parse(in.text, g, &popts);
    br.assign(g.branches.size(), BranchState());
    branch_conds.assign(g.branches.size(), {});
    for (size_t i = 0; i < g.claims.size(); i++) {
      if (g.claims[i].role == PR_CASE) {
        branch_conds[g.claims[i].branch].push_back((int)i);
      }
    }
    group_done.assign(g.groups.size(), 0);
    ind.assign(g.groups.size(), Ind());

    // Every variable anywhere, and those inside symbolic exponents.
    std::set<std::string> vs;
    auto collect = [&](const Statement& st) {
      std::vector<const Expr*> es;
      exprs_of(st, es);
      for (auto* e : es) {
        vars_rec(*e, e->root, vs);
        exp_vars_rec(*e, e->root, exp_vars);
      }
      if (st.set != "->") {
        vs.insert(st.vars.begin(), st.vars.end());
      }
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
    // Complex numbers: i is the imaginary unit, not a variable.
    complex_vars.insert(in.spec.complex.begin(), in.spec.complex.end());
    if (!complex_vars.empty()) {
      allowed.insert("i");
      all_vars.erase(std::remove(all_vars.begin(), all_vars.end(), "i"),
                     all_vars.end());
    }
    // The witnesses are the proof's to choose: it must name them.
    for (auto& v : exist_vars) {
      allowed.erase(v);
    }
    if (in.spec.integers) {
      for (auto& v : allowed) {
        if (!params.count(v)) {
          ints.insert(v);
        }
      }
    }

    raw.free = all_vars;

    // Roots and sums: the primes to test with, the rows per test, and the
    // lower bound each sum is rebased to.
    std::vector<const Expr*> all;
    for (auto& h : hyps) {
      exprs_of(h, all);
    }
    exprs_of(goal, all);
    for (auto& m : miles) {
      exprs_of(m, all);
    }
    for (auto& c : g.claims) {
      exprs_of(c.stmt, all);
    }
    trig_setup(all);
    choose_primes(all);
    pv.lowers = &lowers;
    for (auto* e : all) {
      expr_sum_lowers(*e, lowers);
    }

    // The hypotheses are the first facts of the root branch. One that
    // mentions a variable of `forall` holds for all its values.
    forall_vars.insert(in.spec.forall.begin(), in.spec.forall.end());
    for (auto& h : hyps) {
      if (h.kind == S_DECL) {
        declare(0, h, 0);
        continue;
      }
      for (auto& f : facts_of(h, 0)) {
        std::set<std::string> fv;
        for (auto& fm : f.forms) {
          vars_of(fm, fv);
        }
        Univ u;
        std::map<std::string, const Expr*> rename;
        for (auto& v : fv) {
          if (forall_vars.count(v)) {
            u.vars.push_back(v);
            rename[v] = var_expr("@" + v);
          }
        }
        if (u.vars.empty()) {
          add_fact(0, f);
          continue;
        }
        u.f = subst_fact(f, rename, 0);
        for (auto& w : wheres) {
          for (auto& gf : facts_of(w, 0)) {
            std::set<std::string> gv;
            for (auto& fm : gf.forms) {
              vars_of(fm, gv);
            }
            bool within = !gv.empty();
            for (auto& v : gv) {
              within = within && rename.count(v) > 0;
            }
            if (within) {
              u.guards.push_back(subst_fact(gf, rename, 0));
            }
          }
        }
        if (u.guards.empty()) {
          add_fact(0, f);  // the instance at the variables themselves
        }
        univ.push_back(u);
      }
    }

    // Angles fixed by the hypotheses (A + B + C = pi) take their root from
    // the others.
    if (trig_n) {
      angle_relations();
    }
    // |z| = r in the hypotheses puts z on a circle: conj(z) = r^2 / z.
    for (auto& f : state(0).facts) {
      if (f.line != 0 || f.kind != F_EQ || f.forms.size() != 1) {
        continue;
      }
      for (int side = 0; side < 2; side++) {
        const Expr& a = *(side == 0 ? f.forms[0].l : f.forms[0].r);
        const Expr& r = *(side == 0 ? f.forms[0].r : f.forms[0].l);
        const Node& an = a.n[a.root];
        Rat rv;
        if (an.k == N_CALL && an.text == "abs" && an.kids.size() == 1 &&
            a.n[an.kids[0]].k == N_VAR &&
            complex_vars.count(a.n[an.kids[0]].text) &&
            expr_rat(r, {}, rv) == 1 && rv.n > 0) {
          circle[a.n[an.kids[0]].text] = rv;
        }
      }
    }

    // sqrt(ab) = sqrt(a) sqrt(b) needs a, b >= 0: such variables are sampled
    // as squares from here on.
    {
      std::set<std::string> under, log_under, exp_under;
      auto scan = [&](const Expr& e) {
        for (size_t id = 0; id < e.n.size(); id++) {
          const Node& x = e.n[id];
          if (x.k == N_CALL && x.text == "sqrt" && !x.kids.empty()) {
            expr_free_vars(e, x.kids.back(), under);
          } else if (x.k == N_CALL && (x.text == "ln" || x.text == "log")) {
            for (int k : x.kids) {
              expr_free_vars(e, k, log_under);
            }
          } else if (x.k == N_CALL && x.text == "exp" && !x.kids.empty()) {
            any_exp = true;
            expr_free_vars(e, x.kids[0], exp_under);
          }
        }
      };
      auto scan_stmt = [&](const Statement& st) {
        if (st.kind == S_MEM || st.kind == S_EXPR) {
          scan(st.expr);
        }
        for (auto& c : st.any) {
          for (auto& t : c.terms) {
            scan(t);
          }
        }
      };
      for (auto& cl : g.claims) {
        scan_stmt(cl.stmt);
      }
      for (auto& f : state(0).facts) {
        for (auto& fm : f.forms) {
          scan(*fm.l);
          scan(*fm.r);
        }
      }
      Fact gf;
      if (goal_as_fact(gf)) {
        for (auto& fm : gf.forms) {
          scan(*fm.l);
          scan(*fm.r);
        }
      }
      for (auto& v : under) {
        if (params.count(v)) {
          continue;
        }
        Fact nn;
        nn.kind = F_ORD;
        nn.op = R_GE;
        nn.forms = {Form{var_expr(v), zero}};
        if (prove_fact(0, nn)) {
          sq_vars.insert(v);
        }
      }
      // ln x splits only for x > 0: the rule is false for negative x.
      for (auto& v : log_under) {
        if (params.count(v)) {
          continue;
        }
        Fact pos;
        pos.kind = F_ORD;
        pos.op = R_GT;
        pos.forms = {Form{var_expr(v), zero}};
        if (prove_fact(0, pos)) {
          log_vars.insert(v);
        }
      }
      for (auto& v : exp_under) {
        if (!params.count(v)) {
          expfn_vars.insert(v);
        }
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
    std::vector<int> gend(g.groups.size(), 0);
    for (size_t gid = 0; gid < g.groups.size(); gid++) {
      gend[gid] = group_end((int)gid);
    }
    std::vector<Step> steps;
    int first = -1;  // index into steps of the first problem
    bool stop = false;
    auto push = [&](Step st, const ProofClaim* cl) {
      // A reviewer may accept a step to review, or waive a gap on appeal.
      bool accepted =
          (st.status == ST_REVIEW || st.status == ST_GAP) &&
          std::find(in.accepted_lines.begin(), in.accepted_lines.end(),
                    st.line) != in.accepted_lines.end();
      if (st.status == ST_REVIEW && cl) {
        // Accepted for the rest of the check, so later steps are judged.
        for (auto& f : facts_of(cl->stmt, cl->line)) {
          add_fact(cl->branch, f);
          if (accepted) {
            record(st, f);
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
      if (st.status == ST_PARSE) {
        stop = true;
      }
      steps.push_back(std::move(st));
    };
    // After a wrong step: taint what it states, and invalidate the steps
    // that need it (or a step that needs it).
    auto cascade = [&](const ProofClaim& cl, Step& st, size_t fm, size_t bm) {
      if (st.status == ST_WRONG || st.status == ST_DOMAIN ||
          st.status == ST_CIRCULAR) {
        taint_since(fm, bm, cl.line);
        for (auto& f : facts_of(cl.stmt, cl.line)) {
          f.taint = cl.line;
          add_fact(cl.branch, f);
        }
        return;
      }
      if (taint_count == 0 || (st.status != ST_OK && st.status != ST_REVIEW &&
                               st.status != ST_GAP)) {
        return;
      }
      int origin = scope_taint(cl.branch);
      if (origin == 0 || (st.status == ST_OK && (st.tactic == T_IDENTITY ||
                                                 st.tactic == T_RATIONAL))) {
        return;
      }
      if (independent(cl, fm, bm)) {
        return;
      }
      // False outright and not a consequence of the wrong steps alone: an
      // error of its own (a second slip), with its counterexample. A step
      // carried over from the error is the same error, so not counted again.
      if (!follows_from_taint(cl, fm, bm) && refuted(cl, fm, bm, st)) {
        taint_since(fm, bm, cl.line);
        for (auto& f : facts_of(cl.stmt, cl.line)) {
          f.taint = cl.line;
          add_fact(cl.branch, f);
        }
        return;
      }
      invalidate(st, origin);
      taint_since(fm, bm, origin);
      for (auto& f : facts_of(cl.stmt, cl.line)) {
        f.taint = origin;
        add_fact(cl.branch, f);
      }
    };
    // Contradiction blocks and inductions end once the claims move past
    // them; each ends with a step of its own. Inner blocks end first.
    auto finish_groups = [&](int line, int branch, bool all_left) {
      for (int gid = (int)g.groups.size() - 1; gid >= 0; gid--) {
        const ProofGroup& gr = g.groups[gid];
        if (group_done[gid] || gr.branches.empty() ||
            (gr.kind != G_CONTRA && gr.kind != G_INDUCTION)) {
          continue;
        }
        if (!all_left && (in_group(branch, gid) || line < gend[gid])) {
          continue;
        }
        group_done[gid] = 1;
        if (stop || gend[gid] >= parse_line) {
          continue;
        }
        Step st;
        size_t fm = fact_log.size(), bm = bind_log.size();
        if (gr.kind == G_CONTRA) {
          finish_contra(gid, st);
        } else {
          finish_induction(gid, st);
        }
        // A contradiction or an induction reached through a wrong step
        // proves nothing.
        int origin = group_taint(gid);
        if (origin != 0 && st.status == ST_OK) {
          invalidate(st, origin);
          taint_since(fm, bm, origin);
        }
        push(std::move(st), nullptr);
      }
    };
    int prev_line = -1;
    for (size_t i = 0; i < g.claims.size(); i++) {
      const ProofClaim& cl = g.claims[i];
      if (!cl.marker) {
        finish_groups(cl.line, cl.branch, false);
      }
      if (cl.line != prev_line) {
        prev_line = cl.line;
        prepare_line(i);
      }
      Step st;
      st.claim = (int)i;
      st.line = cl.line;
      st.col = cl.col;
      st.math = cl.math;
      st.role = cl.role;
      if (!stop && cl.line < parse_line) {
        size_t fm = fact_log.size(), bm = bind_log.size();
        handle((int)i, st);
        // Verified, but a rule found a gap on the way (rules.h).
        if (st.status == ST_OK && st.rule) {
          st.status = ST_GAP;
        }
        // Using the goal as known is circular, not merely unverified.
        if (st.status == ST_REVIEW &&
            st.reason.rfind("this is what the problem asks you to prove", 0) ==
                0) {
          st.status = ST_CIRCULAR;
          st.reason =
              "uses what is to be proved as known (circular reasoning); "
              "steps that need it do not count";
        }
        // A reviewer rejected this step (or the judge works out what that
        // would give, for a hint): wrong, and what needs it falls with it.
        if (st.status == ST_REVIEW &&
            std::find(in.rejected_lines.begin(), in.rejected_lines.end(),
                      st.line) != in.rejected_lines.end()) {
          st.status = ST_WRONG;
          st.reason = "rejected by a reviewer";
        }
        // What minimality gave the claim (4za), when the step holds.
        auto mn = minimal_note.find(st.claim);
        if (mn != minimal_note.end() && !mn->second.empty() &&
            st.status == ST_OK && st.reason.empty()) {
          st.reason = mn->second;
        }
        cascade(cl, st, fm, bm);
        push(std::move(st), &cl);
      } else {
        steps.push_back(std::move(st));
      }
    }
    finish_groups(INT_MAX, 0, true);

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
    // "Find all": each value of the answer must satisfy the conditions.
    int answers = 1;
    if (find_goal) {
      answers = answers_ok(hyps);
      for (auto& st : steps) {
        int want_line = find_line, want_col = find_col;
        if (find_gid >= 0 && find_fail >= 0 &&
            find_fail < (int)find_case_pos.size()) {
          want_line = find_case_pos[find_fail].first;
          want_col = find_case_pos[find_fail].second;
        } else if (find_gid >= 0 && answers != 0) {
          continue;  // nothing to mark on one line
        }
        if (st.line != want_line || st.col != want_col) {
          continue;
        }
        // A value that is not a solution makes the answer wrong, whatever
        // became of the step that states it.
        if (answers == 0 && st.status != ST_WRONG && st.status != ST_INVALID &&
            st.status != ST_PARSE) {
          st.status = ST_WRONG;
          st.reason = find_why + ": it is not a solution";
          break;
        }
        if (st.status != ST_OK && st.status != ST_GAP) {
          break;
        }
        if (answers == 0) {
          st.status = ST_WRONG;
          st.reason = find_why + ": it is not a solution";
        } else if (answers < 0) {
          st.status = ST_REVIEW;
          st.reason = find_why;
        } else {
          st.reason += std::string(st.reason.empty() ? "" : "; ") +
                       "every value of the answer satisfies the conditions";
        }
        break;
      }
    }
    // Minimum or maximum: the point of equality must be allowed and give
    // the value.
    if (ext_goal && !ext_witness.empty()) {
      ext_attained = attained(hyps);
      for (auto& st : steps) {
        if (!ext_points.count({st.line, st.col})) {
          continue;
        }
        if (ext_attained == 0) {
          st.status = ST_WRONG;
          st.reason = ext_why;
        } else if (ext_attained < 0) {
          st.status = ST_REVIEW;
          st.reason = ext_why;
        } else {
          st.reason += "; the expression equals " + infix(*ext_value) +
                       " there and the conditions hold";
        }
        break;
      }
    }
    // "No solution" while the conditions have one: the answer is wrong.
    if (find_goal && find_none && !vacuous(0)) {
      RatVals v;
      if (search(
              0,
              [](const RatVals&) {
                return true;
              },
              v)) {
        if (steps.empty()) {
          // The answer was said in words only: a step for it, on the last
          // line of the proof.
          std::string text = in.text;
          while (!text.empty() && text.back() == '\n') {
            text.pop_back();
          }
          Step said;
          said.line = 1 + (int)std::count(text.begin(), text.end(), '\n');
          said.col = 1;
          said.math = "no solution";
          steps.push_back(said);
        }
        Step& last = steps.back();
        last.status = ST_WRONG;
        last.witness = vals_json(v);
        last.reason =
            "the conditions have a solution here, so \"no "
            "solution\" is wrong";
        find_why = last.reason;
      }
    }
    bool any_review = false, any_parse = parse_line != INT_MAX;
    const Step* first_wrong = nullptr;
    std::vector<int> wrong_lines;
    for (auto& st : steps) {
      any_review = any_review || st.status == ST_REVIEW;
      any_parse = any_parse || st.status == ST_PARSE;
      if (st.status == ST_WRONG || st.status == ST_DOMAIN) {
        wrong_lines.push_back(st.line);
        first_wrong = first_wrong ? first_wrong : &st;
      }
    }

    // Goal: established at the root, directly or by cases, by sound steps.
    bool reached = false;
    std::string witnesses, witness_why;
    if (!any_parse) {
      hide_tainted = true;
      reached = goal_stated(0, goal_eq);
      if (exists_goal && exists_by_contradiction(steps)) {
        // Proved by contradiction (4zc): no witness to name.
        reached = true;
        witnesses = "by contradiction";
      } else if (reached && exists_goal) {
        reached = witnesses_ok(witnesses, witness_why);
      }
      if (find_gid >= 0) {
        reached = cases_reached();
      }
      reached = reached && answers == 1;
      if (ext_goal && ext_attained == 0) {
        reached = false;
      }
      for (auto& ex : find_extra) {
        reached = reached && goal_stated(0, ex);
      }
      hide_tainted = false;
    }

    // Milestones (the barem): statements of sound steps, matched up to term
    // order, sides and constant factors. A step that needs a wrong one
    // earns nothing; a step that does not keeps its points.
    std::vector<std::pair<int, int>> reached_miles;  // (milestone, line)
    int points = 0;
    for (size_t m = 0; m < miles.size(); m++) {
      Fact mfact = facts_of(miles[m], 0)[0];
      for (auto& st : steps) {
        if ((st.status != ST_OK && st.status != ST_GAP) ||
            st.role != PR_DERIVE) {
          continue;
        }
        bool hit = false;
        if (mfact.kind == F_EQ) {
          for (auto& f : st.proven) {
            hit = hit || same_statement(f, mfact.forms[0]);
          }
        } else if (mfact.kind == F_CONG || mfact.kind == F_NCONG) {
          for (auto& f : st.proven_cong) {
            hit = hit || (f.kind == mfact.kind && same_congruence(f, mfact));
          }
        } else if (mfact.kind == F_ORD) {
          for (auto& f : st.proven_ord) {
            hit = hit || same_order(f, mfact);
          }
        } else {
          for (auto& f : st.proven_other) {
            hit = hit || same_fact(f, mfact);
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

    // Deductions (rules.h): gaps in a sound proof, and slips the goal does
    // not need. Each rule has its points and a cap; some count once.
    struct Deduction {
      int line;
      const Rule* rule;
      int points;
    };

    std::vector<Deduction> deductions;
    std::map<std::string, int> taken;  // points so far, per rule
    std::set<std::string> once;
    // Points taken (0 when already counted, or the cap is reached).
    auto deduct = [&](int line, const char* id, const std::string& key) {
      const Rule& r = rule(id);
      if (r.once && !once.insert(std::string(id) + "/" + key).second) {
        return 0;
      }
      int room = r.cap - taken[id];
      // Slips and divisions by a possible zero share one cap.
      if (strcmp(id, "slip") == 0 || strcmp(id, "division_slip") == 0) {
        room = std::min(
            room, rule("slip").cap - taken["slip"] - taken["division_slip"]);
      }
      int p = std::max(0, std::min(r.points, room));
      if (p > 0) {
        taken[id] += p;
        deductions.push_back({line, &r, p});
      }
      return p;
    };
    // A gap is not an error, as at the olympiad: the claim is true, the
    // jury takes points for the missing reason, and the rest of the proof
    // may build on it (no cascade).
    for (auto& st : steps) {
      if (st.status == ST_GAP && st.rule) {
        int p = deduct(st.line, st.rule, st.rule_key);
        st.reason +=
            std::string(st.reason.empty() ? "" : ". ") +
            "A gap, not an error: later steps may use it (" +
            (p > 0 ? "-" + std::to_string(p) + " points" : "already counted") +
            ")";
      }
    }
    // A bound with no point of equality is not yet the minimum.
    if (ext_goal && reached && ext_witness.empty()) {
      (void)deduct(ext_line, "attainment", "");
    }
    bool slips = reached && !wrong_lines.empty() && !in.spec.strict;
    if (slips) {
      for (auto& st : steps) {
        if (st.status == ST_WRONG) {
          (void)deduct(st.line, "slip", "");
        } else if (st.status == ST_DOMAIN) {
          (void)deduct(st.line, "division_slip", "");
        }
      }
    }
    int off = 0;
    for (auto& d : deductions) {
      off += d.points;
    }

    ProofCheckOut o;
    if (any_review) {
      o.review = true;
    } else if (reached && (wrong_lines.empty() || slips)) {
      // A complete proof, less what the rules take; never less than the
      // barem points it shows.
      o.score = std::max(std::max(0, 7 - off), off > 0 ? points : 0);
      o.verdict =
          o.score == 7 ? "halmos" : (o.score > 0 ? "partial" : "wrong_answer");
    } else if (!any_parse && wrong_lines.empty()) {
      o.score = points;
      o.verdict = points > 0 ? "partial" : "unproven_goal";
    } else {
      std::string kind = !first_wrong                       ? "parse_error"
                         : first_wrong->status == ST_DOMAIN ? "domain_error"
                                                            : "wrong_answer";
      if (any_parse && first_kind == "parse") {
        kind = "parse_error";
      }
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
      auto rl = in.read_lines.find(st.line);
      if (rl != in.read_lines.end()) {
        // The claim is the reader's translation of the line as written.
        r += ",\"via\":\"reader\",\"original\":" + json_quote(rl->second);
      }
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
      if (st.origin > 0) {
        r += ",\"needs\":" + std::to_string(st.origin);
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
    r += "],\"deductions\":[";
    for (size_t i = 0; i < deductions.size(); i++) {
      r += i ? "," : "";
      r += "{\"line\":" + std::to_string(deductions[i].line) +
           ",\"kind\":" + json_quote(deductions[i].rule->id) +
           ",\"title\":" + json_quote(deductions[i].rule->title) +
           ",\"points\":" + std::to_string(deductions[i].points) + "}";
    }
    r += "],\"rules\":" + json_quote(RULES_VERSION);
    r += ",\"goal\":{\"reached\":";
    r += reached ? "true" : "false";
    if (ext_goal) {
      r += ",\"answer\":" + json_quote(ext_answer);
      r += ",\"attained\":";
      r += ext_attained == 1 ? "true" : "false";
      if (!ext_why.empty()) {
        r += ",\"reason\":" + json_quote(ext_why);
      }
    }
    if (find_goal && find_none) {
      find_answer = "no solution";
    }
    if (find_goal) {
      r += ",\"answer\":" + json_quote(find_answer);
      r += ",\"answers_checked\":";
      r += answers == 1 ? "true" : "false";
      if (!find_why.empty()) {
        r += ",\"reason\":" + json_quote(find_why);
      }
    }
    if (exists_goal && !witnesses.empty()) {
      r += ",\"witnesses\":" + json_quote(witnesses);
    }
    if (exists_goal && !witness_why.empty()) {
      r += ",\"reason\":" + json_quote(witness_why);
    }
    r += "},\"evaluations\":" + std::to_string(evals);
    if (over_budget) {
      r += ",\"budget_exhausted\":true";
    }
    // The parse tree, for staff (the API strips it for everyone else).
    r += ",\"graph\":" + proof_graph_json(g);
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
      !strings("hypotheses", s.hypotheses) ||
      !strings("functions", s.functions) || !strings("forall", s.forall) ||
      !strings("forall_where", s.forall_where) ||
      !strings("complex", s.complex) || !strings("find", s.find)) {
    return false;
  }
  for (const char* key : {"minimize", "maximize"}) {
    const JVal* m = json_get(v, key);
    if (m && m->t == J_STR) {
      (strcmp(key, "minimize") == 0 ? s.minimize : s.maximize) = m->s;
    }
  }
  for (auto& f : s.functions) {
    if (f.size() != 1 || !isalpha((unsigned char)f[0])) {
      err = "proof spec 'functions' must be single letters, such as \"f\"";
      return false;
    }
  }
  const JVal* goal = json_get(v, "goal");
  if (goal && goal->t == J_STR) {
    s.goal = goal->s;
  } else if (s.find.empty() && s.minimize.empty() && s.maximize.empty()) {
    err = "proof spec has no goal";
    return false;
  }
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
  const JVal* geo = json_get(v, "geometry");
  if (geo) {
    if (geo->t != J_BOOL) {
      err = "proof spec 'geometry' must be true or false";
      return false;
    }
    s.geometry = geo->b;
  }
  return true;
}

namespace {

ProofCheckOut check_once(const ProofCheckIn& in) {
  Checker c(in);
  return c.run();
}

// Per line of the report: whether some step is undecided (review, parse),
// and whether one is structure or wrong, which the reader leaves alone.
struct LineState {
  int open = 0;        // steps in review or with a parse error
  int undecided = 0;   // those and the steps left unchecked after them
  bool fixed = false;  // case, wrong, domain, invalid, circular, gap
  bool all_ok = true;  // every step ok or a note
  int notes = 0, steps = 0;
};

std::map<int, LineState> line_states(const std::string& report) {
  std::map<int, LineState> out;
  JVal v;
  std::string err;
  if (!json_parse(report, v, err)) {
    return out;
  }
  const JVal* steps = json_get(v, "steps");
  if (!steps || steps->t != J_ARR) {
    return out;
  }
  for (auto& s : steps->arr) {
    const JVal* line = json_get(s, "line");
    const JVal* status = json_get(s, "status");
    int64_t l = 0;
    if (!line || !status || status->t != J_STR || !json_int(*line, l)) {
      continue;
    }
    LineState& ls = out[(int)l];
    const std::string& st = status->s;
    if (st == "review" || st == "parse" || st == "unchecked") {
      ls.undecided++;
      ls.open += st != "unchecked";
    } else if (st != "ok" && st != "note") {
      ls.fixed = true;
    }
    ls.all_ok = ls.all_ok && (st == "ok" || st == "note");
    ls.notes += st == "note";
    ls.steps++;
  }
  return out;
}

// What the checker said of a rejected translation's claims on line lno, as
// JSON: [{"math":..,"status":..,"witness":"n = 1"}]. A hint for the reader
// of the report; it changes no verdict, since the translation may be the
// model's mistake.
std::string rejected_claims(const std::string& report, int lno) {
  JVal v;
  std::string err;
  if (!json_parse(report, v, err)) {
    return "[]";
  }
  const JVal* steps = json_get(v, "steps");
  std::string out = "[";
  bool first = true;
  if (steps && steps->t == J_ARR) {
    for (auto& s : steps->arr) {
      const JVal* line = json_get(s, "line");
      const JVal* math = json_get(s, "math");
      const JVal* status = json_get(s, "status");
      int64_t l = 0;
      if (!line || !math || !status || !json_int(*line, l) || l != lno ||
          math->t != J_STR || status->t != J_STR) {
        continue;
      }
      out += (first ? "" : ",") + std::string("{\"math\":") +
             json_quote(math->s) + ",\"status\":" + json_quote(status->s);
      const JVal* w = json_get(s, "witness");
      if (w && w->t == J_OBJ && !w->obj.empty()) {
        std::string at;
        for (auto& kv : w->obj) {
          if (kv.second.t == J_STR) {
            at += (at.empty() ? "" : ", ") + kv.first + " = " + kv.second.s;
          }
        }
        out += ",\"witness\":" + json_quote(at);
      }
      out += "}";
      first = false;
    }
  }
  return out + "]";
}

// The reader's claims as (role, math), or none if the reply is not claims
// of plain math.
std::vector<std::pair<std::string, std::string>> parse_claims(
    const std::string& reply) {
  std::vector<std::pair<std::string, std::string>> out;
  JVal v;
  std::string err;
  if (reply.empty() || !json_parse(reply, v, err)) {
    return out;
  }
  const JVal* claims = json_get(v, "claims");
  if (!claims || claims->t != J_ARR || claims->arr.size() > 6) {
    return out;
  }
  for (auto& c : claims->arr) {
    const JVal* role = json_get(c, "role");
    const JVal* math = json_get(c, "math");
    if (!role || !math || role->t != J_STR || math->t != J_STR ||
        math->s.empty() || math->s.size() > 200 ||
        math->s.find_first_of("$\n\\") != std::string::npos) {
      return {};
    }
    out.push_back({role->s == "assume" ? "assume" : "derive", math->s});
  }
  return out;
}

// A claim's math without spaces, to match a claim with its step.
std::string claim_key(const std::string& math) {
  std::string k;
  for (char c : math) {
    if (c != ' ') {
      k += c;
    }
  }
  return k;
}

// The result of each claim on line lno: claim key -> step status.
std::map<std::string, std::string> claim_status(const std::string& report,
                                                int lno) {
  std::map<std::string, std::string> out;
  JVal v;
  std::string err;
  if (!json_parse(report, v, err)) {
    return out;
  }
  const JVal* steps = json_get(v, "steps");
  if (!steps || steps->t != J_ARR) {
    return out;
  }
  for (auto& s : steps->arr) {
    const JVal* line = json_get(s, "line");
    const JVal* math = json_get(s, "math");
    const JVal* status = json_get(s, "status");
    int64_t l = 0;
    if (line && math && status && json_int(*line, l) && l == lno &&
        math->t == J_STR && status->t == J_STR) {
      out[claim_key(math->s)] = status->s;
    }
  }
  return out;
}

// Every number and one-letter name of the claim appears in the text it was
// read from: the model did not bring in a value of its own.
bool anchored(const std::string& math, const std::string& text) {
  auto tokens = [](const std::string& s) {
    std::set<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= s.size(); i++) {
      char c = i < s.size() ? s[i] : ' ';
      if (isalnum((unsigned char)c)) {
        cur += c;
        continue;
      }
      bool number = !cur.empty() &&
                    cur.find_first_not_of("0123456789") == std::string::npos;
      if (number || cur.size() == 1) {
        out.insert(cur);
      }
      cur.clear();
    }
    return out;
  };
  std::set<std::string> have = tokens(text);
  for (auto& t : tokens(math)) {
    if (!have.count(t)) {
      return false;
    }
  }
  return true;
}

// The kind of relation the claim states is named in the text it was read
// from: a congruence by "mod", "remainder", ...; a negation by "not", "no",
// ...; an order by "<", "less", "positive", .... "Then $n$ is not prime, so
// $n = a b$" read as "n nequiv 1 (mod a)" has all its letters in the text
// but speaks of no remainder: a misreading, not the student's claim.
bool relation_named(const std::string& math, const std::string& text) {
  std::string t;
  for (char c : text) {
    t += (char)tolower((unsigned char)c);
  }
  auto any = [&t](std::initializer_list<const char*> cues) {
    for (const char* c : cues) {
      if (t.find(c) != std::string::npos) {
        return true;
      }
    }
    return false;
  };
  auto has = [&math](const char* s) {
    return math.find(s) != std::string::npos;
  };
  if ((has("equiv") || has("mod")) &&
      !any({"mod", "remainder", "residue", "equiv", "congruen", "\xe2\x89\xa1",
            "divid", "leave", "multiple", "rest", "impar",
            "\xc3\xaemp\xc4\x83r", "multiplu"})) {
    return false;
  }
  if ((has("nequiv") || has("!=") || has("neq") || has("notin") || has("!|")) &&
      !any({"not",          "no ",
            "never",        "neither",
            "nor",          "isn",
            "doesn",        "can't",
            "cannot",       "!=",
            "neq",          "nequiv",
            "\xe2\x89\xa0", "differ",
            "nonzero",      "non-zero",
            "odd",          "except",
            "nu ",          "nici",
            "fara",         "f\xc4\x83r\xc4\x83",
            "impar",        "diferit",
            "nenul"})) {
    return false;
  }
  if ((has("<") || has(">")) && !any({"<",
                                      ">",
                                      "less",
                                      "greater",
                                      "more",
                                      "at least",
                                      "at most",
                                      "positive",
                                      "negative",
                                      "larger",
                                      "smaller",
                                      "bigger",
                                      "exceed",
                                      "above",
                                      "below",
                                      "\xe2\x89\xa4",
                                      "\xe2\x89\xa5",
                                      "le ",
                                      "ge ",
                                      "bound",
                                      "max",
                                      "min",
                                      "mai mic",
                                      "mai mare",
                                      "pozitiv",
                                      "negativ",
                                      "cel pu",
                                      "cel mult",
                                      "strict"})) {
    return false;
  }
  if (has("PP") && !any({"prim"})) {
    return false;
  }
  return true;
}

std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> out;
  size_t b = 0;
  while (b <= text.size()) {
    size_t e = text.find('\n', b);
    if (e == std::string::npos) {
      e = text.size();
    }
    out.push_back(text.substr(b, e - b));
    b = e + 1;
  }
  return out;
}

}  // namespace

// docs/proof-reader.md: the check as written, then each undecided line
// rewritten from the reader's claims and checked again. A rewrite is kept
// only when every step of that line checks, no line becomes wrong that was
// not, and fewer steps are left undecided, so the reader can add verified
// steps but never turn a wrong step into a right one.
ProofCheckOut read_proof(const ProofCheckIn& in, ProofCheckIn& used) {
  used = in;
  used.reader = nullptr;
  ProofCheckOut best = check_once(in);
  if (!in.reader || (!best.review && best.verdict == "halmos")) {
    return best;
  }
  ProofCheckIn cur = in;
  cur.reader = nullptr;
  std::vector<std::string> lines = split_lines(in.text);
  std::map<int, LineState> states = line_states(best.report);
  std::vector<int> candidates;
  for (auto& kv : states) {
    // A line with notes ("since $n$ is odd, the square of $n$ leaves
    // remainder $1$ modulo $8$": n, 1 and 8 are bare math) says something
    // the parser did not read.
    bool words = kv.second.notes > 0;
    // Words outside the math ("$n$ is odd so it can have only 1, 3, 5 and
    // 7 remainders ...") may say more than the steps read from it.
    if (!words && kv.first >= 1 && kv.first <= (int)lines.size()) {
      bool in_math = false;
      int letters = 0;
      for (char ch : lines[kv.first - 1]) {
        in_math = ch == '$' ? !in_math : in_math;
        letters += !in_math && isalpha((unsigned char)ch);
      }
      words = letters > 12;  // more than a connector ("so", "then")
    }
    if ((kv.second.open > 0 || words) && !kv.second.fixed && kv.first >= 1 &&
        kv.first <= (int)lines.size()) {
      candidates.push_back(kv.first);
    }
  }
  // A line of words only ("So when squared it has only remainder 1") has
  // no steps at all: it may carry the conclusion.
  for (size_t i = 0; i < lines.size(); i++) {
    int lno = (int)i + 1;
    bool letters = false;
    for (char ch : lines[i]) {
      letters = letters || isalpha((unsigned char)ch);
    }
    if (!states.count(lno) && letters) {
      candidates.push_back(lno);
    }
  }
  std::sort(candidates.begin(), candidates.end());
  int tried = 0, read = 0;
  int doubt_line = 0;    // a line sent to review for a doubtful reading
  std::string rejected;  // JSON objects, comma separated
  for (int lno : candidates) {
    if (tried >= in.reader_lines) {
      break;
    }
    tried++;
    // The previous line goes along as context ("when squared" is about the
    // n of the line before); only the last line is translated.
    std::string context;
    for (int p = lno - 2; p >= 0 && context.empty(); p--) {
      if (lines[p].find_first_not_of(" \t") != std::string::npos) {
        context = lines[p];
      }
    }
    // One sentence at a time ("... divided by 8. So when squared ..."), each
    // with the one before it as context; their claims make the new line.
    std::vector<std::string> sentences;
    {
      const std::string& l = lines[lno - 1];
      std::string cur_s;
      bool in_math = false;
      for (size_t k = 0; k < l.size(); k++) {
        in_math = l[k] == '$' ? !in_math : in_math;
        cur_s += l[k];
        bool end = !in_math && (l[k] == '.' || l[k] == ';') &&
                   (k + 1 == l.size() || l[k + 1] == ' ');
        if (end && cur_s.find_first_not_of(" .;") != std::string::npos) {
          sentences.push_back(cur_s);
          cur_s.clear();
        }
      }
      if (cur_s.find_first_not_of(" .;") != std::string::npos) {
        sentences.push_back(cur_s);
      }
    }

    // Each sentence's claims, with the text they were read from (the
    // sentence and its context), for the faithfulness check below.
    struct Read {
      std::string role, math, text;
    };

    std::vector<Read> reads;
    for (size_t k = 0; k < sentences.size() && k < 4; k++) {
      std::string before = k == 0 ? context : sentences[k - 1];
      std::string ask =
          before.empty() ? sentences[k] : before + "\n" + sentences[k];
      for (auto& c : parse_claims(in.reader(ask, 0))) {
        reads.push_back({c.first, c.second, ask});
      }
    }
    if (reads.empty()) {
      continue;
    }
    auto rewrite = [&](const std::vector<Read>& rs) {
      std::string line;
      for (auto& r : rs) {
        line += (line.empty() ? "" : " ") +
                std::string(r.role == "assume" ? "Assume" : "Then") + " $" +
                r.math + "$.";
      }
      std::vector<std::string> trial_lines = split_lines(cur.text);
      trial_lines[lno - 1] = line;
      ProofCheckIn t = cur;
      t.text.clear();
      for (size_t i = 0; i < trial_lines.size(); i++) {
        t.text += (i ? "\n" : "") + trial_lines[i];
      }
      t.read_lines[lno] = lines[lno - 1];
      return t;
    };
    ProofCheckIn trial = rewrite(reads);
    ProofCheckOut out = check_once(trial);
    // Each claim on its own: kept if it checks; kept if it is false but the
    // model read it faithfully (every number and letter of it is in the
    // text, and a second, differently worded prompt reads the same claim),
    // since it is then the student's own mistake; dropped otherwise.
    std::map<std::string, std::string> status = claim_status(out.report, lno);
    std::map<std::string, std::string> second;  // text -> second reading
    std::vector<Read> keep;
    std::string dropped;  // JSON claims, comma separated
    bool faithful_wrong = false;
    bool doubtful = false;  // a false claim dropped: misread, or a mistake
    for (auto& r : reads) {
      std::string st = status.count(claim_key(r.math))
                           ? status[claim_key(r.math)]
                           : std::string("unchecked");
      bool kept = st == "ok" || st == "note";
      if (st == "wrong" && anchored(r.math, r.text) &&
          relation_named(r.math, r.text)) {
        if (!second.count(r.text)) {
          second[r.text] = in.reader(r.text, 1);
        }
        for (auto& c : parse_claims(second[r.text])) {
          if (claim_key(c.second) == claim_key(r.math)) {
            kept = true;
            faithful_wrong = true;
          }
        }
      }
      if (kept) {
        keep.push_back(r);
      } else {
        doubtful = doubtful || st == "wrong";
        dropped += (dropped.empty() ? "" : ",") + std::string("{\"math\":") +
                   json_quote(r.math) + ",\"status\":" + json_quote(st) + "}";
      }
    }
    auto hint = [&](const std::string& claims) {
      if (claims.empty()) {
        return;
      }
      rejected += (rejected.empty() ? "" : ",") + std::string("{\"line\":") +
                  std::to_string(lno) + ",\"claims\":[" + claims + "]}";
    };
    if (keep.empty()) {
      hint(dropped);
      continue;
    }
    // The reader reads words; it never drops a step of the student's that
    // was not verified. "By minimality $a_(n - 1) = ...$" (a step to
    // review) read as "n > 1" would replace it with a step the student did
    // not make, and fill their gap. Verified steps and notes may go: losing
    // them can only cost.
    bool keeps_formulas = true;
    for (auto& kv : claim_status(best.report, lno)) {
      if (kv.second == "note" || kv.second == "ok" || kv.second == "case") {
        continue;
      }
      bool found = false;
      for (auto& r : keep) {
        found = found || claim_key(r.math) == kv.first;
      }
      keeps_formulas = keeps_formulas && found;
    }
    if (!keeps_formulas) {
      hint(dropped);
      continue;
    }
    if (keep.size() != reads.size()) {
      trial = rewrite(keep);
      out = check_once(trial);
    }
    std::map<std::string, std::string> kept_status =
        claim_status(out.report, lno);
    std::map<int, LineState> after = line_states(out.report);
    // The line: every kept claim checks, or is a faithful false one.
    bool line_ok = after.count(lno) && after[lno].open == 0;
    for (auto& r : keep) {
      const std::string& st = kept_status[claim_key(r.math)];
      line_ok = line_ok && (st == "ok" || st == "note" ||
                            (st == "wrong" && faithful_wrong));
    }
    bool no_new_wrong = true;
    int undecided_before = 0, undecided_after = 0;
    for (auto& a : after) {
      undecided_after += a.second.undecided;
      bool was_fixed = states.count(a.first) && states[a.first].fixed;
      no_new_wrong =
          no_new_wrong && (a.first == lno || !a.second.fixed || was_fixed);
    }
    for (auto& s : states) {
      undecided_before += s.second.undecided;
    }
    // Never below the proof as read so far: the score may only rise (a
    // review counts as below any score), so the reader cannot cost points.
    int s0 = best.review ? -1 : best.score;
    int s1 = out.review ? -1 : out.score;
    bool reached_now = !out.review && out.verdict == "halmos" &&
                       (best.review || best.verdict != "halmos");
    bool progress =
        s1 > s0 || undecided_after < undecided_before || reached_now;
    if (line_ok && (no_new_wrong || faithful_wrong) && s1 >= s0 && progress) {
      cur = trial;
      best = out;
      states = after;
      read++;
      hint(dropped);
      // The rest reaches the goal, but a false claim of the line was not
      // confirmed: the model may have misread it, or the student erred. Not
      // full marks without a person.
      if (doubtful && !best.review && best.verdict == "halmos") {
        best.review = true;
        doubt_line = lno;
      }
    } else {
      // Not kept: every claim of the line, with what the checker said.
      std::string all = rejected_claims(out.report, lno);
      std::string claims = all.size() > 2 ? all.substr(1, all.size() - 2) : "";
      if (!dropped.empty()) {
        claims += (claims.empty() ? "" : ",") + dropped;
      }
      hint(claims);
    }
  }
  // How much the reader read, for the report.
  if (tried > 0 && best.report.size() >= 2 && best.report.back() == '}') {
    best.report.pop_back();
    best.report +=
        ",\"reader\":{\"tried\":" + std::to_string(tried) +
        ",\"read\":" + std::to_string(read) + ",\"rejected\":[" + rejected +
        "]" +
        (doubt_line ? ",\"review_line\":" + std::to_string(doubt_line)
                    : std::string()) +
        "}}";
  }
  used = cur;
  return best;
}

namespace {

// What a step to review most likely is, from the judge's reason: the rule
// of docs/proof-engine.md section 6, what to suggest (accept, reject or
// check) and why.
void hint_of(const std::string& reason, std::string& rule, std::string& suggest,
             std::string& why) {
  auto has = [&](const char* s) {
    return reason.find(s) != std::string::npos;
  };
  if (has("step too large")) {
    rule = "step_too_large";
    suggest = "accept";
    why =
        "the step is true (the judge checked it); it only rewrites more "
        "than the step limit at once";
  } else if (has("assumes something")) {
    rule = "unsupported_assumption";
    suggest = "reject";
    why = "it assumes something the problem does not give";
  } else if (has("contradiction is not shown")) {
    rule = "contradiction_not_shown";
    suggest = "reject";
    why = "the facts after the assumption do not visibly conflict";
  } else if (has("case")) {
    rule = "incomplete_cases";
    suggest = "reject";
    why = "the cases do not cover every value";
  } else {
    rule = "unverified";
    suggest = "check";
    why =
        "no tactic verifies it and no counterexample refutes it: read the "
        "step";
  }
}

std::string outcome_json(const ProofCheckOut& o) {
  return std::string("{\"verdict\":") +
         json_quote(o.review ? "review" : o.verdict) +
         ",\"score\":" + std::to_string(o.review ? 0 : o.score) + "}";
}

// For a proof sent to review: a hint per line to review, and what the
// judge would give if the reviewer accepts those lines, or rejects them,
// so either is one click (docs/proof-engine.md, "Review").
void add_hints(const ProofCheckIn& used, ProofCheckOut& out) {
  JVal v;
  std::string err;
  if (!json_parse(out.report, v, err)) {
    return;
  }
  std::vector<int> lines;
  std::string items;
  const JVal* steps = json_get(v, "steps");
  if (steps && steps->t == J_ARR) {
    for (auto& s : steps->arr) {
      const JVal* line = json_get(s, "line");
      const JVal* status = json_get(s, "status");
      const JVal* reason = json_get(s, "reason");
      int64_t l = 0;
      if (!line || !status || !json_int(*line, l) || status->t != J_STR ||
          status->s != "review" ||
          std::find(lines.begin(), lines.end(), (int)l) != lines.end()) {
        continue;
      }
      std::string rule, suggest, why;
      hint_of(reason && reason->t == J_STR ? reason->s : "", rule, suggest,
              why);
      lines.push_back((int)l);
      items += (items.empty() ? "" : ",") + std::string("{\"line\":") +
               std::to_string(l) + ",\"rule\":" + json_quote(rule) +
               ",\"suggest\":" + json_quote(suggest) +
               ",\"why\":" + json_quote(why) + "}";
    }
  }
  // A reading of the model sent here (proof-reader.md): the rest checks,
  // a false claim of the line was not confirmed.
  const JVal* reader = json_get(v, "reader");
  const JVal* rl = reader ? json_get(*reader, "review_line") : nullptr;
  int64_t doubt = 0;
  if (rl && json_int(*rl, doubt) && doubt > 0) {
    items += (items.empty() ? "" : ",") + std::string("{\"line\":") +
             std::to_string(doubt) +
             ",\"rule\":\"reader_doubt\",\"suggest\":\"check\",\"why\":" +
             json_quote(
                 "the model read a false claim it could not confirm: "
                 "a misreading, or the student's mistake") +
             "}";
  }
  if (items.empty()) {
    return;
  }
  std::string accepted = "null", rejected = "null";
  if (!lines.empty()) {
    ProofCheckIn a = used;
    a.reader = nullptr;
    a.accepted_lines.insert(a.accepted_lines.end(), lines.begin(), lines.end());
    accepted = outcome_json(check_once(a));
    ProofCheckIn r = used;
    r.reader = nullptr;
    r.rejected_lines.insert(r.rejected_lines.end(), lines.begin(), lines.end());
    rejected = outcome_json(check_once(r));
  }
  if (out.report.size() >= 2 && out.report.back() == '}') {
    out.report.pop_back();
    out.report += ",\"hints\":{\"lines\":[" + items +
                  "],\"if_accepted\":" + accepted +
                  ",\"if_rejected\":" + rejected + "}}";
  }
}

}  // namespace

ProofCheckOut proof_check(const ProofCheckIn& in) {
  ProofCheckIn used;
  ProofCheckOut out = read_proof(in, used);
  if (out.review) {
    add_hints(used, out);
  }
  return out;
}

}  // namespace hm
