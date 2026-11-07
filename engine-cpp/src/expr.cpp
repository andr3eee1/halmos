#include "expr.h"

#include <algorithm>

#include "field.h"

namespace hm {

// Exponent errors, shared by the static check and the evaluator.
static const char kDecimalInExponent[] =
    "decimal numbers are not allowed inside an exponent";
static const char kDivisionInExponent[] =
    "division is not allowed inside a symbolic exponent";
static const char kNestedPowerInExponent[] =
    "nested powers inside an exponent need a non-negative integer literal "
    "exponent";

// T_FUNC: frac. Statement mode only: T_REL (text holds the operator),
// T_OR, T_IN, T_SET (text holds the set name).
enum TKind {
  T_NUM,
  T_IDENT,
  T_OP,
  T_END,
  T_FUNC,
  T_REL,
  T_OR,
  T_IN,
  T_SET,
  T_MOD
};

struct Tok {
  int k;
  std::string text;
  char op;
  int pos;
};

static bool is_alpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_digit(char c) {
  return c >= '0' && c <= '9';
}

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// The run of letters starting at i, if it is a whole word: not followed by a
// digit or '_' (which would make it part of a name like "x2" or "a_b").
static std::string word_at(const std::string& s, size_t i) {
  size_t j = i;
  while (j < s.size() && is_alpha(s[j])) {
    j++;
  }
  if (j < s.size() && (is_digit(s[j]) || s[j] == '_')) {
    return "";
  }
  return s.substr(i, j - i);
}

static size_t skip_space(const std::string& s, size_t i) {
  while (i < s.size() && is_space(s[i])) {
    i++;
  }
  return i;
}

static bool is_set_name(const std::string& w) {
  return w == "RR" || w == "ZZ" || w == "NN" || w == "QQ" || w == "CC";
}

// rel enables the statement tokens (relations, 'or', 'in SET', quotes).
static bool lex(const std::string& s, std::vector<Tok>& out, ExprErr& err,
                bool rel) {
  size_t i = 0, n = s.size();
  while (i < n) {
    char c = s[i];
    if (is_space(c)) {
      i++;
      continue;
    }
    int pos = (int)i;
    if (is_alpha(c)) {
      std::string w = word_at(s, i);
      if (w == "frac" && skip_space(s, i + 4) < n &&
          s[skip_space(s, i + 4)] == '(') {
        out.push_back({T_FUNC, w, 0, pos});
        i += w.size();
        continue;
      }
      if (w == "dot" || w == "times") {
        out.push_back({T_OP, "", '*', pos});
        i += w.size();
        continue;
      }
      if (rel && (w == "equiv" || w == "divides")) {
        out.push_back({T_REL, w == "equiv" ? "equiv" : "|", 0, pos});
        i += w.size();
        continue;
      }
      if (rel && w == "mod") {
        out.push_back({T_MOD, w, 0, pos});
        i += w.size();
        continue;
      }
      if (rel && (w == "or" || w == "sau")) {
        out.push_back({T_OR, w, 0, pos});
        i += w.size();
        continue;
      }
      if (rel && w == "in") {
        size_t j = skip_space(s, i + 2);
        if (j < n && is_set_name(word_at(s, j))) {
          out.push_back({T_IN, w, 0, pos});
          out.push_back({T_SET, word_at(s, j), 0, (int)j});
          i = j + 2;
          continue;
        }
      }
    }
    if (rel && c == '"') {
      size_t j = s.find('"', i + 1);
      if (j == std::string::npos) {
        err = {pos, "unclosed quote"};
        return false;
      }
      std::string w = s.substr(i + 1, j - i - 1);
      size_t a = 0, b = w.size();
      while (a < b && is_space(w[a])) {
        a++;
      }
      while (b > a && is_space(w[b - 1])) {
        b--;
      }
      w = w.substr(a, b - a);
      if (w != "or" && w != "sau") {
        err = {pos, "unexpected text \"" + w + "\" in math"};
        return false;
      }
      out.push_back({T_OR, w, 0, pos});
      i = j + 1;
      continue;
    }
    if (rel && c == '|') {
      out.push_back({T_REL, "|", 0, pos});
      i++;
      continue;
    }
    if (rel && c == '!' && i + 1 < n && s[i + 1] == '|') {
      out.push_back({T_REL, "!|", 0, pos});
      i += 2;
      continue;
    }
    if (rel && (c == '=' || c == '<' || c == '>' || c == '!')) {
      bool eq_next = i + 1 < n && s[i + 1] == '=';
      if (c == '!' && !eq_next) {
        err = {pos, "unexpected character '!'"};
        return false;
      }
      std::string op(1, c);
      if (c != '=' && eq_next) {
        op += '=';
      }
      out.push_back({T_REL, op, 0, pos});
      i += op.size();
      continue;
    }
    if (is_digit(c)) {
      size_t j = i;
      while (j < n && is_digit(s[j])) {
        j++;
      }
      if (j < n && s[j] == '.') {
        if (j + 1 >= n || !is_digit(s[j + 1])) {
          err = {(int)j, "a decimal point must be followed by digits"};
          return false;
        }
        j++;
        while (j < n && is_digit(s[j])) {
          j++;
        }
      }
      out.push_back({T_NUM, s.substr(i, j - i), 0, pos});
      i = j;
      continue;
    }
    if (is_alpha(c)) {
      size_t j = i + 1;
      if (j < n && is_digit(s[j])) {
        while (j < n && is_digit(s[j])) {
          j++;
        }
      } else if (j + 1 < n && s[j] == '_' &&
                 (is_alpha(s[j + 1]) || is_digit(s[j + 1]))) {
        j++;
        while (j < n && (is_alpha(s[j]) || is_digit(s[j]))) {
          j++;
        }
      }
      out.push_back({T_IDENT, s.substr(i, j - i), 0, pos});
      i = j;
      continue;
    }
    if (c == '*' && i + 1 < n && s[i + 1] == '*') {
      out.push_back({T_OP, "", '^', pos});
      i += 2;
      continue;
    }
    if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '(' ||
        c == ')' || c == ',') {
      out.push_back({T_OP, "", c, pos});
      i++;
      continue;
    }
    if ((unsigned char)c >= 0x80) {
      err = {pos, "only ASCII input is accepted"};
      return false;
    }
    err = {pos, std::string("unexpected character '") + c + "'"};
    return false;
  }
  out.push_back({T_END, "", 0, (int)n});
  return true;
}

