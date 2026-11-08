#include "proof_infer.h"

#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "json.h"
#include "proof_parse.h"

namespace hm {

namespace {

// A word of folded prose, a math segment, or the end of a sentence.
enum TokKind { T_WORD, T_MATH, T_BREAK };

struct Tok {
  int kind;
  std::string s;
};

bool tokenize(const std::string& text, std::vector<Tok>& out) {
  std::string cur;
  bool in_math = false;
  auto prose = [&](const std::string& p) {
    std::string f = proof_fold_prose(p);
    std::string w;
    for (size_t i = 0; i <= f.size(); i++) {
      char c = i < f.size() ? f[i] : ' ';
      if (isalnum((unsigned char)c)) {
        w += c;
        continue;
      }
      if (!w.empty()) {
        out.push_back({T_WORD, w});
        w.clear();
      }
      if (c == '.' || c == ';' || c == '?' || c == '!') {
        out.push_back({T_BREAK, ""});
      }
    }
  };
  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (c == '\\' && i + 1 < text.size() && text[i + 1] == '$') {
      cur += ' ';
      i++;
      continue;
    }
    if (c == '$') {
      if (in_math) {
        out.push_back({T_MATH, cur});
      } else {
        prose(cur);
      }
      cur.clear();
      in_math = !in_math;
      continue;
    }
    cur += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
  }
  if (in_math) {
    return false;
  }
  prose(cur);
  return true;
}

bool in(const char* const* list, const std::string& w) {
  for (; *list; list++) {
    if (w == *list) {
      return true;
    }
  }
  return false;
}

// Words that ask for something other than one closed claim, or that name
// objects the engine has no model of.
const char* const kRefuse[] = {
    "find",       "determine",   "compute",    "calculate",      "evaluate",
    "exist",      "exists",      "existence",  "function",       "functions",
    "sequence",   "sequences",   "polynomial", "polynomials",    "triangle",
    "circle",     "angle",       "angles",     "point",          "points",
    "polygon",    "line",        "lines",      "primes",         "probability",
    "minimum",    "maximum",     "smallest",   "largest",        "least",
    "greatest",   "infinitely",  "infinite",   "unique",         "uniquely",
    "only",       "digit",       "digits",     "divisor",        "divisors",
    "matrix",     "matrices",    "vector",     "vectors",        "set",
    "sets",       "limit",       "integral",   "derivative",     "many",
    "gasiti",     "determinati", "calculati",  "aflati",         "exista",
    "functie",    "functia",     "functii",    "functiile",      "sir",
    "sirul",      "siruri",      "polinom",    "polinomul",      "triunghi",
    "triunghiul", "cerc",        "cercul",     "unghi",          "unghiul",
    "punct",      "puncte",      "dreapta",    "probabilitatea", "minim",
    "minima",     "maxim",       "maxima",     "unic",           "unica",
    "cifra",      "cifre",       "divizor",    "divizori",       "infinit",
    "infinitate", "matrice",     "multime",    "multimea",       "limita",
    "integrala",  "derivata",    "cate",       nullptr};

// Names a statement's math may use only as functions the engine lacks.
const char* const kMathRefuse[] = {"lim",  "arcsin", "arccos", "arctan",
                                   "det",  "deg",    "int",    "sinh",
                                   "cosh", "tanh",   nullptr};

// "Prove that", "Aratati ca": what follows is the claim.
const char* const kTriggers[] = {"prove that",
                                 "show that",
                                 "demonstrate that",
                                 "verify that",
                                 "establish that",
                                 "prove the inequality",
                                 "prove the identity",
                                 "prove",
                                 "aratati ca",
                                 "arata ca",
                                 "aratam ca",
                                 "arate ca",
                                 "demonstrati ca",
                                 "demonstreaza ca",
                                 "demonstram ca",
                                 "demonstreze ca",
                                 "demonstrati inegalitatea",
                                 "demonstrati egalitatea",
                                 "aratati inegalitatea",
                                 nullptr};

const char* const kInt[] = {"integer",  "integers", "intreg",   "intregi",
                            "intregul", "natural",  "naturals", "naturale",
                            "naturali", "whole",    nullptr};
const char* const kNatural[] = {"natural", "naturals", "naturale", "naturali",
                                nullptr};
const char* const kReal[] = {"real",     "reals",     "reale",     "reali",
                             "rational", "rationals", "rationale", nullptr};
const char* const kPositive[] = {"positive", "pozitiv",  "pozitive",
                                 "pozitivi", "pozitiva", nullptr};
const char* const kNonneg[] = {"nonnegative", "nenegativ",  "nenegative",
                               "nenegativi",  "nenegativa", nullptr};
const char* const kNonzero[] = {"nonzero", "nenul",  "nenule",
                                "nenuli",  "nenula", nullptr};

// Words before math in the claim part that make the math a condition, not
// what is to be proved: "for all $x > 0$", "where $a, b$ are reals".
const char* const kCondition[] = {
    "for",  "where", "whenever", "provided", "given",    "with",
    "when", "all",   "every",    "any",      "each",     "pentru",
    "unde", "cu",    "oricare",  "orice",    "oricarui", nullptr};

// Number of words of a phrase found at words[i], or 0.
size_t phrase_at(const std::vector<Tok>& t, size_t i, const char* phrase) {
  size_t n = 0;
  const char* p = phrase;
  while (*p) {
    const char* sp = strchr(p, ' ');
    size_t len = sp ? (size_t)(sp - p) : strlen(p);
    if (i + n >= t.size() || t[i + n].kind != T_WORD ||
        t[i + n].s != std::string(p, len)) {
      return 0;
    }
    n++;
    p += len + (sp ? 1 : 0);
  }
  return n;
}

bool is_ident(const std::string& s) {
  if (s.empty() || !isalpha((unsigned char)s[0])) {
    return false;
  }
  for (char c : s) {
    if (!isalnum((unsigned char)c) && c != '_') {
      return false;
    }
  }
  return true;
}

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(' ');
  if (b == std::string::npos) {
    return "";
  }
  size_t e = s.find_last_not_of(' ');
  return s.substr(b, e - b + 1);
}

