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

enum TKind { T_NUM, T_IDENT, T_OP, T_END };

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

static bool lex(const std::string& s, std::vector<Tok>& out, ExprErr& err) {
  size_t i = 0, n = s.size();
  while (i < n) {
    char c = s[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      i++;
      continue;
    }
    int pos = (int)i;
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
        c == ')') {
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
  return t.k == T_NUM || t.k == T_IDENT || is_op(t, '(');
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

bool expr_parse(const std::string& src, Expr& e, ExprErr& err) {
  e = Expr();
  err = ExprErr();
  if ((int)src.size() > EXPR_MAX_LEN) {
    err = {EXPR_MAX_LEN, "expression is longer than 4096 characters"};
    return false;
  }
  PS p;
  if (!lex(src, p.t, err)) {
    return false;
  }
  if (p.t.size() == 1) {
    err = {0, "empty expression"};
    return false;
  }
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
    } else {
      err = {peek(p).pos, "unexpected token"};
    }
    return false;
  }
  e.root = r;
  return true;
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
      out = lit_mod(x.text, Q);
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
        s = madd(s, t, Q);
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
        s = mmul(s, t, Q);
      }
      out = s;
      return true;
    }
    case N_SUB: {
      uint64_t a, b;
      if (!ev_exp(c, x.kids[0], a) || !ev_exp(c, x.kids[1], b)) {
        return false;
      }
      out = msub(a, b, Q);
      return true;
    }
    case N_NEG: {
      uint64_t a;
      if (!ev_exp(c, x.kids[0], a)) {
        return false;
      }
      out = msub(0, a, Q);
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
      out = mpow(b, (uint64_t)k, Q);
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
      out = lit_mod(x.text, P);
      if (dot != std::string::npos) {
        out = fmul(out, finv(fpow(10, x.text.size() - dot - 1)));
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
        s = fadd(s, t);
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
        s = fmul(s, t);
      }
      out = s;
      return true;
    }
    case N_SUB: {
      uint64_t a, b;
      if (!ev(c, x.kids[0], a) || !ev(c, x.kids[1], b)) {
        return false;
      }
      out = fsub(a, b);
      return true;
    }
    case N_NEG: {
      uint64_t a;
      if (!ev(c, x.kids[0], a)) {
        return false;
      }
      out = fsub(0, a);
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
      out = fmul(a, finv(b));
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
          out = fpow(b, (uint64_t)k);
          return true;
        }
        if (b == 0) {
          c.degenerate = true;
          out = 0;
          return true;
        }
        out = fpow(finv(b), (uint64_t)(-k));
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
      out = fpow(b, ex);
      return true;
    }
  }
  c.err = "unknown node";
  return false;
}

bool expr_eval(const Expr& e, const std::vector<VarVal>& vals, uint64_t& out,
               bool& degenerate, std::string& err) {
  EC c{&e, &vals, false, ""};
  out = 0;
  bool ok = e.root >= 0 && ev(c, e.root, out);
  if (e.root < 0) {
    c.err = "empty expression";
  }
  degenerate = c.degenerate;
  err = c.err;
  return ok;
}

}  // namespace hm