struct PS {
  std::vector<Tok> t;
  size_t i;
  Expr* e;
  ExprErr* err;
  int depth;
};

static const Tok& peek(PS& p) {
  return p.t[p.i];
}

static bool is_op(const Tok& t, char c) {
  return t.k == T_OP && t.op == c;
}

static int mk(PS& p, int k, const std::string& text, std::vector<int> kids) {
  if ((int)p.e->n.size() >= EXPR_MAX_NODES) {
    if (p.err->msg.empty()) {
      *p.err = {peek(p).pos, "expression is too large"};
    }
    return -1;
  }
  p.e->n.push_back({k, text, std::move(kids)});
  return (int)p.e->n.size() - 1;
}

static bool perr(PS& p, const char* m) {
  if (p.err->msg.empty()) {
    *p.err = {peek(p).pos, m};
  }
  return false;
}

static int p_expr(PS& p);
static int p_unary(PS& p);

static int p_atom(PS& p) {
  const Tok& t = peek(p);
  if (t.k == T_NUM) {
    p.i++;
    return mk(p, N_NUM, t.text, {});
  }
  if (t.k == T_IDENT) {
    p.i++;
    return mk(p, N_VAR, t.text, {});
  }
  if (is_op(t, '(')) {
    p.i++;
    int x = p_expr(p);
    if (x < 0) {
      return -1;
    }
    if (!is_op(peek(p), ')')) {
      perr(p, "expected ')'");
      return -1;
    }
    p.i++;
    return x;
  }
  if (t.k == T_FUNC) {
    // frac(a, b), the only function so far; the lexer guarantees the '('.
    p.i += 2;
    int a = p_expr(p);
    if (a < 0) {
      return -1;
    }
    if (!is_op(peek(p), ',')) {
      perr(p, "frac takes two arguments: frac(a, b)");
      return -1;
    }
    p.i++;
    int b = p_expr(p);
    if (b < 0) {
      return -1;
    }
    if (!is_op(peek(p), ')')) {
      perr(p, "frac takes two arguments: frac(a, b)");
      return -1;
    }
    p.i++;
    return mk(p, N_DIV, "", {a, b});
  }
  if (t.k == T_END) {
    perr(p, "unexpected end of expression");
  } else if (is_op(t, ')')) {
    perr(p, "unmatched ')'");
  } else {
    perr(p, "expected a number, variable or '('");
  }
  return -1;
}