// "a, b, c > 0" is three facts: the math of each, or just m.
std::vector<std::string> split_list(const std::string& m) {
  int depth = 0;
  for (size_t i = 0; i < m.size(); i++) {
    char c = m[i];
    depth += c == '(';
    depth -= c == ')';
    if (depth != 0 || (c != '<' && c != '>' && c != '=' && c != '!')) {
      continue;
    }
    std::string left = m.substr(0, i), rest = m.substr(i);
    if (left.find(',') == std::string::npos) {
      return {m};
    }
    std::vector<std::string> out;
    size_t b = 0;
    while (b <= left.size()) {
      size_t e = left.find(',', b);
      if (e == std::string::npos) {
        e = left.size();
      }
      std::string v = trim(left.substr(b, e - b));
      if (!is_ident(v)) {
        return {m};
      }
      out.push_back(v + " " + rest);
      b = e + 1;
    }
    return out;
  }
  return {m};
}

bool math_refused(const std::string& m) {
  std::string w;
  for (size_t i = 0; i <= m.size(); i++) {
    char c = i < m.size() ? m[i] : ' ';
    if (isalpha((unsigned char)c)) {
      w += (char)tolower((unsigned char)c);
      continue;
    }
    if (in(kMathRefuse, w)) {
      return true;
    }
    w.clear();
  }
  return false;
}

// One sentence or part of one, rebuilt as a single proof line.
struct Region {
  size_t b, e;  // token range
};

struct Reader {
  ProofSpec& s;
  std::string& why;
  // Variables declared integer: 'Z', or 'N' for natural numbers.
  std::map<std::string, char> ints;
  std::set<std::string> reals;
  std::set<std::string> hyps;  // de-duplicates "a > 0" said twice

