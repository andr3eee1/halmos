#include "expr.h"

#include <algorithm>

#include "field.h"
#include "geometry.h"

namespace hm {

// Exponent errors, shared by the static check and the evaluator.
static const char kDecimalInExponent[] =
    "decimal numbers are not allowed inside an exponent";
static const char kDivisionInExponent[] =
    "division is not allowed inside a symbolic exponent";
static const char kNestedPowerInExponent[] =
    "nested powers inside an exponent need a non-negative integer literal "
    "exponent";
static const char kCallInExponent[] =
    "functions, roots and sums are not allowed inside a symbolic exponent";

// T_FUNC: frac, sqrt, root, gcd, lcm, abs, binom. T_BIG: sum_ or prod_ (the
// index and the lower bound follow as tokens). T_DOTS: an ellipsis.
// Statement mode only: T_REL (text holds the operator), T_OR, T_IN (text
// "in" or "notin"), T_SET (text holds the set name).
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
  T_MOD,
  T_BIG,
  T_DOTS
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

static std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && is_space(s[a])) {
    a++;
  }
  while (b > a && is_space(s[b - 1])) {
    b--;
  }
  return s.substr(a, b - a);
}

static bool is_set_name(const std::string& w) {
  return w == "RR" || w == "ZZ" || w == "NN" || w == "QQ" || w == "CC" ||
         w == "PP";
}

// sin, cos, tan (tg), cot (ctg), sec, csc (cosec): written with or without
// parentheses ("sin x", "sin 2x"), and with a power ("sin^2 x").
static bool is_trig_word(const std::string& w) {
  return w == "sin" || w == "cos" || w == "tan" || w == "tg" || w == "cot" ||
         w == "ctg" || w == "sec" || w == "csc" || w == "cosec";
}

static std::string trig_name(const std::string& w) {
  if (w == "tg") {
    return "tan";
  }
  if (w == "ctg") {
    return "cot";
  }
  if (w == "cosec") {
    return "csc";
  }
  return w;
}

// ln, lg (base 10), log (natural; log_b for base b) and exp, written with
// or without parentheses.
static bool is_log_word(const std::string& w) {
  return w == "ln" || w == "lg" || w == "log" || w == "exp";
}

// conj(z), and Typst's overline(z) and bar(z): the complex conjugate.
static bool is_conj_word(const std::string& w) {
  return w == "conj" || w == "overline" || w == "bar";
}

static bool is_func_word(const std::string& w) {
  return w == "frac" || w == "sqrt" || w == "root" || w == "gcd" ||
         w == "lcm" || w == "abs" || w == "binom" || w == "pi" ||
         w == "floor" || w == "ceil" || w == "max" || w == "min" ||
         w == "phi" || is_trig_word(w) || is_log_word(w) || is_conj_word(w);
}

static bool declared(const ParseOpts* o, const std::string& name) {
  if (!o) {
    return false;
  }
  for (auto& f : o->funcs) {
    if (f == name) {
      return true;
    }
  }
  return false;
}

static bool is_name(const std::string& v) {
  if (v.empty() || !is_alpha(v[0])) {
    return false;
  }
  if (v.size() == 1) {
    return true;
  }
  bool digits = true;
  for (size_t i = 1; i < v.size(); i++) {
    digits = digits && is_digit(v[i]);
  }
  if (digits) {
    return true;
  }
  if (v[1] != '_' || v.size() < 3) {
    return false;
  }
  for (size_t i = 2; i < v.size(); i++) {
    if (!is_alpha(v[i]) && !is_digit(v[i])) {
      return false;
    }
  }
  return true;
}