static int p_power(PS& p) {
  int b = p_atom(p);
  if (b < 0) {
    return -1;
  }
  if (is_op(peek(p), '^')) {
    p.i++;
    int x = p_unary(p);
    if (x < 0) {
      return -1;
    }
    return mk(p, N_POW, "", {b, x});
  }
  return b;
}

static int p_unary(PS& p) {
  if (++p.depth > EXPR_MAX_DEPTH) {
    perr(p, "expression is nested too deeply");
    return -1;
  }
  int r;
  if (is_op(peek(p), '-')) {
    p.i++;
    int x = p_unary(p);
    r = x < 0 ? -1 : mk(p, N_NEG, "", {x});
  } else if (is_op(peek(p), '+')) {
    p.i++;
    r = p_unary(p);
  } else {
    r = p_power(p);
  }
  p.depth--;
  return r;
}

static bool starts_atom(const Tok& t) {
  return t.k == T_NUM || t.k == T_IDENT || t.k == T_FUNC || is_op(t, '(');
}

static int p_term(PS& p) {
  int cur = p_unary(p);
  if (cur < 0) {
    return -1;
  }
  bool own_mul = false;
  for (;;) {
    const Tok& t = peek(p);
    char op;
    if (is_op(t, '*') || is_op(t, '/')) {
      op = t.op;
      p.i++;
    } else if (starts_atom(t)) {
      op = '*';
    } else {
      break;
    }
    int x = p_unary(p);
    if (x < 0) {
      return -1;
    }
    if (op == '*') {
      if (own_mul) {
        p.e->n[cur].kids.push_back(x);
      } else {
        cur = mk(p, N_MUL, "", {cur, x});
        own_mul = true;
      }
    } else {
      cur = mk(p, N_DIV, "", {cur, x});
      own_mul = false;
    }
    if (cur < 0) {
      return -1;
    }
  }
  return cur;
}

static int p_expr(PS& p) {
  if (++p.depth > EXPR_MAX_DEPTH) {
    perr(p, "expression is nested too deeply");
    return -1;
  }
  int cur = p_term(p);
  if (cur < 0) {
    return -1;
  }
  bool own_add = false;
  for (;;) {
    const Tok& t = peek(p);
    if (!is_op(t, '+') && !is_op(t, '-')) {
      break;
    }
    char op = t.op;
    p.i++;
    int x = p_term(p);
    if (x < 0) {
      return -1;
    }
    if (op == '+') {
      if (own_add) {
        p.e->n[cur].kids.push_back(x);
      } else {
        cur = mk(p, N_ADD, "", {cur, x});
        own_add = true;
      }
    } else {
      cur = mk(p, N_SUB, "", {cur, x});
      own_add = false;
    }
    if (cur < 0) {
      return -1;
    }
  }
  p.depth--;
  return cur;
}

// Parses a whole token list (ending in T_END) as one expression.
static bool parse_tokens(std::vector<Tok> toks, Expr& e, ExprErr& err) {
  e = Expr();
  if (toks.size() == 1) {
    err = {toks[0].pos, "empty expression"};
    return false;
  }
  PS p;
  p.t = std::move(toks);
  p.i = 0;
  p.e = &e;
  p.err = &err;
  p.depth = 0;
  int r = p_expr(p);
  if (r < 0) {
    return false;
  }
  if (peek(p).k != T_END) {
    if (is_op(peek(p), ')')) {
      err = {peek(p).pos, "unmatched ')'"};
    } else if (is_op(peek(p), ',')) {
      err = {peek(p).pos, "unexpected ','"};
    } else {
      err = {peek(p).pos, "unexpected token"};
    }
    return false;
  }
  e.root = r;
  return true;
}

bool expr_parse(const std::string& src, Expr& e, ExprErr& err) {
  e = Expr();
  err = ExprErr();
  if ((int)src.size() > EXPR_MAX_LEN) {
    err = {EXPR_MAX_LEN, "expression is longer than 4096 characters"};
    return false;
  }
  std::vector<Tok> toks;
  if (!lex(src, toks, err, false)) {
    return false;
  }
  if (toks.size() == 1) {
    err = {0, "empty expression"};
    return false;
  }
  return parse_tokens(std::move(toks), e, err);
}