  Reader(ProofSpec& spec, std::string& w) : s(spec), why(w) {}

  void hyp(const std::string& h) {
    if (hyps.insert(h).second) {
      s.hypotheses.push_back(h);
    }
  }

  // mode: 0 context (facts are hypotheses), 1 the claim part (one fact is
  // the goal, conditions are hypotheses), 2 after the claim (declarations
  // only). Returns false and sets why when the region cannot be read.
  bool read(const std::vector<Tok>& t, Region r, int mode, std::string& goal) {
    // Rebuild the line; each math span remembers the words before it.
    std::string line;

    struct Span {
      size_t b, e;
      std::vector<std::string> before;
      bool split = false;  // a later part of "a, b > 0"
    };

    std::vector<Span> spans;
    std::vector<std::string> words, all;
    for (size_t i = r.b; i < r.e; i++) {
      if (t[i].kind == T_WORD) {
        line += t[i].s + " ";
        words.push_back(t[i].s);
        all.push_back(t[i].s);
        continue;
      }
      if (t[i].kind != T_MATH) {
        continue;
      }
      if (math_refused(t[i].s)) {
        why = "the statement uses a function the judge does not model";
        return false;
      }
      std::vector<std::string> parts = split_list(t[i].s);
      for (size_t k = 0; k < parts.size(); k++) {
        if (k > 0) {
          line += ", ";
        }
        line += "$";
        spans.push_back({line.size(), 0, words, k > 0});
        line += parts[k];
        spans.back().e = line.size();
        line += "$ ";
      }
      words.clear();
    }
    // Type words describe the variables the region declares.
    bool integer = false, real = false, natural = false, positive = false,
         nonneg = false, nonzero = false;
    for (size_t i = 0; i < all.size(); i++) {
      const std::string& w = all[i];
      bool non = i > 0 && (all[i - 1] == "non" || all[i - 1] == "not");
      integer = integer || in(kInt, w);
      natural = natural || in(kNatural, w);
      real = real || in(kReal, w);
      if (w == "negative" && non) {
        nonneg = true;
      } else if (w == "zero" && non) {
        nonzero = true;
      } else if (w == "negative" || w == "negativ" || w == "negativi") {
        why = "the statement declares negative numbers";
        return false;
      }
      positive = positive || in(kPositive, w);
      nonneg = nonneg || in(kNonneg, w);
      nonzero = nonzero || in(kNonzero, w);
    }
    if (spans.empty()) {
      return true;
    }
    ProofGraph g;
    if (!proof_parse(line, g) || g.claims.empty()) {
      why = "a sentence of the statement does not parse";
      return false;
    }
    std::vector<std::string> declared;
    int goals = 0;
    for (const ProofClaim& c : g.claims) {
      // The span the claim came from: its column, counted in characters.
      size_t byte = 0;
      for (int col = 1; byte < line.size() && col < c.col; byte++) {
        col += ((unsigned char)line[byte] & 0xC0) != 0x80;
      }
      while (byte < line.size() && ((unsigned char)line[byte] & 0xC0) == 0x80) {
        byte++;
      }
      size_t k = 0;
      while (k + 1 < spans.size() && spans[k + 1].b <= byte) {
        k++;
      }
      bool condition = false;
      for (auto& w : spans[k].before) {
        condition = condition || in(kCondition, w);
      }
      // "a, b > 0" split in two: the second part shares the first's words.
      for (size_t j = k; j > 0 && spans[j].split; j--) {
        for (auto& w : spans[j - 1].before) {
          condition = condition || in(kCondition, w);
        }
      }
      const Statement& st = c.stmt;
      if (st.kind == S_DECL) {
        if (st.set == "->") {
          why = "the statement declares a function";
          return false;
        }
        declared.insert(declared.end(), st.vars.begin(), st.vars.end());
        if (st.set == "PP") {
          // "Let $p$ be a prime": p in PP, an integer.
          for (auto& v : st.vars) {
            hyp(v + " in PP");
          }
        }
        integer = integer || st.set == "ZZ" || st.set == "NN" || st.set == "PP";
        natural = natural || st.set == "NN";
        real = real || st.set == "RR" || st.set == "QQ";
        continue;
      }
      if (st.kind == S_EXPR) {
        const Node& root = st.expr.n[st.expr.root];
        if (root.k != N_VAR) {
          why = "the statement has math that is not a claim: " + c.math;
          return false;
        }
        declared.push_back(root.text);
        continue;
      }
      if (st.kind == S_MEM && !st.negated) {
        const Node& root = st.expr.n[st.expr.root];
        if (root.k == N_VAR && st.set != "CC") {
          declared.push_back(root.text);
          integer = integer || st.set == "ZZ" || st.set == "NN";
          natural = natural || st.set == "NN";
          real = real || st.set == "RR" || st.set == "QQ";
          continue;
        }
      }
      if (st.kind != S_CHAIN && st.kind != S_MEM) {
        why = "the statement has math that is not a claim: " + c.math;
        return false;
      }
      if (mode == 2) {
        why = "the statement states facts after its claim";
        return false;
      }
      if (mode == 1 && !condition) {
        goal = c.math;
        goals++;
        continue;
      }
      hyp(c.math);
    }
    if (goals > 1) {
      why = "the statement asks to prove more than one claim";
      return false;
    }
    if (!declared.empty()) {
      if (integer && real) {
        why = "the statement mixes integers and real numbers";
        return false;
      }
      for (auto& v : declared) {
        if (integer) {
          ints[v] = natural && ints[v] != 'Z' ? 'N' : 'Z';
        } else if (real) {
          reals.insert(v);
        }
        if (positive) {
          hyp(v + (integer ? " >= 1" : " > 0"));
        } else if (nonneg || natural) {
          hyp(v + " >= 0");
        }
        if (nonzero) {
          hyp(v + " != 0");
        }
      }
    }
    return true;
  }
};