// rel enables the statement tokens (relations, 'or', 'in SET', quotes).
// Positions are offsets in s plus base (s may be a slice of the input).
static bool lex(const std::string& s, std::vector<Tok>& out, ExprErr& err,
                bool rel, const ParseOpts* opts, int base = 0) {
  size_t i = 0, n = s.size();
  while (i < n) {
    char c = s[i];
    if (is_space(c)) {
      i++;
      continue;
    }
    int pos = (int)i + base;
    if (is_alpha(c)) {
      // sum_(i = 1)^n ...: the subscript is lexed here, since '=' inside it
      // is not a relation.
      bool sum = s.compare(i, 4, "sum_") == 0;
      if (sum || s.compare(i, 5, "prod_") == 0) {
        size_t j = i + (sum ? 4 : 5);
        if (j >= n || s[j] != '(') {
          err = {pos, "write a sum as sum_(i=1)^n ..."};
          return false;
        }
        int depth = 0;
        size_t k = j;
        for (; k < n; k++) {
          if (s[k] == '(') {
            depth++;
          } else if (s[k] == ')' && --depth == 0) {
            break;
          }
        }
        if (k >= n) {
          err = {(int)j + base, "unclosed '(' in the subscript"};
          return false;
        }
        std::string sub = s.substr(j + 1, k - j - 1);
        size_t eq = sub.find('=');
        std::string var =
            eq == std::string::npos ? "" : trim(sub.substr(0, eq));
        if (!is_name(var)) {
          err = {(int)j + base,
                 "the subscript names the index: sum_(i=1)^n ..."};
          return false;
        }
        out.push_back({T_BIG, sum ? "sum" : "prod", 0, pos});
        out.push_back({T_IDENT, var, 0, (int)j + 1 + base});
        out.push_back({T_OP, "", '(', (int)j + base});
        std::vector<Tok> low;
        if (!lex(sub.substr(eq + 1), low, err, false, opts,
                 base + (int)(j + 2 + eq))) {
          return false;
        }
        low.pop_back();  // T_END
        if (low.empty()) {
          err = {(int)k + base, "missing lower bound in the subscript"};
          return false;
        }
        out.insert(out.end(), low.begin(), low.end());
        out.push_back({T_OP, "", ')', (int)k + base});
        i = k + 1;
        continue;
      }
      // log_2 x, log_(a)(b): a logarithm with its base as a subscript.
      if (s.compare(i, 4, "log_") == 0 && i + 4 < n) {
        out.push_back({T_FUNC, "log_", 0, pos});
        out.push_back({T_OP, "", '_', pos + 3});
        i += 4;
        continue;
      }
      std::string w = word_at(s, i);
      size_t after = skip_space(s, i + w.size());
      if (!w.empty() && is_func_word(w) &&
          ((after < n && s[after] == '(') || w == "sqrt" || w == "pi" ||
           is_trig_word(w) || is_log_word(w) || is_conj_word(w))) {
        out.push_back({T_FUNC, w, 0, pos});
        i += w.size();
        continue;
      }
      if (opts && (opts->geometry || opts->geometry_funcs) &&
          geo_arity(w) > 0 && after < n && s[after] == '(') {
        out.push_back({T_FUNC, w, 0, pos});
        i += w.size();
        continue;
      }
      if (w == "dot" || w == "times") {
        out.push_back({T_OP, "", '*', pos});
        i += w.size();
        continue;
      }
      if (w == "dots" || w == "cdots" || w == "ldots") {
        out.push_back({T_DOTS, "", 0, pos});
        i += w.size();
        // Typst's dots.c, dots.h
        if (i + 1 < n && s[i] == '.' && is_alpha(s[i + 1])) {
          i += 2;
        }
        continue;
      }
      if (rel && (w == "equiv" || w == "divides")) {
        out.push_back({T_REL, w == "equiv" ? "equiv" : "|", 0, pos});
        i += w.size();
        continue;
      }
      if (rel && w == "nequiv") {
        out.push_back({T_REL, "!equiv", 0, pos});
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
      if (rel && (w == "in" || w == "notin")) {
        size_t j = skip_space(s, i + w.size());
        if (j < n && is_set_name(word_at(s, j))) {
          out.push_back({T_IN, w, 0, pos});
          out.push_back({T_SET, word_at(s, j), 0, (int)j + base});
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
      std::string w = trim(s.substr(i + 1, j - i - 1));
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
    if (c == '!' && !(i + 1 < n && s[i + 1] == '=')) {
      out.push_back({T_OP, "", '!', pos});  // factorial
      i++;
      continue;
    }
    if (rel && (c == '=' || c == '<' || c == '>' || c == '!')) {
      bool eq_next = i + 1 < n && s[i + 1] == '=';
      std::string op(1, c);
      if (c != '=' && eq_next) {
        op += '=';
      }
      out.push_back({T_REL, op, 0, pos});
      i += op.size();
      continue;
    }
    if (c == '.' && s.compare(i, 3, "...") == 0) {
      out.push_back({T_DOTS, "", 0, pos});
      while (i < n && s[i] == '.') {
        i++;
      }
      continue;
    }
    if (is_digit(c)) {
      size_t j = i;
      while (j < n && is_digit(s[j])) {
        j++;
      }
      if (j < n && s[j] == '.' && s.compare(j, 3, "...") != 0) {
        if (j + 1 >= n || !is_digit(s[j + 1])) {
          err = {(int)j + base, "a decimal point must be followed by digits"};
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
      // A declared sequence: a_n, a_(n+1).
      if (declared(opts, std::string(1, c)) && i + 1 < n && s[i + 1] == '_') {
        out.push_back({T_IDENT, std::string(1, c), 0, pos});
        out.push_back({T_OP, "", '_', pos + 1});
        i += 2;
        continue;
      }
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
  out.push_back({T_END, "", 0, (int)n + base});
  return true;
}

// ------------------------------------------------------------- hashing

static uint64_t mix64(uint64_t x) {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

static uint64_t hcomb(uint64_t h, uint64_t v) {
  return mix64(h ^ mix64(v + 0x632be59bd9b4e019ULL));
}

static uint64_t hstr(const std::string& s) {
  uint64_t h = 1469598103934665603ULL;
  for (char c : s) {
    h ^= (unsigned char)c;
    h *= 1099511628211ULL;
  }
  return h;
}

// ------------------------------------------------------------- the parser

struct PS {
  std::vector<Tok> t;
  size_t i;
  Expr* e;
  ExprErr* err;
  int depth;
  const ParseOpts* opts;
};

static const Tok& peek(PS& p) {
  return p.t[p.i];
}

static const Tok& peek_at(PS& p, size_t k) {
  return p.t[std::min(p.i + k, p.t.size() - 1)];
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
  for (int x : kids) {
    if (x < 0) {
      return -1;
    }
  }
  p.e->n.push_back({k, text, std::move(kids)});
  return (int)p.e->n.size() - 1;
}

static bool perr(PS& p, const std::string& m) {
  if (p.err->msg.empty()) {
    *p.err = {peek(p).pos, m};
  }
  return false;
}

// A copy of the subtree at id, inside the same expression.
static int dup(PS& p, int id) {
  Node x = p.e->n[id];
  std::vector<int> kids;
  for (int k : x.kids) {
    int c = dup(p, k);
    if (c < 0) {
      return -1;
    }
    kids.push_back(c);
  }
  return mk(p, x.k, x.text, kids);
}

static int mk_int(PS& p, int64_t v) {
  int x = mk(p, N_NUM, std::to_string(v < 0 ? -v : v), {});
  return v < 0 ? mk(p, N_NEG, "", {x}) : x;
}

// n! = prod_(i=1)^n i.
static int factorial(PS& p, int x) {
  int one = mk(p, N_NUM, "1", {});
  int idx = mk(p, N_VAR, "#f", {});
  return mk(p, N_PROD, "#f", {one, x, idx});
}

static int p_expr(PS& p);
static int p_term(PS& p);
static int p_unary(PS& p);
static int p_atom(PS& p);

// '(' expr (',' expr)* ')'
static bool p_args(PS& p, std::vector<int>& args) {
  p.i++;  // '('
  for (;;) {
    int a = p_expr(p);
    if (a < 0) {
      return false;
    }
    args.push_back(a);
    if (is_op(peek(p), ',')) {
      p.i++;
      continue;
    }
    break;
  }
  if (!is_op(peek(p), ')')) {
    return perr(p, "expected ')'");
  }
  p.i++;
  return true;
}

// The argument of a function written like sin x: parenthesized, or the next
// term up to the next function or operator ("sin 2x cos x").
static int p_fn_arg(PS& p, const std::string& name) {
  if (is_op(peek(p), '(')) {
    std::vector<int> args;
    if (!p_args(p, args)) {
      return -1;
    }
    if (args.size() != 1) {
      if (p.i > 0 && is_op(p.t[p.i - 1], ')')) {
        p.i--;
      }
      perr(p, name + " takes one argument");
      return -1;
    }
    return args[0];
  }
  int arg = p_atom(p);
  if (arg < 0) {
    return -1;
  }
  while (peek(p).k == T_IDENT || peek(p).k == T_NUM) {
    int next = p_atom(p);
    if (next < 0) {
      return -1;
    }
    arg = mk(p, N_MUL, "", {arg, next});
  }
  return arg;
}

// ln x, lg x, log x, log_b x, exp x. Stored as ln(x), log(b, x), exp(x):
// lg is log(10, x), and log without a base is the natural logarithm.
static int p_log(PS& p, const std::string& name) {
  int base = -1;
  if (name == "log_") {
    p.i++;  // '_'
    base = p_atom(p);
    if (base < 0) {
      return -1;
    }
  } else if (name == "lg") {
    base = mk(p, N_NUM, "10", {});
  }
  int power = -1;
  if (is_op(peek(p), '^')) {
    p.i++;
    power = p_atom(p);
    if (power < 0) {
      return -1;
    }
  }
  int arg = p_fn_arg(p, name == "log_" ? "log" : name);
  if (arg < 0) {
    return -1;
  }
  int node = name == "exp" ? mk(p, N_CALL, "exp", {arg})
             : base >= 0   ? mk(p, N_CALL, "log", {base, arg})
                           : mk(p, N_CALL, "ln", {arg});
  return power < 0 ? node : mk(p, N_POW, "", {node, power});
}

// sin x, sin(2x), sin 2x, sin^2 x: the function of the next term, up to the
// next function or operator.
static int p_trig(PS& p, const std::string& name) {
  int power = -1;
  if (is_op(peek(p), '^')) {
    p.i++;
    power = p_atom(p);
    if (power < 0) {
      return -1;
    }
  }
  int arg;
  if (is_op(peek(p), '(')) {
    std::vector<int> args;
    if (!p_args(p, args)) {
      return -1;
    }
    if (args.size() != 1) {
      if (p.i > 0 && is_op(p.t[p.i - 1], ')')) {
        p.i--;
      }
      perr(p, name + " takes one argument");
      return -1;
    }
    arg = args[0];
  } else {
    arg = p_atom(p);
    if (arg < 0) {
      return -1;
    }
    while (peek(p).k == T_IDENT || peek(p).k == T_NUM) {
      int next = p_atom(p);
      if (next < 0) {
        return -1;
      }
      arg = mk(p, N_MUL, "", {arg, next});
    }
  }
  int node = mk(p, N_CALL, trig_name(name), {arg});
  return power < 0 ? node : mk(p, N_POW, "", {node, power});
}

static int p_call(PS& p) {
  std::string name = peek(p).text;
  p.i++;
  if (name == "pi") {
    return mk(p, N_CALL, "pi", {});
  }
  if (is_trig_word(name)) {
    return p_trig(p, name);
  }
  if (is_log_word(name) || name == "log_") {
    return p_log(p, name);
  }
  if (is_conj_word(name)) {
    int arg = p_fn_arg(p, name);
    return arg < 0 ? -1 : mk(p, N_CALL, "conj", {arg});
  }
  std::vector<int> args;
  if (is_op(peek(p), '(')) {
    if (!p_args(p, args)) {
      return -1;
    }
  } else {
    // sqrt 2: the root of the next atom.
    int a = p_atom(p);
    if (a < 0) {
      return -1;
    }
    args.push_back(a);
  }
  if (name == "phi") {
    // Euler's totient of a number: phi(10) = 4.
    const Node* a = args.size() == 1 ? &p.e->n[args[0]] : nullptr;
    int64_t n = 0;
    bool num = a && a->k == N_NUM && a->text.size() <= 12 &&
               a->text.find('.') == std::string::npos;
    if (num) {
      n = std::stoll(a->text);
    }
    if (!num || n < 1) {
      if (p.i > 0 && is_op(p.t[p.i - 1], ')')) {
        p.i--;
      }
      perr(p, "phi(n), Euler's totient, is known for a positive number n");
      return -1;
    }
    int64_t r = n, m = n;
    for (int64_t q = 2; q * q <= m; q++) {
      if (m % q == 0) {
        while (m % q == 0) {
          m /= q;
        }
        r -= r / q;
      }
    }
    if (m > 1) {
      r -= r / m;
    }
    return mk_int(p, r);
  }
  if (geo_arity(name) > 0) {
    if ((int)args.size() != geo_arity(name)) {
      if (p.i > 0 && is_op(p.t[p.i - 1], ')')) {
        p.i--;
      }
      perr(p, name + " takes " + std::to_string(geo_arity(name)) + " points");
      return -1;
    }
    return mk(p, N_CALL, name, args);
  }
  size_t want =
      name == "sqrt" || name == "abs" || name == "floor" || name == "ceil" ? 1
                                                                           : 2;
  bool many = name == "gcd" || name == "lcm" || name == "max" || name == "min";
  if (many ? args.size() < 2 : args.size() != want) {
    // Reported at the closing parenthesis.
    if (p.i > 0 && is_op(p.t[p.i - 1], ')')) {
      p.i--;
    }
    perr(p, name + (want == 1 ? " takes one argument"
                              : (many ? " takes at least two arguments"
                                      : " takes two arguments")));
    return -1;
  }
  if (name == "frac") {
    return mk(p, N_DIV, "", {args[0], args[1]});
  }
  if (name == "max" || name == "min") {
    // max(a, b) = (a + b + |a - b|) / 2, min(a, b) = (a + b - |a - b|) / 2:
    // every check that knows |x| knows them. More arguments fold.
    int acc = args[0];
    for (size_t i = 1; i < args.size(); i++) {
      int a2 = dup(p, acc), b2 = dup(p, args[i]);
      int sum = mk(p, N_ADD, "", {acc, args[i]});
      int gap = mk(p, N_CALL, "abs", {mk(p, N_SUB, "", {a2, b2})});
      int top = mk(p, name == "max" ? N_ADD : N_SUB, "", {sum, gap});
      acc = mk(p, N_DIV, "", {top, mk(p, N_NUM, "2", {})});
    }
    return acc;
  }
  if (name == "binom") {
    // binom(n, k) = n! / (k! (n - k)!)
    int n2 = dup(p, args[0]), k2 = dup(p, args[1]);
    int diff = mk(p, N_SUB, "", {n2, k2});
    int den = mk(p, N_MUL, "", {factorial(p, args[1]), factorial(p, diff)});
    return mk(p, N_DIV, "", {factorial(p, args[0]), den});
  }
  return mk(p, N_CALL, name, args);
}

static int p_big(PS& p) {
  bool sum = peek(p).text == "sum";
  p.i++;
  std::string var = peek(p).text;
  p.i += 2;  // the index and '('
  int lo = p_expr(p);
  if (lo < 0) {
    return -1;
  }
  if (!is_op(peek(p), ')')) {
    perr(p, "expected ')'");
    return -1;
  }
  p.i++;
  if (!is_op(peek(p), '^')) {
    perr(p, "a sum needs an upper bound: sum_(i=1)^n ...");
    return -1;
  }
  p.i++;
  int hi = p_atom(p);
  if (hi < 0) {
    return -1;
  }
  int body = p_term(p);
  if (body < 0) {
    return -1;
  }
  return mk(p, sum ? N_SUM : N_PROD, var, {lo, hi, body});
}

static int p_atom(PS& p) {
  const Tok& t = peek(p);
  if (t.k == T_NUM) {
    p.i++;
    return mk(p, N_NUM, t.text, {});
  }
  if (t.k == T_IDENT) {
    p.i++;
    if (declared(p.opts, t.text)) {
      if (is_op(peek(p), '(')) {
        std::vector<int> args;
        if (!p_args(p, args)) {
          return -1;
        }
        return mk(p, N_CALL, t.text, args);
      }
      if (is_op(peek(p), '_')) {
        p.i++;
        int a = p_atom(p);
        return a < 0 ? -1 : mk(p, N_CALL, t.text, {a});
      }
    }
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
    return p_call(p);
  }
  if (t.k == T_BIG) {
    return p_big(p);
  }
  if (t.k == T_END) {
    perr(p, "unexpected end of expression");
  } else if (is_op(t, ')')) {
    perr(p, "unmatched ')'");
  } else if (t.k == T_DOTS) {
    perr(p, "an ellipsis goes between terms: 1 + 2 + ... + n");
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
  while (is_op(peek(p), '!')) {
    p.i++;
    b = factorial(p, b);
    if (b < 0) {
      return -1;
    }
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
  return t.k == T_NUM || t.k == T_IDENT || t.k == T_FUNC || t.k == T_BIG ||
         is_op(t, '(');
}

// ----------------------------------------------------------- ellipses

static bool ev_node(const Expr& e, int id, const std::vector<VarVal>& vals,
                    uint64_t p, uint64_t& out, bool& deg);

// Values of the free variables used to compare the terms of an ellipsis.
static std::vector<VarVal> fixed_point(const std::set<std::string>& vars,
                                       int which) {
  std::vector<VarVal> v;
  for (auto& name : vars) {
    uint64_t h = hcomb(hstr(name), 0x7f4a7c15 + which);
    v.push_back({name, h % P, h % (P - 1)});
  }
  return v;
}

static void set_val(std::vector<VarVal>& v, const std::string& name,
                    int64_t x) {
  for (auto& vv : v) {
    if (vv.name == name) {
      vv.f = mred(x, P);
      vv.x = mred(x, P - 1);
      return;
    }
  }
  v.push_back({name, mred(x, P), mred(x, P - 1)});
}

// t1 + t2 + ... + L (or a product): the summand is L with one of its
// variables replaced by the index, or the index itself running up to L.
static int ellipsis(PS& p, const std::vector<int>& items, int L, bool prod) {
  std::set<std::string> vars;
  for (int it : items) {
    expr_free_vars(*p.e, it, vars);
  }
  std::set<std::string> lv;
  expr_free_vars(*p.e, L, lv);
  vars.insert(lv.begin(), lv.end());
  std::vector<std::string> cands(lv.begin(), lv.end());
  cands.push_back("");  // the index itself, up to L
  for (auto& u : cands) {
    for (int64_t j0 = -2; j0 <= 20; j0++) {
      bool ok = true;
      for (int which = 0; which < 2 && ok; which++) {
        std::vector<VarVal> v = fixed_point(vars, which);
        for (size_t i = 0; i < items.size() && ok; i++) {
          uint64_t a, b;
          bool d1 = false, d2 = false;
          if (!ev_node(*p.e, items[i], v, P, a, d1)) {
            ok = false;
            break;
          }
          if (u.empty()) {
            b = mred(j0 + (int64_t)i, P);
          } else {
            std::vector<VarVal> w = v;
            set_val(w, u, j0 + (int64_t)i);
            if (!ev_node(*p.e, L, w, P, b, d2)) {
              ok = false;
              break;
            }
          }
          ok = !d1 && !d2 && a == b;
        }
      }
      if (!ok) {
        continue;
      }
      int lo = mk_int(p, j0);
      if (u.empty()) {
        int idx = mk(p, N_VAR, "#k", {});
        return mk(p, prod ? N_PROD : N_SUM, "#k", {lo, L, idx});
      }
      // L becomes the summand: u turns into the index.
      std::vector<int> stack{L};
      while (!stack.empty()) {
        int id = stack.back();
        stack.pop_back();
        Node& x = p.e->n[id];
        if (x.k == N_VAR && x.text == u) {
          x.text = "#k";
        }
        if ((x.k == N_SUM || x.k == N_PROD) && x.text == u) {
          stack.push_back(x.kids[0]);
          stack.push_back(x.kids[1]);
          continue;
        }
        for (int k : x.kids) {
          stack.push_back(k);
        }
      }
      int hi = mk(p, N_VAR, u, {});
      return mk(p, prod ? N_PROD : N_SUM, "#k", {lo, hi, L});
    }
  }
  perr(p,
       "cannot tell the pattern of this ellipsis; write it as "
       "sum_(i=1)^n ...");
  return -1;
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
    if (is_op(t, '*') && peek_at(p, 1).k == T_DOTS) {
      // a * b * ... * z
      if (!is_op(peek_at(p, 2), '*')) {
        perr(p, "write the ellipsis between factors: 1 * 2 * ... * n");
        return -1;
      }
      p.i += 3;
      int L = p_unary(p);
      if (L < 0) {
        return -1;
      }
      std::vector<int> items =
          own_mul ? p.e->n[cur].kids : std::vector<int>{cur};
      cur = ellipsis(p, items, L, true);
      if (cur < 0) {
        return -1;
      }
      own_mul = false;
      continue;
    }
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
    if (is_op(t, '+') && peek_at(p, 1).k == T_DOTS) {
      // 1 + 2 + ... + n
      if (!is_op(peek_at(p, 2), '+')) {
        perr(p, "write the ellipsis between terms: 1 + 2 + ... + n");
        return -1;
      }
      p.i += 3;
      int L = p_term(p);
      if (L < 0) {
        return -1;
      }
      std::vector<int> items =
          own_add ? p.e->n[cur].kids : std::vector<int>{cur};
      cur = ellipsis(p, items, L, false);
      if (cur < 0) {
        return -1;
      }
      own_add = false;
      continue;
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
static bool parse_tokens(std::vector<Tok> toks, Expr& e, ExprErr& err,
                         const ParseOpts* opts) {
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
  p.opts = opts;
  int r = p_expr(p);
  if (r < 0) {
    if (err.msg.empty()) {
      err = {peek(p).pos, "expression is too large"};
    }
    return false;
  }
  if (peek(p).k != T_END) {
    if (is_op(peek(p), ')')) {
      err = {peek(p).pos, "unmatched ')'"};
    } else if (is_op(peek(p), ',')) {
      err = {peek(p).pos, "unexpected ','"};
    } else if (peek(p).k == T_DOTS) {
      err = {peek(p).pos, "an ellipsis goes between terms: 1 + 2 + ... + n"};
    } else {
      err = {peek(p).pos, "unexpected token"};
    }
    return false;
  }
  e.root = r;
  return true;
}

bool expr_parse(const std::string& src, Expr& e, ExprErr& err,
                const ParseOpts* opts) {
  e = Expr();
  err = ExprErr();
  if ((int)src.size() > EXPR_MAX_LEN) {
    err = {EXPR_MAX_LEN, "expression is longer than 4096 characters"};
    return false;
  }
  std::vector<Tok> toks;
  if (!lex(src, toks, err, false, opts)) {
    return false;
  }
  if (toks.size() == 1) {
    err = {0, "empty expression"};
    return false;
  }
  return parse_tokens(std::move(toks), e, err, opts);
}

// ------------------------------------------------------------ tree helpers

static const char* kind_label(const Node& x) {
  static const char* lab[] = {"", "", "+", "-", "*", "/", "neg", "^"};
  if (x.k == N_SUM) {
    return "sum";
  }
  if (x.k == N_PROD) {
    return "prod";
  }
  if (x.k == N_CALL) {
    return x.text.c_str();
  }
  return lab[x.k];
}

static void sexpr_rec(const Expr& e, int id, std::string& o) {
  const Node& x = e.n[id];
  if (x.k == N_NUM || x.k == N_VAR) {
    o += x.text;
    return;
  }
  o += '(';
  o += kind_label(x);
  if (x.k == N_SUM || x.k == N_PROD) {
    o += ' ';
    o += x.text;
  }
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

void expr_free_vars(const Expr& e, int id, std::set<std::string>& out) {
  const Node& x = e.n[id];
  if (x.k == N_VAR) {
    out.insert(x.text);
    return;
  }
  if (x.k == N_SUM || x.k == N_PROD) {
    expr_free_vars(e, x.kids[0], out);
    expr_free_vars(e, x.kids[1], out);
    std::set<std::string> body;
    expr_free_vars(e, x.kids[2], body);
    body.erase(x.text);
    out.insert(body.begin(), body.end());
    return;
  }
  for (int k : x.kids) {
    expr_free_vars(e, k, out);
  }
}

std::vector<std::string> expr_vars(const Expr& e) {
  std::set<std::string> s;
  if (e.root >= 0) {
    expr_free_vars(e, e.root, s);
  }
  return std::vector<std::string>(s.begin(), s.end());
}

static int subst_rec(const Expr& e, int id,
                     const std::map<std::string, const Expr*>& sub, Expr& out);

static int copy_into(const Expr& src, int id, Expr& out) {
  Node x = src.n[id];
  std::vector<int> kids;
  for (int k : x.kids) {
    kids.push_back(copy_into(src, k, out));
  }
  x.kids = kids;
  out.n.push_back(x);
  return (int)out.n.size() - 1;
}

static int subst_rec(const Expr& e, int id,
                     const std::map<std::string, const Expr*>& sub, Expr& out) {
  const Node& x = e.n[id];
  if (x.k == N_VAR) {
    auto it = sub.find(x.text);
    if (it != sub.end()) {
      return copy_into(*it->second, it->second->root, out);
    }
  }
  Node y = x;
  y.cache.reset();
  y.hint = -1;
  std::vector<int> kids;
  if ((x.k == N_SUM || x.k == N_PROD) && sub.count(x.text)) {
    std::map<std::string, const Expr*> inner = sub;
    inner.erase(x.text);
    kids.push_back(subst_rec(e, x.kids[0], sub, out));
    kids.push_back(subst_rec(e, x.kids[1], sub, out));
    kids.push_back(subst_rec(e, x.kids[2], inner, out));
  } else {
    for (int k : x.kids) {
      kids.push_back(subst_rec(e, k, sub, out));
    }
  }
  y.kids = kids;
  out.n.push_back(y);
  return (int)out.n.size() - 1;
}

Expr expr_subst(const Expr& e, const std::map<std::string, const Expr*>& sub) {
  Expr out;
  if (e.root >= 0) {
    out.root = subst_rec(e, e.root, sub, out);
  }
  return out;
}

Expr expr_sub(const Expr& e, int id) {
  Expr out;
  out.root = copy_into(e, id, out);
  return out;
}

bool expr_has(const Expr& e, int id, int kind, const char* name) {
  const Node& x = e.n[id];
  if (x.k == kind && (!name || x.text == name)) {
    return true;
  }
  for (int k : x.kids) {
    if (expr_has(e, k, kind, name)) {
      return true;
    }
  }
  return false;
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

// p/q with integer literals (or -(p/q)): a rational exponent.
static bool literal_fraction(const Expr& e, int id, int64_t& num,
                             int64_t& den) {
  const Node& x = e.n[id];
  if (x.k == N_NEG) {
    if (!literal_fraction(e, x.kids[0], num, den)) {
      return false;
    }
    num = -num;
    return true;
  }
  return x.k == N_DIV && exact_int(e, x.kids[0], num) &&
         exact_int(e, x.kids[1], den) && den >= 2 && den <= 64;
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
    case N_CALL:
    case N_SUM:
    case N_PROD:
      err = kCallInExponent;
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
    int64_t k, num, den;
    if (!exact_int(e, x.kids[1], k) &&
        !literal_fraction(e, x.kids[1], num, den) &&
        !check_exp_rec(e, x.kids[1], err)) {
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

// --------------------------------------------------------- F_p evaluation

struct EC {
  const Expr* e;
  const std::vector<VarVal>* v;
  uint64_t p;  // modulus; exponents live in Z_(p-1)
  bool degenerate;
  std::string err;
  const EvalCtx* ctx;
  // Values before this index come from the caller, with distinct names;
  // sum indices are appended after it.
  size_t base = 0;
  // Inside conj(...): complex variables take their conjugates' values
  // (EvalCtx::conjs) and i is -i.
  bool conj = false;
};

struct NodeCache {
  // A square root of this node: -1 not looked at yet, 0 not a constant that
  // factors, 1 a constant q.n/q.d >= 0 with q.n*q.d = square^2 * primes.
  int8_t root_state = -1;
  bool negative = false;
  uint64_t square = 1;
  int64_t den = 1;
  std::vector<uint64_t> primes;
  // A sum or product at this node.
  bool has_key = false;
  uint64_t key = 0;
  std::vector<std::string> body_vars;  // the summand's, minus the index
  std::vector<std::string> upper_vars;
  // The argument of a trig call as an angle form: -1 not looked at, 0 not
  // linear.
  int8_t angle_state = -1;
  AngleForm angle;
  // This node as a monomial c * x1^e1 * ...: -1 not looked at, 0 not one.
  int8_t mono_state = -1;
  Rat mono_c;
  std::vector<std::pair<std::string, int64_t>> mono;
};

static NodeCache& cache_of(const Node& x) {
  if (!x.cache) {
    x.cache = std::make_shared<NodeCache>();
  }
  return *x.cache;
}

static uint64_t salt_of(const EC& c) {
  return c.ctx ? c.ctx->salt : 0;
}

static const VarVal* lookup(EC& c, const std::string& name) {
  // The most recent binding wins: sum indices shadow outer names.
  for (auto it = c.v->rbegin(); it != c.v->rend(); ++it) {
    if (it->name == name) {
      return &*it;
    }
  }
  c.err = "unbound variable '" + name + "'";
  return nullptr;
}

// The same for a variable node, trying first where it was found last time:
// the values of one test have the same layout at every point.
static const VarVal* lookup(EC& c, const Node& x) {
  const std::vector<VarVal>& v = *c.v;
  int h = x.hint;
  if (h >= 0 && (size_t)h < v.size() && v[h].name == x.text) {
    bool shadowed = false;
    for (size_t i = std::max((size_t)h + 1, c.base); i < v.size(); i++) {
      shadowed = shadowed || v[i].name == x.text;
    }
    if (!shadowed) {
      return &v[h];
    }
  }
  for (size_t i = v.size(); i-- > 0;) {
    if (v[i].name == x.text) {
      x.hint = (int)i;
      return &v[i];
    }
  }
  c.err = "unbound variable '" + x.text + "'";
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
      const VarVal* v = lookup(c, x);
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
    default:
      c.err = kCallInExponent;
      return false;
  }
}

// A square root of a mod p (Tonelli-Shanks); false if a is not a square.
static bool msqrt(uint64_t a, uint64_t p, uint64_t& r) {
  a %= p;
  if (a == 0) {
    r = 0;
    return true;
  }
  if (mpow(a, (p - 1) / 2, p) != 1) {
    return false;
  }
  if (p % 4 == 3) {
    r = mpow(a, (p + 1) / 4, p);
    return true;
  }
  uint64_t q = p - 1;
  uint64_t s = 0;
  while ((q & 1) == 0) {
    q >>= 1;
    s++;
  }
  uint64_t z = 2;
  while (mpow(z, (p - 1) / 2, p) != p - 1) {
    z++;
  }
  uint64_t m = s, cc = mpow(z, q, p), t = mpow(a, q, p),
           x = mpow(a, (q + 1) / 2, p);
  while (t != 1) {
    uint64_t i = 0, tt = t;
    while (tt != 1) {
      tt = mmul(tt, tt, p);
      i++;
    }
    uint64_t b = cc;
    for (uint64_t j = 0; j + i + 1 < m; j++) {
      b = mmul(b, b, p);
    }
    x = mmul(x, b, p);
    cc = mmul(b, b, p);
    t = mmul(t, cc, p);
    m = i;
  }
  r = x;
  return true;
}

// Inverse of k modulo m, if gcd(k, m) = 1.
static bool inv_mod(int64_t k, int64_t m, int64_t& out) {
  int64_t a = k % m, b = m, x0 = 1, x1 = 0;
  while (b != 0) {
    int64_t q = a / b, t = a - q * b;
    a = b;
    b = t;
    t = x0 - q * x1;
    x0 = x1;
    x1 = t;
  }
  if (a != 1) {
    return false;
  }
  out = ((x0 % m) + m) % m;
  return true;
}

// A k-th root of v (k >= 2): the unique one for odd k with gcd(k, p-1) = 1,
// one of the square roots (picked by the salt) for each factor 2 of k.
static bool root_val(EC& c, uint64_t v, int64_t k, uint64_t& out) {
  if (k % 2 == 1) {
    int64_t inv;
    if (!inv_mod(k, (int64_t)c.p - 1, inv)) {
      return false;
    }
    out = mpow(v, (uint64_t)inv, c.p);
    return true;
  }
  uint64_t w;
  if (!root_val(c, v, k / 2, w)) {
    return false;
  }
  uint64_t r;
  if (!msqrt(w, c.p, r)) {
    return false;
  }
  uint64_t h = hcomb(hcomb(salt_of(c), hstr("sqrt") + (uint64_t)k), w);
  out = (h & 1) && r != 0 ? c.p - r : r;
  return true;
}

// A constant radicand q >= 0, factored once: sqrt(q) = square *
// sqrt(primes) / den with q.n * q.d = square^2 * product of primes, so that
// sqrt(6) = sqrt(2) sqrt(3). Too large to factor: left to the generic root.
static void factor_rat(Rat q, NodeCache& nc);

static void factor_radicand(const Expr& e, int id, NodeCache& nc) {
  nc.root_state = 0;
  std::set<std::string> fv;
  expr_free_vars(e, id, fv);
  Rat q;
  if (!fv.empty() || expr_rat_at(e, id, {}, q) != 1) {
    return;
  }
  factor_rat(q, nc);
}

// The constant q under a square root, factored as in factor_radicand.
static void factor_rat(Rat q, NodeCache& nc) {
  nc.root_state = 0;
  if (q.n < 0) {
    nc.negative = true;
    nc.root_state = 1;
    return;
  }
  if (q.n == 0) {
    nc.square = 0;
    nc.root_state = 1;
    return;
  }
  i128 big = (i128)q.n * q.d;
  if (big >= ((i128)1 << 62)) {
    return;
  }
  uint64_t n = (uint64_t)big;
  uint64_t square = 1;
  std::vector<uint64_t> primes;
  for (uint64_t d = 2; d * d <= n; d++) {
    if (d > 1000000) {
      return;
    }
    int k = 0;
    while (n % d == 0) {
      n /= d;
      k++;
    }
    for (int i = 0; i < k / 2; i++) {
      square *= d;
    }
    if (k % 2 == 1) {
      primes.push_back(d);
    }
  }
  if (n > 1) {
    primes.push_back(n);
  }
  nc.square = square;
  nc.den = q.d;
  nc.primes = std::move(primes);
  nc.root_state = 1;
}

// A square root of the prime pr mod p (the same one every time), or false.
static bool prime_sqrt(uint64_t pr, uint64_t p, uint64_t& r) {
  thread_local std::map<std::pair<uint64_t, uint64_t>, uint64_t> roots;
  auto it = roots.find({pr, p});
  if (it != roots.end()) {
    r = it->second;
    return r != UINT64_MAX;
  }
  bool ok = pr % p != 0 && msqrt(pr % p, p, r);
  roots[{pr, p}] = ok ? r : UINT64_MAX;
  return ok;
}

// sqrt of a factored constant; false when a prime has no root mod p.
static bool sqrt_const(EC& c, const NodeCache& nc, uint64_t& out) {
  if (nc.square == 0) {
    out = 0;
    return true;
  }
  static const uint64_t tag = hstr("sqrtp");
  uint64_t acc = nc.square % c.p;
  for (uint64_t pr : nc.primes) {
    if (c.ctx && c.ctx->const_roots) {
      auto it = c.ctx->const_roots->find(pr);
      if (it != c.ctx->const_roots->end()) {
        acc = mmul(acc, it->second, c.p);
        continue;
      }
    }
    uint64_t r;
    if (!prime_sqrt(pr, c.p, r)) {
      return false;
    }
    uint64_t h = hcomb(hcomb(salt_of(c), tag), pr);
    acc = mmul(acc, (h & 1) ? c.p - r : r, c.p);
  }
  out = mmul(acc, minv((uint64_t)nc.den % c.p, c.p), c.p);
  return true;
}

static bool ev(EC& c, int id, uint64_t& out);

// The k-th root of the subtree at id.
// The subtree as c * x1^e1 * ... with integer exponents, or false.
static bool monomial_of(const Expr& e, int id, Rat& c,
                        std::map<std::string, int64_t>& ex) {
  const Node& x = e.n[id];
  switch (x.k) {
    case N_NUM: {
      Rat q;
      return expr_rat_at(e, id, {}, q) == 1 && rat_mul(c, q, c);
    }
    case N_VAR:
      ex[x.text] += 1;
      return true;
    case N_MUL:
      for (int k : x.kids) {
        if (!monomial_of(e, k, c, ex)) {
          return false;
        }
      }
      return true;
    case N_DIV: {
      std::set<std::string> fv;
      expr_free_vars(e, x.kids[1], fv);
      Rat q;
      return fv.empty() && monomial_of(e, x.kids[0], c, ex) &&
             expr_rat_at(e, x.kids[1], {}, q) == 1 && q.n != 0 &&
             rat_div(c, q, c);
    }
    case N_POW: {
      Rat k;
      std::set<std::string> fv;
      expr_free_vars(e, x.kids[1], fv);
      if (!fv.empty() || expr_rat_at(e, x.kids[1], {}, k) != 1 || k.d != 1 ||
          k.n < 0 || k.n > 16) {
        return false;
      }
      Rat bc{1, 1};
      std::map<std::string, int64_t> bex;
      if (!monomial_of(e, x.kids[0], bc, bex)) {
        return false;
      }
      for (int64_t i = 0; i < k.n; i++) {
        if (!rat_mul(c, bc, c)) {
          return false;
        }
      }
      for (auto& kv : bex) {
        ex[kv.first] += kv.second * k.n;
      }
      return true;
    }
    default:
      return false;
  }
}

// sqrt of a monomial in square-sampled variables (EvalCtx::sqrts), or false.
static bool sqrt_monomial(EC& c, int id, uint64_t& out) {
  if (!c.ctx || !c.ctx->sqrts) {
    return false;
  }
  NodeCache& nc = cache_of(c.e->n[id]);
  if (nc.mono_state < 0) {
    Rat k{1, 1};
    std::map<std::string, int64_t> ex;
    nc.mono_state = 0;
    if (monomial_of(*c.e, id, k, ex) && k.n >= 0 && !ex.empty()) {
      nc.mono_c = k;
      nc.mono.assign(ex.begin(), ex.end());
      nc.mono_state = 1;
    }
  }
  if (nc.mono_state != 1) {
    return false;
  }
  uint64_t acc = 1;
  for (auto& ve : nc.mono) {
    auto it = c.ctx->sqrts->find(ve.first);
    if (it == c.ctx->sqrts->end()) {
      return false;
    }
    acc = mmul(acc, mpow(it->second % c.p, (uint64_t)ve.second, c.p), c.p);
  }
  NodeCache k;
  factor_rat(nc.mono_c, k);
  uint64_t r;
  if (k.root_state != 1 || k.negative || !sqrt_const(c, k, r)) {
    return false;
  }
  out = mmul(acc, r, c.p);
  return true;
}

static bool ev_root(EC& c, int id, int64_t k, uint64_t& out) {
  if (k == 2 && sqrt_monomial(c, id, out)) {
    return true;
  }
  uint64_t v;
  if (!ev(c, id, v)) {
    return false;
  }
  if (c.degenerate) {
    out = 0;
    return true;
  }
  if (k == 2) {
    NodeCache& nc = cache_of(c.e->n[id]);
    if (nc.root_state < 0) {
      factor_radicand(*c.e, id, nc);
    }
    if (nc.root_state == 1) {
      if (nc.negative || !sqrt_const(c, nc, out)) {
        c.degenerate = true;
        out = 0;
      }
      return true;
    }
  }
  if (!root_val(c, v, k, out)) {
    c.degenerate = true;
    out = 0;
  }
  return true;
}

static bool small_int(uint64_t v, uint64_t p, int64_t limit, int64_t& out) {
  if (v <= (uint64_t)limit) {
    out = (int64_t)v;
    return true;
  }
  if (p - v <= (uint64_t)limit) {
    out = -(int64_t)(p - v);
    return true;
  }
  return false;
}

static bool ev_big(EC& c, int id, uint64_t& out) {
  const Node& x = c.e->n[id];
  bool prod = x.k == N_PROD;
  uint64_t lo, hi;
  if (!ev(c, x.kids[0], lo) || !ev(c, x.kids[1], hi)) {
    return false;
  }
  if (c.degenerate) {
    out = 0;
    return true;
  }
  uint64_t acc = prod ? 1 : 0;
  bool bad = false;
  auto fold = [&](uint64_t t, bool add) {
    if (!prod) {
      acc = add ? madd(acc, t, c.p) : msub(acc, t, c.p);
    } else if (add) {
      acc = mmul(acc, t, c.p);
    } else if (t == 0) {
      bad = true;
    } else {
      acc = mmul(acc, minv(t, c.p), c.p);
    }
  };
  NodeCache& nc = cache_of(x);
  // The summand is evaluated with the index appended to one copy of the
  // values, reused for every term.
  std::vector<VarVal> w = *c.v;
  w.push_back({x.text, 0, 0});
  auto at = [&](uint64_t jf, uint64_t jx, uint64_t& t) {
    w.back().f = jf;
    w.back().x = jx;
    const std::vector<VarVal>* old = c.v;
    c.v = &w;
    bool ok = ev(c, x.kids[2], t);
    c.v = old;
    return ok;
  };
  auto term_int = [&](int64_t j, bool add) {
    uint64_t t;
    if (!at(mred(j, c.p), mred(j, c.p - 1), t)) {
      return false;
    }
    fold(t, add);
    return true;
  };
  int64_t A = 0, U = 0;
  bool sa = small_int(lo, c.p, 100000, A);
  bool su = small_int(hi, c.p, 100000, U);
  if (sa && su && U - A <= 20000) {
    for (int64_t j = A; j <= U && !c.degenerate; j++) {
      if (!term_int(j, true)) {
        return false;
      }
    }
    out = c.degenerate || bad ? 0 : acc;
    c.degenerate = c.degenerate || bad;
    return true;
  }
  if (!nc.has_key) {
    nc.key = expr_sum_key(*c.e, id);
    std::set<std::string> fv, uv;
    expr_free_vars(*c.e, x.kids[2], fv);
    fv.erase(x.text);
    nc.body_vars.assign(fv.begin(), fv.end());
    expr_free_vars(*c.e, x.kids[1], uv);
    nc.upper_vars.assign(uv.begin(), uv.end());
    nc.has_key = true;
  }
  uint64_t key = nc.key;
  // Values of the summand's other variables: the sum depends on them too.
  uint64_t h = hcomb(hcomb(salt_of(c), prod ? 0x50524f44 : 0x53554d), key);
  for (auto& name : nc.body_vars) {
    const VarVal* v = lookup(c, name);
    if (!v) {
      return false;
    }
    h = hcomb(h, v->f);
  }
  if (!sa) {
    out = hcomb(hcomb(h, lo), hi) % c.p;
    return true;
  }
  // u = base + off with off a small constant: S(base) is the free value,
  // and the last off terms are added (or removed) explicitly.
  int64_t off = 0;
  {
    std::vector<VarVal> zero;
    for (auto& name : nc.upper_vars) {
      zero.push_back({name, 0, 0});
    }
    EC z{c.e, &zero, c.p, false, "", c.ctx, zero.size()};
    uint64_t u0;
    int64_t s;
    if (ev(z, x.kids[1], u0) && !z.degenerate && small_int(u0, c.p, 64, s)) {
      off = s;
    }
  }
  uint64_t hx = hi % (c.p - 1);
  {
    EC xe{c.e, c.v, c.p, false, "", c.ctx, c.base};
    uint64_t t;
    if (ev_exp(xe, x.kids[1], t)) {
      hx = t;
    }
  }
  uint64_t bf = msub(hi, mred(off, c.p), c.p);
  uint64_t bx = msub(hx, mred(off, c.p - 1), c.p - 1);
  int64_t base_lo = A;
  if (c.ctx && c.ctx->lowers) {
    auto it = c.ctx->lowers->find(key);
    if (it != c.ctx->lowers->end() && it->second > A) {
      base_lo = it->second;
    }
  }
  uint64_t atom = hcomb(hcomb(h, mred(base_lo, c.p)), bf) % c.p;
  if (prod && atom == 0) {
    atom = 1;
  }
  acc = atom;
  for (int64_t j = A; j < base_lo; j++) {
    if (!term_int(j, true)) {
      return false;
    }
  }
  for (int64_t i = 1; i <= off; i++) {
    uint64_t t;
    if (!at(madd(bf, mred(i, c.p), c.p), madd(bx, mred(i, c.p - 1), c.p - 1),
            t)) {
      return false;
    }
    fold(t, true);
  }
  for (int64_t i = 0; i < -off; i++) {
    uint64_t t;
    if (!at(msub(bf, mred(i, c.p), c.p), msub(bx, mred(i, c.p - 1), c.p - 1),
            t)) {
      return false;
    }
    fold(t, false);
  }
  c.degenerate = c.degenerate || bad;
  out = c.degenerate ? 0 : acc;
  return true;
}

bool is_trig_call(const std::string& name) {
  return name == "sin" || name == "cos" || name == "tan" || name == "cot" ||
         name == "sec" || name == "csc";
}

static bool angle_rec(const Expr& e, int id, Rat scale,
                      std::map<std::string, Rat>& vars, Rat& pi, Rat& c,
                      int depth) {
  if (depth > 64) {
    return false;
  }
  const Node& x = e.n[id];
  auto constant = [&](int k, Rat& q) {
    std::set<std::string> fv;
    expr_free_vars(e, k, fv);
    return fv.empty() && !expr_has(e, k, N_CALL, "pi") &&
           expr_rat_at(e, k, {}, q) == 1;
  };
  Rat q, t;
  switch (x.k) {
    case N_NUM:
      return expr_rat_at(e, id, {}, q) == 1 && rat_mul(q, scale, t) &&
             rat_add(c, t, c);
    case N_VAR: {
      Rat& v = vars[x.text];
      return rat_add(v, scale, v);
    }
    case N_CALL:
      return x.text == "pi" && x.kids.empty() && rat_add(pi, scale, pi);
    case N_ADD:
    case N_SUB: {
      // Sums are n-ary: A + B + C is one node. a - b subtracts the rest.
      Rat s2 = x.k == N_SUB ? Rat{-scale.n, scale.d} : scale;
      for (size_t k = 0; k < x.kids.size(); k++) {
        if (!angle_rec(e, x.kids[k], k == 0 ? scale : s2, vars, pi, c,
                       depth + 1)) {
          return false;
        }
      }
      return true;
    }
    case N_NEG:
      return angle_rec(e, x.kids[0], Rat{-scale.n, scale.d}, vars, pi, c,
                       depth + 1);
    case N_MUL: {
      // Products are n-ary too: every factor but one must be a constant.
      int rest = -1;
      t = scale;
      for (int k : x.kids) {
        if (constant(k, q)) {
          if (!rat_mul(t, q, t)) {
            return false;
          }
        } else if (rest < 0) {
          rest = k;
        } else {
          return false;
        }
      }
      if (rest < 0) {
        return rat_add(c, t, c);
      }
      return angle_rec(e, rest, t, vars, pi, c, depth + 1);
    }
    case N_DIV:
      return constant(x.kids[1], q) && q.n != 0 && rat_div(scale, q, t) &&
             angle_rec(e, x.kids[0], t, vars, pi, c, depth + 1);
    default:
      return false;
  }
}

bool expr_angle(const Expr& e, int id, AngleForm& out) {
  std::map<std::string, Rat> vars;
  out = AngleForm();
  if (!angle_rec(e, id, Rat{1, 1}, vars, out.pi, out.c, 0)) {
    return false;
  }
  for (auto& kv : vars) {
    if (kv.second.n != 0) {
      out.vars.push_back(kv);
    }
  }
  return true;
}

// b^k mod p for a rational k that must be an integer; false otherwise.
static bool pow_rat(uint64_t b, Rat k, uint64_t p, uint64_t& out) {
  if (k.d != 1 || b % p == 0) {
    return false;
  }
  uint64_t base = k.n < 0 ? minv(b % p, p) : b % p;
  uint64_t ex = (uint64_t)(k.n < 0 ? -k.n : k.n);
  out = mpow(base, ex, p);
  return true;
}

// e^(i A) for the angle at id under the trig model, or false.
static bool angle_exp(EC& c, int id, uint64_t& out) {
  const EvalCtx* ctx = c.ctx;
  if (!ctx || !ctx->omega || !ctx->angles) {
    return false;
  }
  NodeCache& nc = cache_of(c.e->n[id]);
  if (nc.angle_state < 0) {
    nc.angle_state = expr_angle(*c.e, id, nc.angle) ? 1 : 0;
  }
  if (nc.angle_state != 1) {
    return false;
  }
  Rat L{ctx->trig_l, 1}, half_n{ctx->trig_n, 2}, k;
  uint64_t acc = 1, t;
  for (auto& vc : nc.angle.vars) {
    auto it = ctx->angles->find(vc.first);
    if (it == ctx->angles->end() || !rat_mul(vc.second, L, k) ||
        !pow_rat(it->second, k, c.p, t)) {
      return false;
    }
    acc = mmul(acc, t, c.p);
  }
  if (!rat_mul(nc.angle.pi, half_n, k) || !pow_rat(ctx->omega, k, c.p, t)) {
    return false;
  }
  acc = mmul(acc, t, c.p);
  if (!rat_mul(nc.angle.c, L, k) || !pow_rat(ctx->unit, k, c.p, t)) {
    return false;
  }
  out = mmul(acc, t, c.p);
  return true;
}

// sin, cos, tan, cot, sec, csc of the argument at kid.
static bool ev_trig(EC& c, const std::string& f, int kid, uint64_t& out) {
  const uint64_t p = c.p;
  uint64_t s, co;
  uint64_t e;
  if (angle_exp(c, kid, e)) {
    uint64_t i = mpow(c.ctx->omega, (uint64_t)c.ctx->trig_n / 4, p);
    uint64_t ie = minv(e, p);
    s = mmul(msub(e, ie, p), minv(mmul(2, i, p), p), p);
    co = mmul(madd(e, ie, p), minv(2, p), p);
  } else {
    // An angle the model does not cover: sine and cosine of an arbitrary
    // angle, through t = tan(A/2) taken from the argument's value, so that
    // sin^2 + cos^2 = 1 and nothing more is assumed.
    uint64_t a;
    if (!ev(c, kid, a)) {
      return false;
    }
    if (c.degenerate) {
      out = 0;
      return true;
    }
    static const uint64_t tag = hstr("half-angle");
    uint64_t t = hcomb(hcomb(salt_of(c), tag), a) % p;
    uint64_t d = madd(1, mmul(t, t, p), p);
    if (d == 0) {
      c.degenerate = true;
      out = 0;
      return true;
    }
    uint64_t di = minv(d, p);
    s = mmul(mmul(2, t, p), di, p);
    co = mmul(msub(1, mmul(t, t, p), p), di, p);
  }
  uint64_t num = s, den = 1;
  if (f == "cos") {
    num = co;
  } else if (f == "tan") {
    den = co;
  } else if (f == "cot") {
    num = co;
    den = s;
  } else if (f == "sec") {
    num = 1;
    den = co;
  } else if (f == "csc") {
    num = 1;
    den = s;
  }
  if (den == 0) {
    c.degenerate = true;
    out = 0;
    return true;
  }
  out = mmul(num, minv(den, p), p);
  return true;
}

bool is_log_call(const std::string& name) {
  return name == "ln" || name == "log" || name == "exp";
}

// c * x1^e1 * ... with integer exponents of either sign, for logarithms.
static bool log_monomial(const Expr& e, int id, Rat& c,
                         std::map<std::string, int64_t>& ex, int64_t sign,
                         int depth) {
  if (depth > 64) {
    return false;
  }
  const Node& x = e.n[id];
  Rat q;
  switch (x.k) {
    case N_NUM:
      if (expr_rat_at(e, id, {}, q) != 1 || q.n == 0) {
        return false;
      }
      return sign > 0 ? rat_mul(c, q, c) : rat_div(c, q, c);
    case N_VAR:
      ex[x.text] += sign;
      return true;
    case N_MUL:
      for (int k : x.kids) {
        if (!log_monomial(e, k, c, ex, sign, depth + 1)) {
          return false;
        }
      }
      return true;
    case N_DIV:
      return log_monomial(e, x.kids[0], c, ex, sign, depth + 1) &&
             log_monomial(e, x.kids[1], c, ex, -sign, depth + 1);
    case N_NEG:
      return rat_mul(c, Rat{-1, 1}, c) &&
             log_monomial(e, x.kids[0], c, ex, sign, depth + 1);
    case N_POW: {
      Rat k;
      std::set<std::string> fv;
      expr_free_vars(e, x.kids[1], fv);
      if (!fv.empty() || expr_rat_at(e, x.kids[1], {}, k) != 1 || k.d != 1 ||
          k.n < -16 || k.n > 16) {
        return false;
      }
      for (int64_t i = 0; i < (k.n < 0 ? -k.n : k.n); i++) {
        if (!log_monomial(e, x.kids[0], c, ex, k.n < 0 ? -sign : sign,
                          depth + 1)) {
          return false;
        }
      }
      return true;
    }
    default:
      return false;
  }
}

// ln of a positive rational constant: the sum of its primes' logs.
static bool ln_const(EC& c, Rat q, uint64_t& out) {
  if (q.n <= 0) {
    return false;
  }
  static const uint64_t tag = hstr("ln-prime");
  uint64_t acc = 0;
  for (int side = 0; side < 2; side++) {
    uint64_t n = (uint64_t)(side == 0 ? q.n : q.d);
    for (uint64_t d = 2; d * d <= n; d++) {
      if (d > 1000000) {
        return false;
      }
      while (n % d == 0) {
        n /= d;
        uint64_t l = hcomb(hcomb(salt_of(c), tag), d) % c.p;
        acc = side == 0 ? madd(acc, l, c.p) : msub(acc, l, c.p);
      }
    }
    if (n > 1) {
      uint64_t l = hcomb(hcomb(salt_of(c), tag), n) % c.p;
      acc = side == 0 ? madd(acc, l, c.p) : msub(acc, l, c.p);
    }
  }
  out = acc;
  return true;
}

// ln of a monomial in positive variables, or false.
static bool ln_monomial(EC& c, int kid, uint64_t& out) {
  if (!c.ctx) {
    return false;
  }
  Rat k{1, 1};
  std::map<std::string, int64_t> ex;
  if (!log_monomial(*c.e, kid, k, ex, 1, 0) || k.n <= 0) {
    return false;
  }
  uint64_t acc;
  if (!ln_const(c, k, acc)) {
    return false;
  }
  for (auto& ve : ex) {
    if (!c.ctx->logs) {
      return false;
    }
    auto it = c.ctx->logs->find(ve.first);
    if (it == c.ctx->logs->end()) {
      return false;
    }
    uint64_t t = mmul(it->second, mred(ve.second, c.p), c.p);
    acc = madd(acc, t, c.p);
  }
  out = acc;
  return true;
}

static bool ev_ln(EC& c, int kid, uint64_t& out) {
  const Node& a = c.e->n[kid];
  // ln(exp A) = A.
  if (a.k == N_CALL && a.text == "exp" && a.kids.size() == 1) {
    return ev(c, a.kids[0], out);
  }
  if (ln_monomial(c, kid, out)) {
    return true;
  }
  uint64_t v;
  if (!ev(c, kid, v)) {
    return false;
  }
  if (c.degenerate || v == 0) {
    c.degenerate = true;
    out = 0;
    return true;
  }
  static const uint64_t tag = hstr("ln");
  out = hcomb(hcomb(salt_of(c), tag), v) % c.p;
  return true;
}

// exp of a combination of variables, ln's of positive monomials and
// integers, scaled by s; false when the argument is not one.
static bool exp_rec(EC& c, int id, Rat s, uint64_t& acc, int depth) {
  if (depth > 64) {
    return false;
  }
  const Node& x = c.e->n[id];
  const uint64_t p = c.p;
  auto power = [&](uint64_t b, Rat k) {
    if (k.d != 1 || b % p == 0) {
      return false;
    }
    uint64_t base = k.n < 0 ? minv(b % p, p) : b % p;
    acc = mmul(acc, mpow(base, (uint64_t)(k.n < 0 ? -k.n : k.n), p), p);
    return true;
  };
  auto constant = [&](int k, Rat& q) {
    std::set<std::string> fv;
    expr_free_vars(*c.e, k, fv);
    return fv.empty() && !expr_has(*c.e, k, N_CALL) &&
           expr_rat_at(*c.e, k, {}, q) == 1;
  };
  Rat q, t;
  switch (x.k) {
    case N_NUM:
      return c.ctx->euler && expr_rat_at(*c.e, id, {}, q) == 1 &&
             rat_mul(q, s, t) && power(c.ctx->euler, t);
    case N_VAR: {
      if (!c.ctx->exps) {
        return false;
      }
      auto it = c.ctx->exps->find(x.text);
      return it != c.ctx->exps->end() && power(it->second, s);
    }
    case N_CALL: {
      if (x.text != "ln" || x.kids.size() != 1 || !c.ctx->logs) {
        return false;
      }
      // exp(k ln m) = m^k for a positive monomial m.
      Rat k{1, 1};
      std::map<std::string, int64_t> ex;
      if (!log_monomial(*c.e, x.kids[0], k, ex, 1, 0) || k.n <= 0) {
        return false;
      }
      for (auto& ve : ex) {
        if (!c.ctx->logs->count(ve.first)) {
          return false;
        }
      }
      uint64_t m;
      if (!ev(c, x.kids[0], m)) {
        return false;
      }
      return power(m, s);
    }
    case N_ADD:
    case N_SUB: {
      Rat s2 = x.k == N_SUB ? Rat{-s.n, s.d} : s;
      for (size_t k = 0; k < x.kids.size(); k++) {
        if (!exp_rec(c, x.kids[k], k == 0 ? s : s2, acc, depth + 1)) {
          return false;
        }
      }
      return true;
    }
    case N_NEG:
      return exp_rec(c, x.kids[0], Rat{-s.n, s.d}, acc, depth + 1);
    case N_MUL: {
      int rest = -1;
      t = s;
      for (int k : x.kids) {
        if (constant(k, q)) {
          if (!rat_mul(t, q, t)) {
            return false;
          }
        } else if (rest < 0) {
          rest = k;
        } else {
          return false;
        }
      }
      if (rest < 0) {
        return c.ctx->euler && power(c.ctx->euler, t);
      }
      return exp_rec(c, rest, t, acc, depth + 1);
    }
    case N_DIV:
      return constant(x.kids[1], q) && q.n != 0 && rat_div(s, q, t) &&
             exp_rec(c, x.kids[0], t, acc, depth + 1);
    default:
      return false;
  }
}

static bool ev_expfn(EC& c, int kid, uint64_t& out) {
  uint64_t acc = 1;
  if (c.ctx && exp_rec(c, kid, Rat{1, 1}, acc, 0)) {
    out = acc;
    return true;
  }
  uint64_t v;
  if (!ev(c, kid, v)) {
    return false;
  }
  if (c.degenerate) {
    out = 0;
    return true;
  }
  static const uint64_t tag = hstr("exp");
  out = hcomb(hcomb(salt_of(c), tag), v) % c.p;
  if (out == 0) {
    out = 1;
  }
  return true;
}

static bool ev_call(EC& c, int id, uint64_t& out) {
  const Node& x = c.e->n[id];
  if ((x.text == "floor" || x.text == "ceil") && x.kids.size() == 1) {
    // Of a number: its exact value. Otherwise a value of its own.
    std::set<std::string> fv;
    expr_free_vars(*c.e, x.kids[0], fv);
    Rat r;
    if (fv.empty() && expr_rat_at(*c.e, id, {}, r) == 1) {
      out = mmul(mred(r.n, c.p), minv(mred(r.d, c.p), c.p), c.p);
      return true;
    }
  }
  if (x.text == "conj" && x.kids.size() == 1) {
    c.conj = !c.conj;
    bool ok = ev(c, x.kids[0], out);
    c.conj = !c.conj;
    return ok;
  }
  if (x.text == "abs" && x.kids.size() == 1 && c.ctx && c.ctx->conjs) {
    // |z| of a complex z: a root of z conj(z), the same one for equal
    // values, so |z|^2 = z conj(z) exactly.
    std::set<std::string> fv;
    expr_free_vars(*c.e, x.kids[0], fv);
    bool complex = false;
    for (auto& v : fv) {
      complex = complex || v == "i" || c.ctx->conjs->count(v);
    }
    if (complex) {
      uint64_t a, b;
      if (!ev(c, x.kids[0], a)) {
        return false;
      }
      c.conj = !c.conj;
      bool ok = ev(c, x.kids[0], b);
      c.conj = !c.conj;
      if (!ok) {
        return false;
      }
      uint64_t m = mmul(a, b, c.p);
      if (c.degenerate || !root_val(c, m, 2, out)) {
        c.degenerate = true;
        out = 0;
      }
      return true;
    }
  }
  if (x.text == "ln" && x.kids.size() == 1) {
    return ev_ln(c, x.kids[0], out);
  }
  if (x.text == "exp" && x.kids.size() == 1) {
    return ev_expfn(c, x.kids[0], out);
  }
  if (x.text == "log" && x.kids.size() == 2) {
    // log_b x = ln x / ln b; base 1 is undefined.
    uint64_t lb, lx;
    if (!ev_ln(c, x.kids[0], lb) || !ev_ln(c, x.kids[1], lx)) {
      return false;
    }
    if (c.degenerate || lb == 0) {
      c.degenerate = true;
      out = 0;
      return true;
    }
    out = mmul(lx, minv(lb, c.p), c.p);
    return true;
  }
  if (x.text == "pi" && x.kids.empty()) {
    // pi as a number: a value of its own, the same everywhere at a point.
    static const uint64_t tag = hstr("pi");
    out = hcomb(salt_of(c), tag) % c.p;
    return true;
  }
  if (is_trig_call(x.text) && x.kids.size() == 1) {
    return ev_trig(c, x.text, x.kids[0], out);
  }
  if (x.text == "sqrt") {
    return ev_root(c, x.kids[0], 2, out);
  }
  if (x.text == "root") {
    int64_t k;
    if (!exact_int(*c.e, x.kids[0], k) || k < 2 || k > 64) {
      c.err = "root(k, x) needs an integer k from 2 to 64";
      return false;
    }
    return ev_root(c, x.kids[1], k, out);
  }
  std::vector<uint64_t> args;
  for (int k : x.kids) {
    uint64_t a;
    if (!ev(c, k, a)) {
      return false;
    }
    args.push_back(a);
  }
  if (c.degenerate) {
    out = 0;
    return true;
  }
  uint64_t h = hcomb(salt_of(c), hstr(x.text));
  if (x.text == "abs") {
    uint64_t a = std::min(args[0], c.p - args[0]);
    out = (hcomb(h, a) & 1) && a != 0 ? c.p - a : a;
    return true;
  }
  if (x.text == "gcd" || x.text == "lcm") {
    // Symmetric and blind to signs, like the integer functions.
    for (auto& a : args) {
      a = std::min(a, c.p - a);
    }
    std::sort(args.begin(), args.end());
  }
  for (auto a : args) {
    h = hcomb(h, a);
  }
  out = h % c.p;
  return true;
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
      const VarVal* v = lookup(c, x);
      if (!v) {
        return false;
      }
      out = v->f % c.p;
      // conj(...): a complex variable's conjugate, -i for i. Sum indices
      // (appended after base) are real.
      if (c.conj && (size_t)(v - c.v->data()) < c.base) {
        if (x.text == "i") {
          out = out == 0 ? 0 : c.p - out;
        } else if (c.ctx && c.ctx->conjs) {
          auto it = c.ctx->conjs->find(x.text);
          if (it != c.ctx->conjs->end()) {
            out = it->second % c.p;
          }
        }
      }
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
      int64_t k, num, den;
      if (!exact_int(*c.e, x.kids[1], k) &&
          literal_fraction(*c.e, x.kids[1], num, den)) {
        // b^(num/den) = root(den, b)^num
        uint64_t r;
        if (!ev_root(c, x.kids[0], den, r)) {
          return false;
        }
        if (c.degenerate) {
          out = 0;
          return true;
        }
        if (num < 0) {
          if (r == 0) {
            c.degenerate = true;
            out = 0;
            return true;
          }
          r = minv(r, c.p);
          num = -num;
        }
        out = mpow(r, (uint64_t)num, c.p);
        return true;
      }
      uint64_t b;
      if (!ev(c, x.kids[0], b)) {
        return false;
      }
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
    case N_CALL:
      return ev_call(c, id, out);
    case N_SUM:
    case N_PROD:
      return ev_big(c, id, out);
  }
  c.err = "unknown node";
  return false;
}

static bool ev_node(const Expr& e, int id, const std::vector<VarVal>& vals,
                    uint64_t p, uint64_t& out, bool& deg) {
  EC c{&e, &vals, p, false, "", nullptr, vals.size()};
  bool ok = ev(c, id, out);
  deg = c.degenerate;
  return ok;
}

uint64_t expr_sum_key(const Expr& e, int id) {
  const Node& x = e.n[id];
  std::set<std::string> fv;
  expr_free_vars(e, x.kids[2], fv);
  fv.erase(x.text);
  uint64_t h = x.k == N_PROD ? 0x9d1 : 0x5e3;
  for (int which = 0; which < 2; which++) {
    std::vector<VarVal> v = fixed_point(fv, which);
    for (int64_t j :
         {(int64_t)0x51ed2701 + which, (int64_t)0x1b873593 + which}) {
      std::vector<VarVal> w = v;
      w.push_back({x.text, mred(j, P), mred(j, P - 1)});
      uint64_t out = 0;
      bool deg = false;
      if (!ev_node(e, x.kids[2], w, P, out, deg) || deg) {
        out = 0xdead;
      }
      h = hcomb(h, out);
    }
  }
  return h;
}

void expr_sum_lowers(const Expr& e, std::map<uint64_t, int64_t>& lowers) {
  for (size_t id = 0; id < e.n.size(); id++) {
    const Node& x = e.n[id];
    if (x.k != N_SUM && x.k != N_PROD) {
      continue;
    }
    std::set<std::string> lv;
    expr_free_vars(e, x.kids[0], lv);
    Rat lo;
    if (!lv.empty() || expr_rat_at(e, x.kids[0], {}, lo) != 1 || lo.d != 1) {
      continue;
    }
    uint64_t key = expr_sum_key(e, (int)id);
    auto it = lowers.find(key);
    if (it == lowers.end() || it->second < lo.n) {
      lowers[key] = lo.n;
    }
  }
}

bool expr_eval_mod(const Expr& e, const std::vector<VarVal>& vals, uint64_t p,
                   uint64_t& out, bool& degenerate, std::string& err,
                   const EvalCtx* ctx) {
  EC c{&e, &vals, p, false, "", ctx, vals.size()};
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

// ------------------------------------------------------ exact evaluation

// Exact integer k-th root of v >= 0, if v is a perfect k-th power.
static bool iroot(int64_t v, int64_t k, int64_t& out) {
  if (v < 2) {
    out = v;
    return v >= 0;
  }
  int64_t lo = 1, hi = 1;
  while (true) {
    i128 pw = 1;
    bool over = false;
    for (int64_t i = 0; i < k && !over; i++) {
      pw *= hi;
      over = pw > v;
    }
    if (over) {
      break;
    }
    lo = hi;
    if (hi > (int64_t)1 << 31) {
      return false;
    }
    hi *= 2;
  }
  while (lo < hi) {
    int64_t mid = lo + (hi - lo + 1) / 2;
    i128 pw = 1;
    bool over = false;
    for (int64_t i = 0; i < k && !over; i++) {
      pw *= mid;
      over = pw > v;
    }
    if (over) {
      hi = mid - 1;
    } else {
      lo = mid;
    }
  }
  i128 pw = 1;
  for (int64_t i = 0; i < k; i++) {
    pw *= lo;
  }
  out = lo;
  return pw == v;
}

// k-th root of q: 1 exact, 0 undefined (even root of a negative), -1 not
// rational.
static int rat_root(Rat q, int64_t k, Rat& out) {
  bool neg = q.n < 0;
  if (neg && k % 2 == 0) {
    return 0;
  }
  int64_t a, b;
  if (!iroot(neg ? -q.n : q.n, k, a) || !iroot(q.d, k, b)) {
    return -1;
  }
  out = Rat{neg ? -a : a, b};
  return 1;
}

static int64_t igcd(int64_t a, int64_t b) {
  a = a < 0 ? -a : a;
  b = b < 0 ? -b : b;
  while (b != 0) {
    int64_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

static thread_local const std::set<std::string>* g_half_angles = nullptr;

void expr_half_angles(const std::set<std::string>* vars) {
  g_half_angles = vars;
}

// Prime exponents of a positive rational: numerator up, denominator down.
static bool rat_primes(Rat q, std::map<uint64_t, int64_t>& out) {
  if (q.n <= 0) {
    return false;
  }
  for (int side = 0; side < 2; side++) {
    uint64_t n = (uint64_t)(side == 0 ? q.n : q.d);
    for (uint64_t d = 2; d * d <= n; d++) {
      if (d > 1000000) {
        return false;
      }
      while (n % d == 0) {
        n /= d;
        out[d] += side == 0 ? 1 : -1;
      }
    }
    if (n > 1) {
      out[n] += side == 0 ? 1 : -1;
    }
  }
  return true;
}

// log_b x exactly, when x is a rational power of b (log_4 2 = 1/2); else -1.
static int rat_log(Rat b, Rat x, Rat& out) {
  std::map<uint64_t, int64_t> eb, ex;
  if (!rat_primes(b, eb) || !rat_primes(x, ex)) {
    return -1;
  }
  bool have = false;
  Rat r{0, 1};
  for (auto& kv : eb) {
    if (kv.second != 0) {
      if (!rat_make(ex[kv.first], kv.second, r)) {
        return -1;
      }
      have = true;
      break;
    }
  }
  if (!have) {
    return -1;  // base 1
  }
  std::set<uint64_t> ps;
  for (auto& kv : eb) {
    ps.insert(kv.first);
  }
  for (auto& kv : ex) {
    ps.insert(kv.first);
  }
  for (uint64_t pr : ps) {
    Rat t;
    if (!rat_mul(r, Rat{eb[pr], 1}, t) || t.d != 1 || t.n != ex[pr]) {
      return -1;
    }
  }
  out = r;
  return 1;
}

// Gaussian rationals for e^(iA) at half-angle points.
struct GRat {
  Rat re, im;
};

static bool gmul(GRat a, GRat b, GRat& o) {
  Rat x, y, z, w;
  return rat_mul(a.re, b.re, x) && rat_mul(a.im, b.im, y) &&
         rat_mul(a.re, b.im, z) && rat_mul(a.im, b.re, w) &&
         rat_sub(x, y, o.re) && rat_add(z, w, o.im);
}

// sin, cos, ... at a point where each angle variable's value t means
// 2 arctan t; -1 when the angle is not an integer combination of such
// variables and multiples of pi/2.
static int rat_trig(const Expr& e, const Node& x, const RatVals& v, Rat& out) {
  if (!g_half_angles) {
    return -1;
  }
  AngleForm af;
  if (!expr_angle(e, x.kids[0], af) || af.c.n != 0) {
    return -1;
  }
  Rat twice;
  if (!rat_mul(af.pi, Rat{2, 1}, twice) || twice.d != 1) {
    return -1;
  }
  GRat acc{{1, 1}, {0, 1}};
  // e^(i pi k / 2) = i^k
  int64_t k = ((twice.n % 4) + 4) % 4;
  static const GRat units[4] = {
      {{1, 1}, {0, 1}}, {{0, 1}, {1, 1}}, {{-1, 1}, {0, 1}}, {{0, 1}, {-1, 1}}};
  acc = units[k];
  for (auto& vc : af.vars) {
    if (!g_half_angles->count(vc.first) || vc.second.d != 1 ||
        vc.second.n > 12 || vc.second.n < -12) {
      return -1;
    }
    const Rat* t = nullptr;
    for (auto& p : v) {
      if (p.first == vc.first) {
        t = &p.second;
      }
    }
    if (!t) {
      return -1;
    }
    Rat t2, d, re, im;
    if (!rat_mul(*t, *t, t2) || !rat_add(Rat{1, 1}, t2, d) ||
        !rat_sub(Rat{1, 1}, t2, re) || !rat_div(re, d, re) ||
        !rat_mul(Rat{2, 1}, *t, im) || !rat_div(im, d, im)) {
      return -1;
    }
    GRat ev{re, Rat{vc.second.n < 0 ? -im.n : im.n, im.d}};
    for (int64_t j = 0; j < (vc.second.n < 0 ? -vc.second.n : vc.second.n);
         j++) {
      if (!gmul(acc, ev, acc)) {
        return -1;
      }
    }
  }
  const Rat& s = acc.im;
  const Rat& c = acc.re;
  Rat num = s, den{1, 1};
  if (x.text == "cos") {
    num = c;
  } else if (x.text == "tan") {
    den = c;
  } else if (x.text == "cot") {
    num = c;
    den = s;
  } else if (x.text == "sec") {
    num = Rat{1, 1};
    den = c;
  } else if (x.text == "csc") {
    num = Rat{1, 1};
    den = s;
  }
  if (den.n == 0) {
    return 0;
  }
  return rat_div(num, den, out) ? 1 : -1;
}

int expr_rat_at(const Expr& e, int id, const RatVals& v, Rat& out) {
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
      for (auto it = v.rbegin(); it != v.rend(); ++it) {
        if (it->first == x.text) {
          out = it->second;
          return 1;
        }
      }
      return -1;
    case N_ADD:
    case N_MUL: {
      Rat acc{x.k == N_ADD ? 0 : 1, 1};
      for (int k : x.kids) {
        Rat t;
        int r = expr_rat_at(e, k, v, t);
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
      int r = expr_rat_at(e, x.kids[0], v, a);
      if (r <= 0) {
        return r;
      }
      r = expr_rat_at(e, x.kids[1], v, b);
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
      int r = expr_rat_at(e, x.kids[0], v, a);
      if (r <= 0) {
        return r;
      }
      out = Rat{-a.n, a.d};
      return 1;
    }
    case N_POW: {
      Rat b, k;
      int r = expr_rat_at(e, x.kids[0], v, b);
      if (r <= 0) {
        return r;
      }
      int64_t num, den;
      if (literal_fraction(e, x.kids[1], num, den)) {
        r = rat_root(b, den, b);
        if (r <= 0) {
          return r;
        }
        k = Rat{num, 1};
      } else {
        r = expr_rat_at(e, x.kids[1], v, k);
        if (r <= 0) {
          return r;
        }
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
    case N_CALL: {
      if (is_trig_call(x.text) && x.kids.size() == 1) {
        return rat_trig(e, x, v, out);
      }
      if (x.text == "sqrt" || x.text == "root") {
        Rat k{2, 1}, a;
        int r;
        if (x.text == "root") {
          r = expr_rat_at(e, x.kids[0], v, k);
          if (r <= 0) {
            return r;
          }
          if (k.d != 1 || k.n < 2 || k.n > 64) {
            return -1;
          }
        }
        r = expr_rat_at(e, x.kids.back(), v, a);
        if (r <= 0) {
          return r;
        }
        return rat_root(a, k.n, out);
      }
      std::vector<Rat> args;
      for (int k : x.kids) {
        Rat a;
        int r = expr_rat_at(e, k, v, a);
        if (r <= 0) {
          return r;
        }
        args.push_back(a);
      }
      if (x.text == "abs") {
        out = Rat{args[0].n < 0 ? -args[0].n : args[0].n, args[0].d};
        return 1;
      }
      if ((x.text == "floor" || x.text == "ceil") && args.size() == 1) {
        // Denominators are positive.
        int64_t n = args[0].n, d = args[0].d;
        int64_t q = n / d;
        if (n % d != 0) {
          q += x.text == "floor" ? (n < 0 ? -1 : 0) : (n > 0 ? 1 : 0);
        }
        out = Rat{q, 1};
        return 1;
      }
      if (x.text == "log" && args.size() == 2) {
        if (args[0].n <= 0 || args[1].n <= 0) {
          return 0;
        }
        return rat_log(args[0], args[1], out);
      }
      if (x.text == "ln" && args.size() == 1) {
        if (args[0].n <= 0) {
          return 0;
        }
        if (args[0].n == 1 && args[0].d == 1) {
          out = Rat{0, 1};
          return 1;
        }
        return -1;
      }
      if (x.text == "exp" && args.size() == 1 && args[0].n == 0) {
        out = Rat{1, 1};
        return 1;
      }
      if (x.text == "gcd" || x.text == "lcm") {
        int64_t acc = x.text == "gcd" ? 0 : 1;
        for (auto& a : args) {
          if (a.d != 1) {
            return -1;
          }
          if (x.text == "gcd") {
            acc = igcd(acc, a.n);
          } else {
            int64_t g = igcd(acc, a.n);
            if (g == 0) {
              acc = 0;
              continue;
            }
            i128 l = (i128)(acc / g) * (a.n < 0 ? -a.n : a.n);
            if (l >= kRatLimit) {
              return -1;
            }
            acc = (int64_t)l;
          }
        }
        out = Rat{acc, 1};
        return 1;
      }
      return -1;  // a declared function: no values known
    }
    case N_SUM:
    case N_PROD: {
      Rat lo, hi;
      int r = expr_rat_at(e, x.kids[0], v, lo);
      if (r <= 0) {
        return r;
      }
      r = expr_rat_at(e, x.kids[1], v, hi);
      if (r <= 0) {
        return r;
      }
      if (lo.d != 1 || hi.d != 1 || hi.n - lo.n > 10000) {
        return -1;
      }
      Rat acc{x.k == N_SUM ? 0 : 1, 1};
      RatVals w = v;
      w.push_back({x.text, Rat{0, 1}});
      for (int64_t j = lo.n; j <= hi.n; j++) {
        w.back().second = Rat{j, 1};
        Rat t;
        r = expr_rat_at(e, x.kids[2], w, t);
        if (r <= 0) {
          return r;
        }
        bool ok = x.k == N_SUM ? rat_add(acc, t, acc) : rat_mul(acc, t, acc);
        if (!ok) {
          return -1;
        }
      }
      out = acc;
      return 1;
    }
  }
  return -1;
}

int expr_rat(const Expr& e, const RatVals& v, Rat& out) {
  return e.root < 0 ? -1 : expr_rat_at(e, e.root, v, out);
}

// ------------------------------------------------------------- statements

const char* rel_op_text(int op) {
  static const char* t[] = {"=",  "!=",    "<", "<=", ">",
                            ">=", "equiv", "|", "!|", "!equiv"};
  return op >= 0 && op <= R_NCONG ? t[op] : "?";
}

static int rel_op_of(const std::string& s) {
  if (s == "equiv") {
    return R_CONG;
  }
  if (s == "!equiv") {
    return R_NCONG;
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
                        int end_pos, Expr& out, ExprErr& err,
                        const ParseOpts* opts) {
  std::vector<Tok> part(t.begin() + b, t.begin() + e);
  part.push_back({T_END, "", 0, end_pos});
  return parse_tokens(std::move(part), out, err, opts);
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

// "f: RR -> RR" declares a function.
static bool function_decl(const std::string& src, Statement& s) {
  size_t colon = src.find(':');
  if (colon == std::string::npos) {
    return false;
  }
  std::string name = trim(src.substr(0, colon));
  std::string rest = src.substr(colon + 1);
  if (name.size() != 1 || !is_alpha(name[0]) ||
      (rest.find("->") == std::string::npos &&
       rest.find(" to ") == std::string::npos)) {
    return false;
  }
  s = Statement();
  s.kind = S_DECL;
  s.vars = {name};
  s.set = "->";
  return true;
}

// "x equiv 0, 1, 2 (mod 4)": one alternative per residue, "x equiv 0 (mod 4)
// or x equiv 1 (mod 4) or ...". False when src is not of that form.
static bool comma_residues(const std::string& s, std::string& out) {
  size_t eq = s.find("equiv");
  if (eq == std::string::npos || (eq > 0 && s[eq - 1] == 'n') ||
      s.find("equiv", eq + 5) != std::string::npos ||
      s.find(" or ") != std::string::npos) {
    return false;
  }
  size_t md = s.find("mod", eq + 5);
  if (md == std::string::npos) {
    return false;
  }
  size_t cut = md;
  size_t k = md;
  while (k > eq + 5 && s[k - 1] == ' ') {
    k--;
  }
  if (k > eq + 5 && s[k - 1] == '(') {
    cut = k - 1;
  }
  std::string lhs = s.substr(0, eq);
  if (lhs.find_first_of("=<>,") != std::string::npos) {
    return false;
  }
  std::vector<std::string> parts;
  std::string cur;
  int depth = 0;
  for (size_t i = eq + 5; i < cut; i++) {
    char c = s[i];
    depth += c == '(' ? 1 : c == ')' ? -1 : 0;
    if (c == ',' && depth == 0) {
      parts.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  parts.push_back(cur);
  if (parts.size() < 2) {
    return false;
  }
  std::string mod = s.substr(cut);
  out.clear();
  for (auto& p : parts) {
    if (p.find_first_not_of(' ') == std::string::npos) {
      return false;
    }
    out += (out.empty() ? "" : " or ") + lhs + "equiv " + p + " " + mod;
  }
  return true;
}

bool stmt_parse(const std::string& src, Statement& s, ExprErr& err,
                const ParseOpts* opts) {
  s = Statement();
  err = ExprErr();
  if ((int)src.size() > EXPR_MAX_LEN) {
    err = {EXPR_MAX_LEN, "math is longer than 4096 characters"};
    return false;
  }
  {
    std::string alt;
    if (comma_residues(src, alt)) {
      bool ok = stmt_parse(alt, s, err, opts);
      if (!ok) {
        err.pos = std::min<int>(err.pos, (int)src.size());
      }
      return ok;
    }
  }
  if (function_decl(src, s)) {
    return true;
  }
  if (opts && opts->geometry) {
    // AB, angle ABC, AB ⊥ CD: rewritten to geometry functions first.
    std::vector<int> map;
    std::string g = geo_rewrite(src, map);
    if (g != src) {
      ParseOpts plain = *opts;
      plain.geometry = false;
      plain.geometry_funcs = true;
      bool ok = stmt_parse(g, s, err, &plain);
      if (!ok && err.pos >= 0) {
        err.pos = err.pos < (int)map.size() ? map[err.pos] : (int)src.size();
      }
      return ok;
    }
  }
  std::vector<Tok> t;
  if (!lex(src, t, err, true, opts)) {
    return false;
  }
  if (t.size() == 1) {
    err = {0, "empty math"};
    return false;
  }
  // A congruence ends with its modulus, "(mod m)" or "mod m"; it is cut off
  // here and attached to the congruence chain below.
  // "a equiv b (mod m) or c equiv d (mod m)": a modulus per alternative,
  // each written "(mod m)" right before its "or" or the end.
  std::vector<std::pair<int, Expr>> seg_mods;
  {
    int mods = 0;
    for (auto& k : t) {
      mods += k.k == T_MOD;
    }
    while (mods > 1) {
      size_t i = 0;
      while (i < t.size() && t[i].k != T_MOD) {
        i++;
      }
      if (i == t.size()) {
        break;
      }
      if (i == 0 || !(t[i - 1].k == T_OP && t[i - 1].op == '(')) {
        err = {t[i].pos, "write each modulus as (mod m)"};
        return false;
      }
      int depth = 1;
      size_t j = i + 1;
      while (j < t.size() && depth > 0) {
        depth += t[j].k == T_OP && t[j].op == '(';
        depth -= t[j].k == T_OP && t[j].op == ')';
        if (depth > 0) {
          j++;
        }
      }
      if (j >= t.size() || j + 1 >= t.size() ||
          !(t[j + 1].k == T_OR || t[j + 1].k == T_END)) {
        err = {t[i].pos, "each (mod m) ends its alternative"};
        return false;
      }
      int seg = 0, d = 0;
      for (size_t k = 0; k < i; k++) {
        d += t[k].k == T_OP && t[k].op == '(';
        d -= t[k].k == T_OP && t[k].op == ')';
        seg += d == 0 && t[k].k == T_OR;
      }
      Expr m;
      if (!parse_range(t, i + 1, j, t[j].pos, m, err, opts)) {
        return false;
      }
      seg_mods.push_back({seg, std::move(m)});
      t.erase(t.begin() + (i - 1), t.begin() + (j + 1));
    }
  }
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
      if (!parse_range(t, i + 1, end - 1, t[end - 1].pos, modulus, err, opts)) {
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
      if (!parse_range(t, i + 1, end, t[end].pos, modulus, err, opts)) {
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
  // A trailing "in QQ" / "notin QQ" is a membership of the last expression.
  std::string mem_set;
  bool mem_neg = false;
  if (t.size() >= 3 && t[t.size() - 3].k == T_IN) {
    mem_set = t[t.size() - 2].text;
    mem_neg = t[t.size() - 3].text == "notin";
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
  if ((has_mod || !seg_mods.empty()) && !has_rel) {
    err = {0, "(mod m) only follows a congruence (equiv)"};
    return false;
  }
  if (!has_rel && !has_or && (has_comma || has_in)) {
    bool names = true;
    for (size_t i = 0; i < t.size() && t[i].k != T_IN && t[i].k != T_END; i++) {
      names =
          names && (t[i].k == T_IDENT || (t[i].k == T_OP && t[i].op == ','));
    }
    if (names && !mem_neg) {
      return parse_decl(t, s, err);
    }
    if (mem_set.empty()) {
      for (auto& k : t) {
        if (k.k == T_IN) {
          err = {k.pos, "write a membership at the end: x in QQ"};
          return false;
        }
      }
      return parse_decl(t, s, err);
    }
    s.kind = S_MEM;
    s.set = mem_set;
    s.negated = mem_neg;
    return parse_range(t, 0, t.size() - 3, t[t.size() - 3].pos, s.expr, err,
                       opts);
  }
  if (!has_rel && !has_or) {
    s.kind = S_EXPR;
    return parse_tokens(std::move(t), s.expr, err, opts);
  }
  if (has_in) {
    if (mem_set.empty()) {
      for (auto& k : t) {
        if (k.k == T_IN) {
          err = {k.pos, "'in' cannot be combined with a relation"};
          return false;
        }
      }
    }
    t.erase(t.end() - 3, t.end() - 1);
    for (auto& k : t) {
      if (k.k == T_IN) {
        err = {k.pos, "only one membership per statement, at the end"};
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
    if (!parse_range(t, start, i, k.pos, term, err, opts)) {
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
      any_cong |= op == R_CONG || op == R_NCONG;
      if ((op == R_DIV || op == R_NDIV) && c.ops.size() != 1) {
        err = {
            c.term_pos[0],
            "a divisibility claim relates two expressions, such as 3 | n^3 - n"};
        return false;
      }
    }
  }
  if (any_cong && !has_mod && seg_mods.empty()) {
    err = {(int)src.size(),
           "a congruence needs its modulus: a equiv b (mod m)"};
    return false;
  }
  if (!seg_mods.empty()) {
    for (auto& sm : seg_mods) {
      if (sm.first >= (int)s.any.size()) {
        err = {0, "a modulus without its congruence"};
        return false;
      }
      s.any[sm.first].has_mod = true;
      s.any[sm.first].modulus = std::move(sm.second);
    }
    for (auto& c : s.any) {
      bool cong = false;
      for (int op : c.ops) {
        cong = cong || op == R_CONG || op == R_NCONG;
      }
      if (cong != c.has_mod) {
        err = {0, cong ? "each congruence needs its modulus: a equiv b (mod m)"
                       : "(mod m) only follows a congruence (equiv)"};
        return false;
      }
    }
    return true;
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
  if (!mem_set.empty()) {
    if (s.any.size() > 1) {
      err = {0, "a membership cannot be part of an \"or\""};
      return false;
    }
    s.any[0].mem_set = mem_set;
    s.any[0].mem_neg = mem_neg;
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
      case R_NCONG:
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