static void sexpr_rec(const Expr& e, int id, std::string& o) {
  const Node& x = e.n[id];
  if (x.k == N_NUM || x.k == N_VAR) {
    o += x.text;
    return;
  }
  static const char* lab[] = {"", "", "+", "-", "*", "/", "neg", "^"};
  o += '(';
  o += lab[x.k];
  for (int c : x.kids) {
    o += ' ';
    sexpr_rec(e, c, o);
  }
  o += ')';
}

std::string expr_sexpr(const Expr& e) {
  std::string o;
  if (e.root >= 0) {
    sexpr_rec(e, e.root, o);
  }
  return o;
}

std::vector<std::string> expr_vars(const Expr& e) {
  std::vector<std::string> v;
  for (auto& x : e.n) {
    if (x.k == N_VAR) {
      v.push_back(x.text);
    }
  }
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
  return v;
}

// Exact small integer literal (optionally negated), used for b^k with known k.
static bool exact_int(const Expr& e, int id, int64_t& out) {
  const Node& x = e.n[id];
  if (x.k == N_NEG) {
    int64_t v;
    if (!exact_int(e, x.kids[0], v)) {
      return false;
    }
    out = -v;
    return true;
  }
  if (x.k != N_NUM || x.text.find('.') != std::string::npos ||
      x.text.size() > 18) {
    return false;
  }
  out = 0;
  for (char c : x.text) {
    out = out * 10 + (c - '0');
  }
  return true;
}

static bool check_exp_rec(const Expr& e, int id, std::string& err) {
  const Node& x = e.n[id];
  switch (x.k) {
    case N_NUM:
      if (x.text.find('.') != std::string::npos) {
        err = kDecimalInExponent;
        return false;
      }
      return true;
    case N_VAR:
      return true;
    case N_DIV:
      err = kDivisionInExponent;
      return false;
    case N_POW: {
      int64_t k;
      if (!exact_int(e, x.kids[1], k) || k < 0) {
        err = kNestedPowerInExponent;
        return false;
      }
      return check_exp_rec(e, x.kids[0], err);
    }
    default:
      for (int c : x.kids) {
        if (!check_exp_rec(e, c, err)) {
          return false;
        }
      }
      return true;
  }
}

static bool check_rec(const Expr& e, int id, std::string& err) {
  const Node& x = e.n[id];
  if (x.k == N_POW) {
    int64_t k;
    if (!exact_int(e, x.kids[1], k) && !check_exp_rec(e, x.kids[1], err)) {
      return false;
    }
  }
  for (int c : x.kids) {
    if (!check_rec(e, c, err)) {
      return false;
    }
  }
  return true;
}

bool expr_check_exponents(const Expr& e, std::string& err) {
  return e.root < 0 || check_rec(e, e.root, err);
}

struct EC {
  const Expr* e;
  const std::vector<VarVal>* v;
  uint64_t p;  // modulus; exponents live in Z_(p-1)
  bool degenerate;
  std::string err;
};

static const VarVal* lookup(EC& c, const std::string& name) {
  for (auto& x : *c.v) {
    if (x.name == name) {
      return &x;
    }
  }
  c.err = "unbound variable '" + name + "'";
  return nullptr;
}

static uint64_t lit_mod(const std::string& t, uint64_t m) {
  uint64_t r = 0;
  for (char ch : t) {
    if (ch != '.') {
      r = (r * 10 + (uint64_t)(ch - '0')) % m;
    }
  }
  return r;
}

static bool ev_exp(EC& c, int id, uint64_t& out) {
  const Node& x = c.e->n[id];
  switch (x.k) {
    case N_NUM:
      if (x.text.find('.') != std::string::npos) {
        c.err = kDecimalInExponent;
        return false;
      }
      out = lit_mod(x.text, c.p - 1);
      return true;
    case N_VAR: {
      const VarVal* v = lookup(c, x.text);
      if (!v) {
        return false;
      }
      out = v->x;
      return true;
    }
    case N_ADD: {
      uint64_t s = 0, t;
      for (int k : x.kids) {
        if (!ev_exp(c, k, t)) {
          return false;
        }
        s = madd(s, t, c.p - 1);
      }
      out = s;
      return true;
    }
    case N_MUL: {
      uint64_t s = 1, t;
      for (int k : x.kids) {
        if (!ev_exp(c, k, t)) {
          return false;
        }
        s = mmul(s, t, c.p - 1);
      }
      out = s;
      return true;
    }
    case N_SUB: {
      uint64_t a, b;
      if (!ev_exp(c, x.kids[0], a) || !ev_exp(c, x.kids[1], b)) {
        return false;
      }
      out = msub(a, b, c.p - 1);
      return true;
    }
    case N_NEG: {
      uint64_t a;
      if (!ev_exp(c, x.kids[0], a)) {
        return false;
      }
      out = msub(0, a, c.p - 1);
      return true;
    }
    case N_DIV:
      c.err = kDivisionInExponent;
      return false;
    case N_POW: {
      int64_t k;
      if (!exact_int(*c.e, x.kids[1], k) || k < 0) {
        c.err = kNestedPowerInExponent;
        return false;
      }
      uint64_t b;
      if (!ev_exp(c, x.kids[0], b)) {
        return false;
      }
      out = mpow(b, (uint64_t)k, c.p - 1);
      return true;
    }
  }
  c.err = "unknown node";
  return false;
}