// "there exist integers $a, b$ such that $a^2 + b^2 = 5$": the goal
// "exists a, b in ZZ: a^2 + b^2 = 5", or false with why.
const char* const kExistOpen[] = {"there exist", "there exists", "there is",
                                  "there are",   "exista",       "exist",
                                  nullptr};
const char* const kSuchThat[] = {
    "such that",    "so that",   "for which",   "satisfying", "with",
    "astfel incat", "astfel ca", "pentru care", "cu",         nullptr};

// "Find all real $x$ such that ...", "Solve the equation ...": the
// problem asks for every value of its unknown (proof_spec.find, 4o).
const char* const kFindOpen[] = {"find all",
                                 "determine all",
                                 "find every",
                                 "solve the equation",
                                 "solve in",
                                 "solve",
                                 "rezolvati ecuatia",
                                 "rezolvati in",
                                 "rezolvati",
                                 "determinati toate",
                                 "aflati toate",
                                 "gasiti toate",
                                 nullptr};

// "Find the minimum of $E$": the extreme value of an expression (4r).
// Each phrase ends right before the expression; the bool says maximum.
const std::pair<const char*, bool> kExtOpen[] = {
    {"find the minimum value of", false},
    {"find the maximum value of", true},
    {"find the least value of", false},
    {"find the greatest value of", true},
    {"find the smallest value of", false},
    {"find the largest value of", true},
    {"find the minimum of", false},
    {"find the maximum of", true},
    {"determine the minimum value of", false},
    {"determine the maximum value of", true},
    {"determine the minimum of", false},
    {"determine the maximum of", true},
    {"determinati valoarea minima a", false},
    {"determinati valoarea maxima a", true},
    {"aflati valoarea minima a", false},
    {"aflati valoarea maxima a", true},
    {"determinati minimul", false},
    {"determinati maximul", true},
    {"aflati minimul", false},
    {"aflati maximul", true},
    {nullptr, false},
};