static bool ev(EC& c, int id, uint64_t& out) {
  const Node& x = c.e->n[id];
  switch (x.k) {
    case N_NUM: {
      size_t dot = x.text.find('.');
      out = lit_mod(x.text, c.p);
      if (dot != std::string::npos) {
        out = mmul(out, minv(mpow(10, x.text.size() - dot - 1, c.p), c.p), c.p);
      }
      return true;
    }
    case N_VAR: {
      const VarVal* v = lookup(c, x.text);
      if (!v) {
        return false;
      }
      out = v->f;
      return true;
    }
    case N_ADD: {
      uint64_t s = 0, t;
      for (int k : x.kids) {
        if (!ev(c, k, t)) {
          return false;
        }
        s = madd(s, t, c.p);
      }
      out = s;
      return true;
    }
    case N_MUL: {
      uint64_t s = 1, t;
      for (int k : x.kids) {
        if (!ev(c, k, t)) {
          return false;
        }
        s = mmul(s, t, c.p);
      }
      out = s;
      return true;
    }
    case N_SUB: {
      uint64_t a, b;
      if (!ev(c, x.kids[0], a) || !ev(c, x.kids[1], b)) {
        return false;
      }
      out = msub(a, b, c.p);
      return true;
    }
    case N_NEG: {
      uint64_t a;
      if (!ev(c, x.kids[0], a)) {
        return false;
      }
      out = msub(0, a, c.p);
      return true;
    }
    case N_DIV: {
      uint64_t a, b;
      if (!ev(c, x.kids[0], a) || !ev(c, x.kids[1], b)) {
        return false;
      }
      if (b == 0) {
        c.degenerate = true;
        out = 0;
        return true;
      }
      out = mmul(a, minv(b, c.p), c.p);
      return true;
    }
    case N_POW: {
      uint64_t b;
      if (!ev(c, x.kids[0], b)) {
        return false;
      }
      int64_t k;
      if (exact_int(*c.e, x.kids[1], k)) {
        if (k >= 0) {
          out = mpow(b, (uint64_t)k, c.p);
          return true;
        }
        if (b == 0) {
          c.degenerate = true;
          out = 0;
          return true;
        }
        out = mpow(minv(b, c.p), (uint64_t)(-k), c.p);
        return true;
      }
      uint64_t ex;
      if (!ev_exp(c, x.kids[1], ex)) {
        return false;
      }
      // b = 0 with a symbolic exponent: the true integer exponent is unknown
      // (only its residue mod p-1 is), so the point is skipped.
      if (b == 0) {
        c.degenerate = true;
        out = 0;
        return true;
      }
      out = mpow(b, ex, c.p);
      return true;
    }
  }
  c.err = "unknown node";
  return false;
}

bool expr_eval_mod(const Expr& e, const std::vector<VarVal>& vals, uint64_t p,
                   uint64_t& out, bool& degenerate, std::string& err) {
  EC c{&e, &vals, p, false, ""};
  out = 0;
  bool ok = e.root >= 0 && ev(c, e.root, out);
  if (e.root < 0) {
    c.err = "empty expression";
  }
  degenerate = c.degenerate;
  err = c.err;
  return ok;
}

bool expr_eval(const Expr& e, const std::vector<VarVal>& vals, uint64_t& out,
               bool& degenerate, std::string& err) {
  return expr_eval_mod(e, vals, P, out, degenerate, err);
}

// ------------------------------------------------------------- statements

const char* rel_op_text(int op) {
  static const char* t[] = {"=",  "!=",    "<", "<=", ">",
                            ">=", "equiv", "|", "!|"};
  return op >= 0 && op <= R_NDIV ? t[op] : "?";
}

static int rel_op_of(const std::string& s) {
  if (s == "equiv") {
    return R_CONG;
  }
  if (s == "|") {
    return R_DIV;
  }
  if (s == "!|") {
    return R_NDIV;
  }
  if (s == "=") {
    return R_EQ;
  }
  if (s == "!=") {
    return R_NE;
  }
  if (s == "<") {
    return R_LT;
  }
  if (s == "<=") {
    return R_LE;
  }
  if (s == ">") {
    return R_GT;
  }
  return R_GE;
}

// Tokens [b, e) as one expression; end_pos is reported for an empty range.
static bool parse_range(const std::vector<Tok>& t, size_t b, size_t e,
                        int end_pos, Expr& out, ExprErr& err) {
  std::vector<Tok> part(t.begin() + b, t.begin() + e);
  part.push_back({T_END, "", 0, end_pos});
  return parse_tokens(std::move(part), out, err);
}

// x, y, z in RR: names separated by commas, optionally followed by a set.
static bool parse_decl(const std::vector<Tok>& t, Statement& s, ExprErr& err) {
  s = Statement();
  s.kind = S_DECL;
  size_t i = 0;
  for (;;) {
    if (t[i].k != T_IDENT) {
      err = {t[i].pos, "expected a variable name"};
      return false;
    }
    s.vars.push_back(t[i].text);
    i++;
    if (t[i].k == T_OP && t[i].op == ',') {
      i++;
      continue;
    }
    break;
  }
  if (t[i].k == T_IN) {
    s.set = t[i + 1].text;
    i += 2;
  }
  if (t[i].k != T_END) {
    err = {t[i].pos, "expected ',' or 'in' after a variable name"};
    return false;
  }
  return true;
}