// The unknowns of a "find all" sentence [b, e): the names before "such
// that" (or, with none, the one variable of its math).
bool find_unknowns(const std::vector<Tok>& t, size_t b, size_t e,
                   std::vector<std::string>& vars, std::string& why) {
  size_t cut = e;
  for (size_t i = b; i < e && cut == e; i++) {
    for (const char* const* p = kSuchThat; *p; p++) {
      if (phrase_at(t, i, *p) > 0) {
        cut = i;
        break;
      }
    }
  }
  std::set<std::string> all;
  for (size_t i = b; i < e; i++) {
    if (t[i].kind != T_MATH) {
      continue;
    }
    Statement st;
    ExprErr pe;
    if (!stmt_parse(t[i].s, st, pe)) {
      why = "the statement's math does not parse: " + t[i].s;
      return false;
    }
    if (i < cut && st.kind == S_DECL && st.set != "->") {
      vars.insert(vars.end(), st.vars.begin(), st.vars.end());
      continue;
    }
    if (i < cut && cut < e && st.kind == S_EXPR &&
        st.expr.n[st.expr.root].k == N_VAR) {
      vars.push_back(st.expr.n[st.expr.root].text);
      continue;
    }
    std::vector<const Expr*> es;
    if (st.kind == S_EXPR || st.kind == S_MEM) {
      es.push_back(&st.expr);
    }
    for (auto& c : st.any) {
      for (auto& x : c.terms) {
        es.push_back(&x);
      }
    }
    for (auto* x : es) {
      for (auto& v : expr_vars(*x)) {
        all.insert(v);
      }
    }
  }
  if (vars.empty() && all.size() == 1) {
    vars.push_back(*all.begin());
  }
  if (vars.empty()) {
    why = "the statement does not say which unknown to find";
    return false;
  }
  return true;
}

std::string region_line(const std::vector<Tok>& t, size_t b, size_t e) {
  std::string line;
  for (size_t i = b; i < e; i++) {
    if (t[i].kind == T_WORD) {
      line += t[i].s + " ";
    } else if (t[i].kind == T_MATH) {
      line += "$" + t[i].s + "$ ";
    }
  }
  return line;
}

bool read_exists(const std::vector<Tok>& t, size_t b, size_t e,
                 std::string& goal, std::string& why) {
  size_t cut = e, cut_len = 0;
  for (size_t i = b; i < e && cut == e; i++) {
    for (const char* const* p = kSuchThat; *p; p++) {
      size_t n = phrase_at(t, i, *p);
      if (n > 0) {
        cut = i;
        cut_len = n;
        break;
      }
    }
  }
  if (cut == e) {
    why = "the existence claim does not say what the numbers satisfy";
    return false;
  }
  // The numbers: their names and kind.
  std::vector<std::string> vars;
  bool integer = false, natural = false, positive = false, rational = false;
  for (size_t i = b; i < cut; i++) {
    if (t[i].kind == T_WORD) {
      integer = integer || in(kInt, t[i].s);
      natural = natural || in(kNatural, t[i].s);
      positive = positive || in(kPositive, t[i].s);
      rational = rational || t[i].s == "rational" || t[i].s == "rationals" ||
                 t[i].s == "rationale";
      continue;
    }
    if (t[i].kind != T_MATH) {
      continue;
    }
    Statement st;
    ExprErr pe;
    if (!stmt_parse(t[i].s, st, pe)) {
      why = "the numbers of the existence claim do not parse";
      return false;
    }
    if (st.kind == S_DECL) {
      vars.insert(vars.end(), st.vars.begin(), st.vars.end());
      integer = integer || st.set == "ZZ";
      natural = natural || st.set == "NN";
      rational = rational || st.set == "QQ";
    } else if (st.kind == S_EXPR && st.expr.n[st.expr.root].k == N_VAR) {
      vars.push_back(st.expr.n[st.expr.root].text);
    } else {
      why =
          "the existence claim names its numbers in a way the judge cannot "
          "read";
      return false;
    }
  }
  if (vars.empty()) {
    why = "the existence claim does not name its numbers";
    return false;
  }
  // What they satisfy: one claim.
  ProofGraph g;
  std::string line = region_line(t, cut + cut_len, e);
  if (!proof_parse(line, g) || g.claims.size() != 1 ||
      (g.claims[0].stmt.kind != S_CHAIN && g.claims[0].stmt.kind != S_MEM)) {
    why = "the existence claim must ask for one property the judge can read";
    return false;
  }
  std::string set;
  if (integer || natural) {
    set = positive ? "NN*" : (natural ? "NN" : "ZZ");
  } else if (rational) {
    set = "QQ";
  }
  goal = "exists ";
  for (size_t i = 0; i < vars.size(); i++) {
    goal += (i ? ", " : "") + vars[i];
  }
  goal += (set.empty() ? "" : " in " + set) + ": " + g.claims[0].math;
  return true;
}

}  // namespace