bool stmt_parse(const std::string& src, Statement& s, ExprErr& err) {
  s = Statement();
  err = ExprErr();
  if ((int)src.size() > EXPR_MAX_LEN) {
    err = {EXPR_MAX_LEN, "math is longer than 4096 characters"};
    return false;
  }
  std::vector<Tok> t;
  if (!lex(src, t, err, true)) {
    return false;
  }
  if (t.size() == 1) {
    err = {0, "empty math"};
    return false;
  }
  // A congruence ends with its modulus, "(mod m)" or "mod m"; it is cut off
  // here and attached to the congruence chain below.
  Expr modulus;
  bool has_mod = false;
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i].k != T_MOD) {
      continue;
    }
    if (has_mod) {
      err = {t[i].pos, "only one (mod m) per statement"};
      return false;
    }
    size_t end = t.size() - 1;  // T_END
    size_t from = i, to = end;  // tokens [from, to) are removed
    if (i > 0 && t[i - 1].k == T_OP && t[i - 1].op == '(' && end >= 1 &&
        t[end - 1].k == T_OP && t[end - 1].op == ')') {
      from = i - 1;
      if (!parse_range(t, i + 1, end - 1, t[end - 1].pos, modulus, err)) {
        return false;
      }
    } else {
      int depth = 0;
      for (size_t k = 0; k < i; k++) {
        depth += t[k].k == T_OP && t[k].op == '(';
        depth -= t[k].k == T_OP && t[k].op == ')';
      }
      if (depth != 0) {
        err = {t[i].pos, "write the modulus at the end: a equiv b (mod m)"};
        return false;
      }
      if (!parse_range(t, i + 1, end, t[end].pos, modulus, err)) {
        return false;
      }
    }
    if (from == 0) {
      err = {t[i].pos, "missing congruence before 'mod'"};
      return false;
    }
    t.erase(t.begin() + from, t.begin() + to);
    has_mod = true;
    break;
  }
  // Top-level structure: commas and 'in' make a declaration; 'or' and
  // relations make a chain. Parentheses hide both.
  bool has_rel = false, has_or = false, has_comma = false, has_in = false;
  int depth = 0;
  for (auto& k : t) {
    if (k.k == T_OP && k.op == '(') {
      depth++;
    } else if (k.k == T_OP && k.op == ')') {
      depth--;
    } else if (depth == 0) {
      has_rel |= k.k == T_REL;
      has_or |= k.k == T_OR;
      has_comma |= k.k == T_OP && k.op == ',';
      has_in |= k.k == T_IN;
    }
  }
  if (has_mod && !has_rel) {
    err = {0, "(mod m) only follows a congruence (equiv)"};
    return false;
  }
  if ((has_comma || has_in) && !has_rel && !has_or) {
    return parse_decl(t, s, err);
  }
  if (!has_rel && !has_or) {
    s.kind = S_EXPR;
    return parse_tokens(std::move(t), s.expr, err);
  }
  if (has_in) {
    for (auto& k : t) {
      if (k.k == T_IN) {
        err = {k.pos, "'in' cannot be combined with a relation"};
        return false;
      }
    }
  }
  s.kind = S_CHAIN;
  s.any.push_back(Chain());
  size_t start = 0;
  depth = 0;
  for (size_t i = 0; i < t.size(); i++) {
    const Tok& k = t[i];
    if (k.k == T_OP && k.op == '(') {
      depth++;
      continue;
    }
    if (k.k == T_OP && k.op == ')') {
      depth--;
      continue;
    }
    bool split = k.k == T_END || (depth == 0 && (k.k == T_REL || k.k == T_OR));
    if (!split) {
      continue;
    }
    Chain& c = s.any.back();
    Expr term;
    if (start == i) {
      if (k.k == T_END) {
        err = {k.pos, "missing expression after '" + t[i - 1].text + "'"};
      } else {
        err = {k.pos, "missing expression before '" + k.text + "'"};
      }
      return false;
    }
    if (!parse_range(t, start, i, k.pos, term, err)) {
      return false;
    }
    c.terms.push_back(std::move(term));
    c.term_pos.push_back(t[start].pos);
    if (k.k == T_REL) {
      c.ops.push_back(rel_op_of(k.text));
    } else {
      if (c.ops.empty()) {
        err = {t[start].pos, "each side of '" +
                                 std::string(k.k == T_OR ? k.text : "or") +
                                 "' must be a relation, such as x = 2"};
        return false;
      }
      if (k.k == T_OR) {
        s.any.push_back(Chain());
      }
    }
    start = i + 1;
  }
  // Congruences need their modulus, and only congruences take one.
  // Divisibility relates exactly two expressions.
  bool any_cong = false;
  for (auto& c : s.any) {
    for (int op : c.ops) {
      any_cong |= op == R_CONG;
      if ((op == R_DIV || op == R_NDIV) && c.ops.size() != 1) {
        err = {
            c.term_pos[0],
            "a divisibility claim relates two expressions, such as 3 | n^3 - n"};
        return false;
      }
    }
  }
  if (any_cong && !has_mod) {
    err = {(int)src.size(),
           "a congruence needs its modulus: a equiv b (mod m)"};
    return false;
  }
  if (has_mod && !any_cong) {
    err = {0, "(mod m) only follows a congruence (equiv)"};
    return false;
  }
  if (has_mod && s.any.size() > 1) {
    err = {0, "a congruence cannot be part of an \"or\""};
    return false;
  }
  if (has_mod) {
    s.any[0].has_mod = true;
    s.any[0].modulus = std::move(modulus);
  }
  return true;
}

std::vector<RelAtom> chain_links(const Chain& c) {
  std::vector<RelAtom> v;
  for (size_t i = 0; i < c.ops.size(); i++) {
    v.push_back({(int)i, (int)i + 1, c.ops[i]});
  }
  return v;
}

bool chain_closure(const Chain& c, RelAtom& out) {
  if (c.terms.size() < 3) {
    return false;
  }
  bool up = false, down = false, strict = false, cong = false;
  for (int op : c.ops) {
    switch (op) {
      case R_EQ:
        break;
      case R_CONG:
        cong = true;
        break;
      case R_NE:
      case R_DIV:
      case R_NDIV:
        return false;
      case R_LT:
        up = true;
        strict = true;
        break;
      case R_LE:
        up = true;
        break;
      case R_GT:
        down = true;
        strict = true;
        break;
      case R_GE:
        down = true;
        break;
    }
  }
  if ((up && down) || (cong && (up || down))) {
    return false;
  }
  int op = cong ? R_CONG : R_EQ;
  if (up) {
    op = strict ? R_LT : R_LE;
  } else if (down) {
    op = strict ? R_GT : R_GE;
  }
  out = {0, (int)c.terms.size() - 1, op};
  return true;
}

}  // namespace hm