bool proof_spec_infer(const std::string& statement, ProofSpec& s,
                      std::string& why) {
  s = ProofSpec();
  std::vector<Tok> t;
  if (!tokenize(statement, t)) {
    why = "the statement has an unclosed '$'";
    return false;
  }
  // Exactly one "prove that": several parts, a) and b), stay with a person.
  size_t at = 0, after = 0;
  int found = 0;
  for (size_t i = 0; i < t.size(); i++) {
    for (const char* const* p = kTriggers; *p; p++) {
      size_t n = phrase_at(t, i, *p);
      // A bare "prove" counts only right before the math: "Prove $x > 0$."
      if (n > 0 && strcmp(*p, "prove") == 0 &&
          (i + 1 >= t.size() || t[i + 1].kind != T_MATH)) {
        n = 0;
      }
      if (n > 0) {
        found++;
        at = i;
        after = i + n;
        i += n - 1;
        break;
      }
    }
  }
  // "Find all x such that ...": no "prove that", one trigger to find.
  size_t find_len = 0;
  int ext = -1;  // 0 minimum, 1 maximum
  if (found == 0) {
    for (size_t i = 0; i < t.size() && find_len == 0; i++) {
      for (auto* p = kExtOpen; p->first; p++) {
        size_t n = phrase_at(t, i, p->first);
        if (n > 0) {
          at = i;
          after = i + n;
          find_len = n;
          found = 1;
          ext = p->second ? 1 : 0;
          break;
        }
      }
    }
    for (size_t i = 0; i < t.size() && find_len == 0; i++) {
      for (const char* const* p = kFindOpen; *p; p++) {
        size_t n = phrase_at(t, i, *p);
        if (n > 0) {
          at = i;
          after = i + n;
          find_len = n;
          found = 1;
          break;
        }
      }
    }
    // "in $RR$" names the domain: read it as the word it stands for.
    for (auto& tok : t) {
      if (tok.kind == T_MATH && find_len > 0) {
        std::string m = trim(tok.s);
        if (m == "RR" || m == "QQ") {
          tok = {T_WORD, "real"};
        } else if (m == "ZZ") {
          tok = {T_WORD, "integer"};
        } else if (m == "NN") {
          tok = {T_WORD, "natural"};
        }
      }
    }
  }
  if (found == 0) {
    // "Find all functions ...": say why, not just that nothing is proved.
    bool asks_more = false;
    for (size_t i = 0; i < t.size() && !asks_more; i++) {
      asks_more = t[i].kind == T_WORD && in(kRefuse, t[i].s);
    }
    why = asks_more ? "the statement asks for more than proving one closed "
                      "claim"
                    : "the statement does not say what to prove";
    return false;
  }
  if (found > 1) {
    why = "the statement asks to prove several things";
    return false;
  }
  // "Prove that there exist ...": an existence claim, proved by witnesses.
  size_t open_len = 0;
  for (const char* const* p = kExistOpen; *p && open_len == 0; p++) {
    open_len = phrase_at(t, after, *p);
  }
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i].kind != T_WORD ||
        (open_len > 0 && i >= after && i < after + open_len) ||
        (find_len > 0 && i >= at && i < after)) {
      continue;
    }
    if (in(kRefuse, t[i].s) || phrase_at(t, i, "there is") ||
        phrase_at(t, i, "there are") || phrase_at(t, i, "how many") ||
        phrase_at(t, i, "cel mai")) {
      why = "the statement asks for more than proving one closed claim";
      return false;
    }
  }
  Reader rd(s, why);
  std::string goal, none;
  // Sentences: before the claim, the claim's own, after it.
  size_t b = 0;
  for (size_t i = 0; i <= t.size(); i++) {
    if (i < t.size() && t[i].kind != T_BREAK) {
      continue;
    }
    if (i <= at) {
      // A sentence before the claim, ending at a break.
      if (!rd.read(t, {b, i}, 0, none)) {
        return false;
      }
    } else if (b <= at) {
      // The claim's sentence: the words before "prove that", any
      // "if ..., then" conditions, and the claim.
      if (!rd.read(t, {b, at}, 0, none)) {
        return false;
      }
      size_t from = after;
      if (find_len > 0 && ext >= 0) {
        // The expression right after the phrase, then its conditions.
        while (after < i && t[after].kind == T_WORD &&
               (t[after].s == "expresiei" || t[after].s == "expresia" ||
                t[after].s == "expression" || t[after].s == "the")) {
          after++;
        }
        if (after >= i || t[after].kind != T_MATH) {
          why = "the statement does not say which expression to optimize";
          return false;
        }
        Statement st;
        ExprErr pe;
        if (!stmt_parse(t[after].s, st, pe) || st.kind != S_EXPR) {
          why = "the expression to optimize is not one the judge can read";
          return false;
        }
        (ext == 1 ? s.maximize : s.minimize) = trim(t[after].s);
        if (!rd.read(t, {after + 1, i}, 0, none)) {
          return false;
        }
        b = i + 1;
        continue;
      }
      if (find_len > 0) {
        // Every fact of the sentence is a condition on the unknowns.
        if (!find_unknowns(t, after, i, s.find, why) ||
            !rd.read(t, {after, i}, 0, none)) {
          return false;
        }
        b = i + 1;
        continue;
      }
      if (open_len > 0) {
        if (!read_exists(t, after + open_len, i, goal, why)) {
          return false;
        }
        b = i + 1;
        continue;
      }
      if (from < i && t[from].kind == T_WORD &&
          (t[from].s == "if" || t[from].s == "daca")) {
        size_t then = from;
        while (then < i && !(t[then].kind == T_WORD &&
                             (t[then].s == "then" || t[then].s == "atunci"))) {
          then++;
        }
        if (then == i) {
          why = "the claim's condition has no \"then\"";
          return false;
        }
        if (!rd.read(t, {from + 1, then}, 0, none)) {
          return false;
        }
        from = then + 1;
      }
      if (!rd.read(t, {from, i}, 1, goal)) {
        return false;
      }
    } else if (!rd.read(t, {b, i}, 2, none)) {
      return false;
    }
    b = i + 1;
  }
  if (goal.empty() && s.find.empty() && s.minimize.empty() &&
      s.maximize.empty()) {
    why = "the statement's claim is not one the judge can read";
    return false;
  }
  if (!s.find.empty() && s.hypotheses.empty()) {
    why = "the statement does not say what the unknown satisfies";
    return false;
  }
  // Every variable an integer: the integer domain. Otherwise the integer
  // ones say so in hypotheses, as a setter would ("n in NN").
  std::set<std::string> vars;
  bool divides = false;
  std::vector<std::string> all = s.hypotheses;
  std::set<std::string> witnesses;
  std::string body = goal;
  if (goal.compare(0, 7, "exists ") == 0) {
    size_t colon = goal.find(':');
    std::string head = goal.substr(7, colon - 7);
    size_t in_at = head.find(" in ");
    head = head.substr(0, in_at);
    size_t p = 0;
    while (p <= head.size()) {
      size_t q = head.find(',', p);
      if (q == std::string::npos) {
        q = head.size();
      }
      witnesses.insert(trim(head.substr(p, q - p)));
      p = q + 1;
    }
    body = trim(goal.substr(colon + 1));
  }
  if (!body.empty()) {
    all.push_back(body);
  }
  for (auto& m : all) {
    ExprErr pe;
    Statement st;
    if (!stmt_parse(m, st, pe)) {
      why = "the statement's claims do not parse: " + m;
      return false;
    }
    auto add = [&](const Expr& x) {
      for (auto& v : expr_vars(x)) {
        if (!witnesses.count(v)) {
          vars.insert(v);
        }
      }
    };
    if (st.kind == S_MEM || st.kind == S_EXPR) {
      add(st.expr);
    }
    for (auto& c : st.any) {
      for (auto& x : c.terms) {
        add(x);
      }
      for (int op : c.ops) {
        divides = divides || op == R_DIV || op == R_NDIV || op == R_CONG;
      }
    }
  }
  // Divisibility is about integers: with no variable declared real, it
  // settles the domain ("Prove that $6 | n^3 - n$").
  bool every =
      (!rd.ints.empty() || (divides && rd.reals.empty())) && !vars.empty();
  for (auto& v : vars) {
    every = every && (rd.ints.count(v) > 0 || (divides && rd.reals.empty()));
  }
  s.goal = goal;
  s.integers = every;
  if (!every) {
    for (auto& kv : rd.ints) {
      rd.hyp(kv.first + (kv.second == 'N' ? " in NN" : " in ZZ"));
    }
  }
  // A prime named some other way ("for every prime $p > 3$") would be
  // lost: only "$p$ is a prime" and its kin declare one.
  bool declared_prime = false;
  for (auto& h : s.hypotheses) {
    declared_prime = declared_prime || h.find(" in PP") != std::string::npos;
  }
  // Every "prime" must be such a declaration: "is (an odd) prime", "be a
  // prime", or "$p$ un numar prim".
  static const char* const kBefore[] = {"a",     "an", "odd",   "un",
                                        "numar", "o",  "impar", nullptr};
  static const char* const kCop[] = {"is", "be",   "are",  "este",
                                     "e",  "sunt", nullptr};
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i].kind != T_WORD ||
        (t[i].s != "prime" && t[i].s != "prim" && t[i].s != "prima")) {
      continue;
    }
    size_t j = i;
    while (j > 0 && t[j - 1].kind == T_WORD && in(kBefore, t[j - 1].s)) {
      j--;
    }
    bool ok = declared_prime && j > 0 &&
              ((t[j - 1].kind == T_WORD && in(kCop, t[j - 1].s)) ||
               (t[j - 1].kind == T_MATH && j < i && t[j].s == "un"));
    if (!ok) {
      why =
          "the statement speaks of a prime it does not declare as "
          "\"$p$ is a prime\"";
      return false;
    }
  }
  return true;
}

std::string proof_spec_json(const ProofSpec& s) {
  std::string o = "{";
  if (!s.minimize.empty()) {
    o += "\"minimize\":" + json_quote(s.minimize) + ",";
  }
  if (!s.maximize.empty()) {
    o += "\"maximize\":" + json_quote(s.maximize) + ",";
  }
  if (!s.find.empty()) {
    o += "\"find\":[";
    for (size_t i = 0; i < s.find.size(); i++) {
      o += (i ? "," : "") + json_quote(s.find[i]);
    }
    o += "],";
  }
  o += "\"goal\":" + json_quote(s.goal) + ",\"hypotheses\":[";
  for (size_t i = 0; i < s.hypotheses.size(); i++) {
    o += (i ? "," : "") + json_quote(s.hypotheses[i]);
  }
  o += "],\"domain\":";
  o += s.integers ? "\"integer\"" : "\"real\"";
  return o + "}";
}

}  // namespace hm
