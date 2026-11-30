#include "proof_parse.h"

#include <algorithm>
#include <cstring>

#include "json.h"

namespace hm {

const char* proof_role_text(int role) {
  switch (role) {
    case PR_ASSUME:
      return "assume";
    case PR_CASE:
      return "case";
    default:
      return "derive";
  }
}

// ------------------------------------------------------------ text helpers

// Column (1-based, in characters) of byte offset b in a UTF-8 line.
static int col_of(const std::string& line, size_t b) {
  int c = 1;
  for (size_t i = 0; i < b && i < line.size(); i++) {
    if (((unsigned char)line[i] & 0xC0) != 0x80) {
      c++;
    }
  }
  return c;
}

// Math normalised to ASCII, remembering where each byte came from.
struct Norm {
  std::string s;
  std::vector<size_t> src;  // src[i]: byte offset in the line of s[i]
  size_t end = 0;           // byte offset just past the segment
};

struct Repl {
  const char* from;
  const char* to;
};

// Typed or pasted symbols that have an ASCII spelling in the grammar.
static const Repl kMathRepl[] = {
    {"\xCF\x80", " pi "},          // π
    {"\xC2\xB0", "*pi/180"},       // ° degrees
    {"\xE2\x88\x92", "-"},         // − minus sign
    {"\xC2\xB7", "*"},             // · middle dot
    {"\xE2\x8B\x85", "*"},         // ⋅ dot operator
    {"\xC3\x97", "*"},             // × times
    {"\xE2\x89\xA4", "<="},        // ≤
    {"\xE2\x89\xA5", ">="},        // ≥
    {"\xE2\x89\xA0", "!="},        // ≠
    {"\xE2\x87\x92", "=>"},        // ⇒
    {"\xE2\x87\x94", "<=>"},       // ⇔
    {"\xE2\x88\x88", " in "},      // ∈
    {"\xE2\x84\x9D", "RR"},        // ℝ
    {"\xE2\x84\xA4", "ZZ"},        // ℤ
    {"\xE2\x84\x95", "NN"},        // ℕ
    {"\xE2\x84\x9A", "QQ"},        // ℚ
    {"\xE2\x84\x82", "CC"},        // ℂ
    {"\xE2\x84\x99", "PP"},        // ℙ
    {"\xC2\xB2", "^2"},            // ²
    {"\xC2\xB3", "^3"},            // ³
    {"\xE2\x89\xA1", " equiv "},   // ≡
    {"\xE2\x89\xA2", " nequiv "},  // ≢
    {"\xE2\x88\xA3", "|"},         // ∣ divides
    {"\xE2\x88\xA4", "!|"},        // ∤ does not divide
    {"\xE2\x88\x89", " notin "},   // ∉
    {"\xE2\x88\x9A", " sqrt "},    // √
    {"\xE2\x88\x91", "sum"},       // ∑
    {"\xE2\x88\x8F", "prod"},      // ∏
    {"\xE2\x80\xA6", "..."},       // … ellipsis
    {"\xE2\x8B\xAF", "..."},       // ⋯ midline ellipsis
    {"\xE2\x86\x92", "->"},        // →
    {"{", "("},                    // LaTeX-style groups: a_{n+1}
    {"}", ")"},
};

static Norm normalize_math(const std::string& line, size_t b, size_t e) {
  Norm n;
  n.end = e;
  size_t i = b;
  while (i < e) {
    bool hit = false;
    for (auto& r : kMathRepl) {
      size_t len = strlen(r.from);
      if (i + len <= e && line.compare(i, len, r.from) == 0) {
        for (const char* t = r.to; *t; t++) {
          n.s += *t;
          n.src.push_back(i);
        }
        i += len;
        hit = true;
        break;
      }
    }
    if (!hit) {
      n.s += line[i];
      n.src.push_back(i);
      i++;
    }
  }
  return n;
}

static size_t norm_src(const Norm& n, int pos) {
  if (pos >= 0 && pos < (int)n.src.size()) {
    return n.src[pos];
  }
  return n.end;
}

struct Fold {
  const char* from;
  const char* to;
};

// Romanian diacritics (both comma and cedilla forms) and the symbols that
// matter in prose. Every other non-ASCII character becomes a space.
static const Fold kProseFold[] = {
    {"\xC4\x83", "a"},         {"\xC4\x82", "a"},  // ă Ă
    {"\xC3\xA2", "a"},         {"\xC3\x82", "a"},  // â Â
    {"\xC3\xAE", "i"},         {"\xC3\x8E", "i"},  // î Î
    {"\xC8\x99", "s"},         {"\xC8\x98", "s"},  // ș Ș
    {"\xC5\x9F", "s"},         {"\xC5\x9E", "s"},  // ş Ş
    {"\xC8\x9B", "t"},         {"\xC8\x9A", "t"},  // ț Ț
    {"\xC5\xA3", "t"},         {"\xC5\xA2", "t"},  // ţ Ţ
    {"\xE2\x87\x92", " => "},                      // ⇒
    {"\xE2\x87\x94", " <=> "},                     // ⇔
    {"\xE2\x88\x8E", " qed "},                     // ∎
};

static std::string fold_prose(const std::string& p) {
  std::string o;
  size_t i = 0;
  while (i < p.size()) {
    unsigned char c = p[i];
    if (c < 0x80) {
      o += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
      i++;
      continue;
    }
    bool hit = false;
    for (auto& f : kProseFold) {
      size_t len = strlen(f.from);
      if (p.compare(i, len, f.from) == 0) {
        o += f.to;
        i += len;
        hit = true;
        break;
      }
    }
    if (!hit) {
      o += ' ';
      i++;
      while (i < p.size() && ((unsigned char)p[i] & 0xC0) == 0x80) {
        i++;
      }
    }
  }
  return o;
}

std::string proof_fold_prose(const std::string& prose) {
  return fold_prose(prose);
}

struct Word {
  std::string w;
  size_t b;  // offset in the folded prose
  size_t e;
};

static bool is_alnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// Words of folded prose: letters and digits with inner dots ("1.2",
// "c.t.d"), plus the arrows "=>", "<=>" and "==>".
static std::vector<Word> words_of(const std::string& f) {
  std::vector<Word> v;
  size_t i = 0;
  while (i < f.size()) {
    if (is_alnum(f[i])) {
      size_t j = i;
      while (j < f.size() && (is_alnum(f[j]) || f[j] == '.')) {
        j++;
      }
      size_t k = j;
      while (k > i && f[k - 1] == '.') {
        k--;
      }
      v.push_back({f.substr(i, k - i), i, k});
      i = j;
      continue;
    }
    const char* arrows[] = {"<=>", "==>", "=>"};
    bool hit = false;
    for (const char* a : arrows) {
      size_t len = strlen(a);
      if (f.compare(i, len, a) == 0) {
        v.push_back({"=>", i, i + len});
        i += len;
        hit = true;
        break;
      }
    }
    if (!hit) {
      i++;
    }
  }
  return v;
}

static bool in_list(const std::string& w, const char* const* list) {
  for (; *list; list++) {
    if (w == *list) {
      return true;
    }
  }
  return false;
}

static const char* const kDerive[] = {
    "then",   "so",      "hence",   "thus",     "therefore", "get",
    "obtain", "follows", "implies", "gives",    "means",     "conclude",
    "have",   "atunci",  "deci",    "rezulta",  "obtinem",   "asadar",
    "avem",   "deducem", "adica",   "inseamna", "=>",        nullptr};

static const char* const kAssume[] = {
    "let",           "assume",  "suppose",    "given",
    "consider",      "for",     "denote",     "define",
    "set",           "fie",     "presupunem", "presupun",
    "consideram",    "pentru",  "notam",      "take",
    "taking",        "setting", "putting",    "substituting",
    "plugging",      "letting", "inlocuind",  "inlocuim",
    "luand",         "luam",    "punand",     "punem",
    "substitute",    "wlog",    "generality", "generalitatea",
    "generalitatii", "write",   "writing",    "scriem",
    "scriind",       nullptr};

static const char* const kCite[] = {"by",       "using",   "from", "via",
                                    "applying", "conform", "din",  "folosind",
                                    "aplicand", "cf",      nullptr};

static const char* const kQed[] = {"qed", "q.e.d", "ctd", "c.t.d", nullptr};

// Words that end a citation: "by AM-GM we get" cites "am-gm".
static const char* const kFiller[] = {"we",    "one", "it",   "this", "that",
                                      "which", "noi", "care", "ca",   nullptr};

static const char* const kClose[] = {
    "in all cases",   "in both cases",     "in each case",
    "in either case", "in toate cazurile", "in ambele cazuri",
    "in fiecare caz", "in oricare caz",    nullptr};

// Connector found in a stretch of prose before a math segment.
struct Connector {
  int role = -1;  // PR_ASSUME, PR_DERIVE or -1
  std::string cite;
};

static Connector read_connector(const std::string& folded,
                                const std::vector<Word>& ws, size_t from) {
  Connector c;
  int cite_at = -1;
  for (size_t i = from; i < ws.size(); i++) {
    const std::string& w = ws[i].w;
    // "Taking $x = 2$" picks a value, "taking square roots" does an
    // operation: words after the verb make it a deduction ("in", as in
    // "plugging in $x = 0$", does not).
    bool operation = (w == "taking" || w == "setting" || w == "putting" ||
                      w == "plugging" || w == "substituting" || w == "luand") &&
                     i + 1 < ws.size() && ws[i + 1].w != "in" &&
                     ws[i + 1].w != "that" && ws[i + 1].w != "now" &&
                     ws[i + 1].w != "again";
    if (in_list(w, kDerive) || operation) {
      c.role = PR_DERIVE;
    } else if (in_list(w, kAssume)) {
      c.role = PR_ASSUME;
    } else if (in_list(w, kCite)) {
      cite_at = (int)i;
    }
  }
  if (cite_at >= 0) {
    // The citation runs from the cite word to the next connector.
    size_t b = ws[cite_at].e, e = folded.size();
    for (size_t i = cite_at + 1; i < ws.size(); i++) {
      if (in_list(ws[i].w, kDerive) || in_list(ws[i].w, kAssume) ||
          in_list(ws[i].w, kFiller)) {
        e = ws[i].b;
        break;
      }
    }
    while (b < e && !is_alnum(folded[b])) {
      b++;
    }
    while (e > b && !is_alnum(folded[e - 1])) {
      e--;
    }
    c.cite = folded.substr(b, e - b);
    if (c.role < 0) {
      c.role = PR_DERIVE;
    }
  }
  return c;
}

static bool is_case_label(const std::string& w) {
  if (w.empty() || !is_alnum(w[0]) || w[0] > '9') {
    return false;
  }
  for (char c : w) {
    if (!(c >= '0' && c <= '9') && c != '.') {
      return false;
    }
  }
  return true;
}

// Splits math at top-level implication arrows. The first part keeps the
// segment's role; every later part is a claim derived "via arrow".
struct Part {
  Norm n;
  bool after_arrow;
};

static std::vector<Part> split_arrows(const Norm& n) {
  std::vector<Part> parts;
  Part cur{Norm(), false};
  cur.n.end = n.end;
  int depth = 0;
  size_t i = 0;
  while (i < n.s.size()) {
    char c = n.s[i];
    if (c == '(') {
      depth++;
    } else if (c == ')') {
      depth--;
    }
    size_t len = 0;
    if (depth == 0) {
      if (n.s.compare(i, 3, "<=>") == 0 || n.s.compare(i, 3, "==>") == 0) {
        len = 3;
      } else if (n.s.compare(i, 2, "=>") == 0) {
        len = 2;
      }
    }
    if (len > 0) {
      cur.n.end = n.src[i];
      parts.push_back(cur);
      cur = Part{Norm(), true};
      cur.n.end = n.end;
      i += len;
      continue;
    }
    cur.n.s += c;
    cur.n.src.push_back(n.src[i]);
    i++;
  }
  parts.push_back(cur);
  return parts;
}

static bool blank(const std::string& s) {
  for (char c : s) {
    if (c != ' ' && c != '\t') {
      return false;
    }
  }
  return true;
}

// --------------------------------------------------------------- the parse

// Consecutive words of ws, starting at index i, spell the phrase.
static bool phrase_at(const std::vector<Word>& ws, size_t i,
                      const char* phrase) {
  std::string p = phrase;
  size_t pos = 0;
  while (pos < p.size()) {
    size_t sp = p.find(' ', pos);
    if (sp == std::string::npos) {
      sp = p.size();
    }
    if (i >= ws.size() || ws[i].w != p.substr(pos, sp - pos)) {
      return false;
    }
    i++;
    pos = sp + 1;
  }
  return true;
}

// Number of words of the first phrase of the list found at index i, or 0.
static size_t phrase_len(const std::vector<Word>& ws, size_t i,
                         const char* const* list) {
  for (; *list; list++) {
    if (phrase_at(ws, i, *list)) {
      size_t n = 1;
      for (const char* c = *list; *c; c++) {
        n += *c == ' ';
      }
      return n;
    }
  }
  return 0;
}

static bool has_phrase(const std::vector<Word>& ws, const char* const* list) {
  for (size_t i = 0; i < ws.size(); i++) {
    if (phrase_len(ws, i, list) > 0) {
      return true;
    }
  }
  return false;
}

static const char* const kBase[] = {
    "base case",    "base step",     "basis step",  "basis",
    "base",         "cazul de baza", "caz de baza", "pasul de baza",
    "pas de baza",  "verificare",    "verificarea", "etapa de verificare",
    "initial case", "cazul initial", nullptr};

static const char* const kStep[] = {
    "inductive step",        "induction step",
    "inductive case",        "pasul inductiv",
    "pas inductiv",          "pasul de inductie",
    "etapa de inductie",     "etapa inductiva",
    "etapa de demonstratie", nullptr};

static const char* const kInductionClose[] = {
    "by induction",
    "prin inductie",
    "principle of induction",
    "principle of mathematical induction",
    "principiul inductiei",
    "principiului inductiei",
    "completes the induction",
    "induction is complete",
    "conform inductiei",
    "inductia este completa",
    nullptr};

static const char* const kInductionWord[] = {"induction", "inductie", nullptr};

static const char* const kInductionHyp[] = {
    "induction hypothesis", "inductive hypothesis", "induction assumption",
    "ipoteza de inductie",  "ipoteza inductiei",    nullptr};

// "On the contrary" is ordinary prose, so "the contrary" needs a verb.
static const char* const kContraOpen[] = {"for contradiction",
                                          "for the sake of contradiction",
                                          "for a contradiction",
                                          "to the contrary",
                                          "assume the contrary",
                                          "suppose the contrary",
                                          "suppose not",
                                          "assume not",
                                          "towards a contradiction",
                                          "prin absurd",
                                          "reducere la absurd",
                                          "presupunem contrariul",
                                          "presupun contrariul",
                                          nullptr};

static const char* const kContraClose[] = {
    "contradiction", "contradicts", "contradicting", "contradictory",
    "absurd",        "absurdity",   "impossible",    "contradictie",
    "contradictia",  "contrazice",  "imposibil",     nullptr};

static const char* const kCoprime[] = {"coprime",          "co prime",
                                       "relatively prime", "lowest terms",
                                       "irreducible",      "prime intre ele",
                                       "prime intre ei",   "ireductibila",
                                       "ireductibil",      nullptr};

// "Assume by contradiction that ...": these open a block only next to an
// assumption, since "so, by contradiction, x > 0" is a conclusion.
static const char* const kContraOpenWithAssume[] = {
    "by contradiction", "by way of contradiction",
    "for the purpose of contradiction", "to get a contradiction", nullptr};

// "We proceed by contradiction." on a line of its own: the next assumption
// opens the block.
static const char* const kContraAnnounce[] = {
    "by contradiction", "by way of contradiction", "prin reducere la absurd",
    "prin absurd", nullptr};

// A minimal counterexample: "take the smallest such $n$", "let $n$ be the
// least ...", "fie $n$ cel mai mic ...". ("Least" alone is "at least".)
static const char* const kExtremal[] = {
    "smallest", "the least", "minimal", "cel mai mic", "cea mai mica", nullptr};
// "Let $p$ be the smallest divisor of $n$ greater than $1$" (also "least
// divisor", "smallest factor", "cel mai mic divizor al lui").
static const char* const kLeastDivisor[] = {
    "smallest divisor of",        "least divisor of",
    "smallest factor of",         "least factor of",
    "cel mai mic divizor al lui", "cel mai mic divizor al",
    "cel mai mic divizor",        nullptr};

// "$n$ has no prime divisor", "$a$ has a prime divisor $p$".
static const char* const kNoPrimeDivisor[] = {"has no prime divisor",
                                              "has no prime divisors",
                                              "has no prime factor",
                                              "has no prime factors",
                                              "nu are niciun divizor prim",
                                              "nu are divizori primi",
                                              nullptr};
static const char* const kPrimeDivisor[] = {
    "has a prime divisor", "has a prime factor", "are un divizor prim",
    "are un factor prim", nullptr};

// Words that make such a line a counterexample on its own, with no
// "suppose not" before it.
static const char* const kCounterexample[] = {
    "counterexample", "counter example", "contraexemplu", "fails",
    "does not hold",  "is false",        "nu are loc",    "nu este adevarata",
    "este falsa",     "nu se verifica",  nullptr};

static const char* const kAux[] = {"must", "also",        "has",  "have",
                                   "to",   "necessarily", "too",  "trebuie",
                                   "sa",   "si",          nullptr};

static const char* const kCopula[] = {"is",   "are", "be",    "este",  "e",
                                      "sunt", "fie", "being", "fiind", nullptr};

static const char* const kEuclid[] = {"euclid",
                                      "is prime",
                                      "is a prime",
                                      "prime number",
                                      "este prim",
                                      "e prim",
                                      "fiind prim",
                                      "numar prim",
                                      "fundamental theorem of arithmetic",
                                      "teorema fundamentala a aritmeticii",
                                      "unique factorization",
                                      "factorizare unica",
                                      "factorizarii unice",
                                      nullptr};

// "is rational", "must also be even", "este irationala": the math before
// such words is turned into a membership or divisibility statement.
static bool predicate(const std::vector<Word>& ws, std::string& pre,
                      std::string& post) {
  size_t i = 0;
  bool copula = false;
  // Romanian puts the negation first: "$p$ nu este prim".
  bool neg_first = ws.size() >= 2 && ws[0].w == "nu" &&
                   (in_list(ws[1].w, kCopula) || in_list(ws[1].w, kAux));
  if (neg_first) {
    i = 1;
  }
  while (i < ws.size() &&
         (in_list(ws[i].w, kAux) || in_list(ws[i].w, kCopula))) {
    copula = copula || in_list(ws[i].w, kCopula);
    i++;
  }
  if (!copula) {
    // "Fie $p$ un numar prim": Romanian drops the copula after "fie".
    bool prime = ws.size() >= 2 && ws[0].w == "un" &&
                 (ws[1].w == "prim" ||
                  (ws.size() >= 3 && ws[1].w == "numar" && ws[2].w == "prim"));
    if (!prime) {
      return false;
    }
    pre = "";
    post = " in PP";
    return true;
  }
  bool neg = neg_first;
  if (i < ws.size() && (ws[i].w == "not" || ws[i].w == "nu")) {
    neg = true;
    i++;
  }
  while (i < ws.size() && in_list(ws[i].w, kAux)) {
    i++;
  }
  while (i < ws.size() && (ws[i].w == "an" || ws[i].w == "a" ||
                           ws[i].w == "un" || ws[i].w == "numar")) {
    i++;
  }
  if (i >= ws.size()) {
    return false;
  }
  const std::string& w = ws[i].w;
  auto starts = [&](const char* s) {
    return w.compare(0, strlen(s), s) == 0;
  };
  // "is a prime", "is an odd prime", "este (un numar) prim".
  bool prime = false;
  for (size_t k = i; k < ws.size() && k < i + 2; k++) {
    prime =
        prime || ws[k].w == "prime" || ws[k].w == "prim" || ws[k].w == "prima";
    // "$a$ are un divizor prim" (Romanian "has"), "is a prime factor of":
    // about a divisor of the number, not the number.
    const std::string& x = ws[k].w;
    if (x == "divisor" || x == "divisors" || x == "divizor" ||
        x == "divizori" || x == "factor" || x == "factors" || x == "factori") {
      return false;
    }
  }
  if (prime) {
    pre = "";
    post = neg ? " notin PP" : " in PP";
    return true;
  }
  if (starts("irational") || starts("irrational")) {
    pre = "(";
    post = neg ? ") in QQ" : ") notin QQ";
  } else if (starts("rational")) {
    pre = "(";
    post = neg ? ") notin QQ" : ") in QQ";
  } else if (w == "integer" || starts("intreg")) {
    pre = "(";
    post = neg ? ") notin ZZ" : ") in ZZ";
  } else if (w == "natural" || w == "naturala") {
    pre = "(";
    post = neg ? ") notin NN" : ") in NN";
  } else if (w == "even" || w == "par" || w == "para") {
    pre = neg ? "2 !| (" : "2 | (";
    post = ")";
  } else if (w == "odd" || w == "impar" || w == "impara") {
    pre = neg ? "2 | (" : "2 !| (";
    post = ")";
  } else {
    return false;
  }
  return true;
}

// "$x = 2$ works", "$x = 3$ is a solution".
static const char* const kWorks[] = {
    "works",         "work",          "satisfies", "satisfy",
    "is a solution", "are solutions", "verifica",  "verifica ecuatia",
    "este solutie",  "sunt solutii",  nullptr};

// The characteristic-equation method for linear recurrences.
static const char* const kCharacteristic[] = {
    "characteristic", "general solution", "for some constants",
    "caracteristica", "solutia generala", "pentru niste constante",
    nullptr};

// "$x^2 equiv 2$ has no solution": the relation never holds.
static const char* const kNoSolution[] = {
    "has no solution",   "has no solutions", "have no solution",
    "have no solutions", "is impossible",    "is never true",
    "never holds",       "nu are solutii",   "nu are solutie",
    "este imposibil",    "este imposibila",  nullptr};

// The pigeonhole principle, and the words that name its boxes ("$n$
// possible remainders", "$k$ colors").
static const char* const kPigeonhole[] = {"pigeonhole",
                                          "pigeon hole",
                                          "dirichlet",
                                          "principiul cutiei",
                                          "principiului cutiei",
                                          "principiul sertarelor",
                                          "principiului sertarelor",
                                          nullptr};

// Remainders in words: the words that name one, those that may stand
// between "the remainder of $n$ modulo $8$" and its values, and those just
// before a divisor ("when divided by $8$", "la împărțirea cu $8$").
static const char* const kRemainder[] = {
    "remainder", "remainders", "residue", "residues",  "rest",
    "restul",    "restului",   "resturi", "resturile", nullptr};
static const char* const kRemainderCopula[] = {
    "is",    "are",  "este", "e",      "sunt",   "can",  "be",   "poate",
    "fi",    "only", "doar", "either", "one",    "of",   "unul", "dintre",
    "equal", "to",   "egal", "cu",     "always", nullptr};

static const char* const kOfWords[] = {"of", "lui", "al",   "ale",
                                       "a",  "din", nullptr};

static bool divisor_words(const std::vector<Word>& ws) {
  size_t n = ws.size();
  if (n == 0) {
    return false;
  }
  const std::string& a = ws[n - 1].w;
  if (a == "modulo" || a == "mod") {
    return true;
  }
  if (n < 2) {
    return false;
  }
  const std::string& b = ws[n - 2].w;
  return (a == "by" && (b == "divided" || b == "division")) ||
         ((a == "cu" || a == "la" || a == "prin") && b.rfind("impart", 0) == 0);
}

static const char* const kPigeonBox[] = {
    "box",        "boxes",   "hole",       "holes",  "pigeonholes", "remainder",
    "remainders", "residue", "residues",   "class",  "classes",     "color",
    "colors",     "colour",  "colours",    "value",  "values",      "category",
    "categories", "group",   "groups",     "part",   "parts",       "region",
    "regions",    "square",  "squares",    "drawer", "drawers",     "pair",
    "pairs",      "subset",  "subsets",    "cutii",  "cutie",       "sertare",
    "sertar",     "resturi", "rest",       "clase",  "clasa",       "culori",
    "culoare",    "valori",  "valoare",    "grupe",  "parti",       "regiuni",
    "patrate",    "perechi", "submultimi", nullptr};
static const char* const kPigeonQualifier[] = {
    "possible", "different", "distinct", "posibile",
    "diferite", "distincte", nullptr};

static bool has_rel(const std::string& s) {
  return s.find_first_of("=<>|") != std::string::npos ||
         s.find("equiv") != std::string::npos ||
         s.find(" in ") != std::string::npos ||
         s.find(" notin ") != std::string::npos;
}

static const char* const kDivisibleBy[] = {"is divisible by",
                                           "divisible by",
                                           "is a multiple of",
                                           "multiple of",
                                           "este divizibil cu",
                                           "e divizibil cu",
                                           "divizibil cu",
                                           "se divide cu",
                                           "este multiplu de",
                                           "este multiplu al lui",
                                           nullptr};

static const char* const kNotDivisibleBy[] = {"is not divisible by",
                                              "not divisible by",
                                              "is not a multiple of",
                                              "nu este divizibil cu",
                                              "nu e divizibil cu",
                                              "nu se divide cu",
                                              nullptr};

static const char* const kDivides[] = {"divides", "divide", "il divide pe",
                                       nullptr};

static const char* const kNotDivides[] = {"does not divide", "nu divide",
                                          "nu il divide pe", nullptr};

// The prose between two math segments relates them by divisibility: 1 when
// the first is divisible by the second, 2 when the first divides the
// second, 0 otherwise. neg: "is not divisible by", "does not divide".
static int divisibility(const std::vector<Word>& ws, bool& neg) {
  auto whole = [&](const char* const* list) {
    return phrase_len(ws, 0, list) == ws.size() && !ws.empty();
  };
  neg = false;
  if (whole(kNotDivisibleBy)) {
    neg = true;
    return 1;
  }
  if (whole(kDivisibleBy)) {
    return 1;
  }
  if (whole(kNotDivides)) {
    neg = true;
    return 2;
  }
  if (whole(kDivides)) {
    return 2;
  }
  return 0;
}

// "$square$", "$qed$", "$∎$": an end-of-proof mark typed as math.
static bool qed_math(const std::string& s) {
  std::string t;
  for (char c : s) {
    if (c != ' ' && c != '\t') {
      t += (char)tolower((unsigned char)c);
    }
  }
  return t == "square" || t == "qed" || t == "blacksquare" || t == "box" ||
         t == "\xE2\x96\xA1" || t == "\xE2\x88\x8E" || t == "\xE2\x96\xA0";
}

// A Typst heading ("= Proof", "== Lemma 1") or a "//" comment: a title or a
// note to the reader, never part of the argument.
static bool title_line(const std::string& line) {
  size_t i = 0;
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
    i++;
  }
  if (line.compare(i, 2, "//") == 0) {
    return true;
  }
  size_t j = i;
  while (j < line.size() && line[j] == '=') {
    j++;
  }
  return j > i && j - i <= 6 && j < line.size() && line[j] == ' ';
}

struct Parser {
  ProofGraph& g;
  const ParseOpts* opts;
  std::vector<int> stack;       // open branches, root first
  std::vector<int> open_group;  // per branch: its open case group, or -1
  std::vector<int> ind_stack;   // open induction groups, innermost last
  bool contra_pending = false;  // "We argue by contradiction." just seen
  int last_close = 0;           // the last line that states a contradiction

  Parser(ProofGraph& graph, const ParseOpts* o) : g(graph), opts(o) {
    g = ProofGraph();
    g.branches.push_back(ProofBranch());
    stack.push_back(0);
    open_group.push_back(-1);
  }

  void error(int line, int col, const std::string& msg) {
    g.errors.push_back({line, col, msg});
  }

  int top() const {
    return stack.back();
  }

  bool on_stack(int b) const {
    return std::find(stack.begin(), stack.end(), b) != stack.end();
  }

  // Pops branches deeper than or as deep as d. Groups of branches deeper
  // than d close implicitly; a branch at exactly depth d is a sibling of
  // the case about to open, so its group stays open.
  void pop_to(int d) {
    while (g.branches[top()].depth >= d && top() != 0) {
      int b = top();
      if (g.branches[b].depth > d) {
        open_group[g.branches[b].parent] = -1;
      }
      stack.pop_back();
    }
    while (!ind_stack.empty() && !on_stack(g.groups[ind_stack.back()].parent)) {
      ind_stack.pop_back();
    }
  }

  // Depth of the innermost branch that is not a case: case labels count
  // from there ("Case 1" inside a contradiction block or an inductive step).
  int case_base() const {
    for (size_t i = stack.size(); i-- > 0;) {
      if (g.branches[stack[i]].kind != B_CASE) {
        return g.branches[stack[i]].depth;
      }
    }
    return 0;
  }

  int new_group(int parent, int kind, int line) {
    int gid = (int)g.groups.size();
    g.groups.push_back(ProofGroup());
    g.groups[gid].parent = parent;
    g.groups[gid].kind = kind;
    g.groups[gid].open_line = line;
    return gid;
  }

  void new_branch(int parent, int gid, int kind, int line,
                  const std::string& label) {
    ProofBranch b;
    b.parent = parent;
    b.depth = g.branches[parent].depth + 1;
    b.group = gid;
    b.line = line;
    b.kind = kind;
    b.label = label;
    int id = (int)g.branches.size();
    g.branches.push_back(b);
    open_group.push_back(-1);
    g.groups[gid].branches.push_back(id);
    stack.push_back(id);
  }

  void open_case(const std::string& label, int line) {
    int cur_depth = g.branches[top()].depth;
    int base = case_base();
    int d;
    if (!label.empty()) {
      d = base + 1;
      for (char c : label) {
        d += c == '.';
      }
      if (d > cur_depth + 1) {
        error(line, 1,
              "case " + label + " has no enclosing case " +
                  label.substr(0, label.rfind('.')));
        d = cur_depth + 1;
      }
    } else {
      d = cur_depth >= base + 1 ? cur_depth : base + 1;
    }
    if (d > PROOF_MAX_DEPTH) {
      error(line, 1,
            "cases are nested more than " + std::to_string(PROOF_MAX_DEPTH) +
                " levels deep");
      d = PROOF_MAX_DEPTH;
    }
    pop_to(d);
    int parent = top();
    int gid = open_group[parent];
    if (gid < 0) {
      gid = new_group(parent, G_CASES, line);
      open_group[parent] = gid;
    }
    new_branch(parent, gid, B_CASE, line, label);
  }

  void close_cases(int line) {
    if (top() == 0 || g.branches[top()].kind != B_CASE) {
      // "$n equiv 1, 3, 5, 7 (mod 8)$. In each case ...": the cases are
      // those of an earlier claim (a list of residues, a disjunction), not
      // a block; the phrase opens nothing to close, and the claim after it
      // is checked like any other.
      for (const ProofClaim& c : g.claims) {
        if (c.line < line && ((c.math.find("equiv") != std::string::npos &&
                               c.math.find(',') != std::string::npos) ||
                              c.math.find(" or ") != std::string::npos)) {
          return;
        }
      }
      error(line, 1, "nothing to close: no case is open");
      return;
    }
    int b = top();
    int gid = g.branches[b].group;
    int parent = g.branches[b].parent;
    pop_to(g.branches[b].depth);
    g.groups[gid].close_line = line;
    open_group[parent] = -1;
  }

  // A contradiction block: one branch, under the current one.
  void open_contra(int line) {
    if (g.branches[top()].depth >= PROOF_MAX_DEPTH) {
      error(line, 1,
            "blocks are nested more than " + std::to_string(PROOF_MAX_DEPTH) +
                " levels deep");
      return;
    }
    int parent = top();
    new_branch(parent, new_group(parent, G_CONTRA, line), B_CONTRA, line, "");
  }

  void close_contra(int line) {
    int b = top();
    g.groups[g.branches[b].group].close_line = line;
    pop_to(g.branches[b].depth);
  }

  void open_induction(int line) {
    ind_stack.push_back(new_group(top(), G_INDUCTION, line));
  }

  void open_ind_branch(int kind, int line) {
    if (ind_stack.empty()) {
      open_induction(line);
    }
    int gid = ind_stack.back();
    int parent = g.groups[gid].parent;
    if (g.branches[parent].depth >= PROOF_MAX_DEPTH) {
      error(line, 1, "an induction is nested too deeply");
      return;
    }
    pop_to(g.branches[parent].depth + 1);
    new_branch(parent, gid, kind, line, "");
  }

  void close_induction(int line) {
    int gid = ind_stack.back();
    pop_to(g.branches[g.groups[gid].parent].depth + 1);
    g.groups[gid].close_line = line;
    if (!ind_stack.empty() && ind_stack.back() == gid) {
      ind_stack.pop_back();
    }
  }

  void add_claims(const std::string& line, int lno, const Norm& n, int role,
                  const std::string& cite, int& prev_role) {
    std::vector<Part> parts = split_arrows(n);
    for (size_t q = 0; q < parts.size(); q++) {
      Part& p = parts[q];
      if (blank(p.n.s)) {
        // "$=> x = 2$" starts with an arrow: nothing before it to claim.
        if (q == 0 && parts.size() > 1) {
          continue;
        }
        error(lno, col_of(line, p.n.end),
              q > 0 ? "missing math after the arrow" : "empty math");
        continue;
      }
      if ((int)g.claims.size() >= PROOF_MAX_CLAIMS) {
        error(lno, 1,
              "the proof has more than " + std::to_string(PROOF_MAX_CLAIMS) +
                  " claims");
        return;
      }
      ProofClaim c;
      c.line = lno;
      size_t first = 0;
      while (first < p.n.s.size() && p.n.s[first] == ' ') {
        first++;
      }
      c.col = col_of(line, p.n.src[first]);
      c.role = q == 0 && !p.after_arrow ? role : PR_DERIVE;
      c.via_arrow = p.after_arrow;
      c.branch = top();
      c.math = p.n.s.substr(first);
      c.cite = cite;
      ExprErr err;
      if (!stmt_parse(p.n.s, c.stmt, err, opts)) {
        error(lno, col_of(line, norm_src(p.n, err.pos)), err.msg);
        prev_role = c.role;
        continue;
      }
      g.claims.push_back(std::move(c));
      prev_role = g.claims.back().role;
    }
  }

  void parse_line(const std::string& line, int lno) {
    // Prose and math alternate; "\$" is a literal dollar sign in prose.
    std::vector<std::pair<size_t, size_t>> prose, math;
    size_t i = 0, start = 0;
    bool in_math = false;
    size_t open_at = 0;
    while (i < line.size()) {
      if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == '$') {
        i += 2;
        continue;
      }
      if (line[i] == '$') {
        if (in_math) {
          math.push_back({start, i});
        } else {
          prose.push_back({start, i});
          open_at = i;
        }
        in_math = !in_math;
        start = i + 1;
      }
      i++;
    }
    if (in_math) {
      error(lno, col_of(line, open_at),
            "unclosed '$': math must end with a second '$'");
      prose.push_back({open_at, line.size()});
    } else {
      prose.push_back({start, line.size()});
    }

    std::vector<std::vector<Word>> pw;  // words of each prose chunk
    std::vector<std::string> pf;        // each prose chunk, folded
    std::vector<Word> all;
    for (auto& pr : prose) {
      pf.push_back(fold_prose(line.substr(pr.first, pr.second - pr.first)));
      pw.push_back(words_of(pf.back()));
      all.insert(all.end(), pw.back().begin(), pw.back().end());
    }
    const std::string& f0 = pf[0];
    const std::vector<Word>& w0 = pw[0];
    size_t skip = 0;
    bool case_line = false;
    for (auto& w : all) {
      if (in_list(w.w, kQed)) {
        g.qed_line = lno;
      }
    }

    // Induction structure: a conclusion closes the open induction first.
    bool hyp = has_phrase(all, kInductionHyp);
    bool ind_word = has_phrase(all, kInductionWord) && !hyp;
    size_t base_len = phrase_len(w0, 0, kBase);
    size_t step_len = phrase_len(w0, 0, kStep);
    // Inside an induction, without the labels: "For $n = 1$ ..." is the
    // base case, "Assume that ..." the inductive step (its "assume" stays,
    // so the claim is still the hypothesis).
    bool word_step = false, word_base = false;
    if (!ind_stack.empty() && base_len == 0 && step_len == 0 && !hyp &&
        !w0.empty() && !math.empty() && !has_phrase(all, kContraOpen) &&
        !contra_pending) {
      const std::string& w = w0[0].w;
      std::string m0 =
          line.substr(math[0].first, math[0].second - math[0].first);
      size_t eq = m0.find('=');
      bool value = eq != std::string::npos &&
                   m0.find_first_of("<>!", 0) == std::string::npos;
      if (value) {
        std::string lhs = m0.substr(0, eq), rhs = m0.substr(eq + 1);
        auto trim = [](std::string s) {
          size_t a = s.find_first_not_of(' '), z = s.find_last_not_of(' ');
          return a == std::string::npos ? std::string()
                                        : s.substr(a, z - a + 1);
        };
        lhs = trim(lhs);
        rhs = trim(rhs);
        value = lhs.size() == 1 && isalpha((unsigned char)lhs[0]) &&
                !rhs.empty() &&
                rhs.find_first_not_of("-0123456789") == std::string::npos;
      }
      if ((w == "for" || w == "when" || w == "pentru") && w0.size() == 1 &&
          value) {
        word_base = true;
      } else if (w == "assume" || w == "suppose" || w == "presupunem" ||
                 w == "presupun") {
        word_step = true;
      }
    }
    bool ind_marker = false;
    // "..., which completes the induction" after the step's math closes
    // the induction once the line is read; before any math, at once.
    bool close_later =
        !math.empty() && has_phrase(pw.back(), kInductionClose) &&
        !has_phrase(pw[0], kInductionClose) && !word_base && !word_step;
    if (!ind_stack.empty() && base_len == 0 && step_len == 0 && !hyp &&
        !g.groups[ind_stack.back()].branches.empty() && !close_later &&
        has_phrase(all, kInductionClose)) {
      close_induction(lno);
    } else if (ind_word && base_len == 0 && step_len == 0 &&
               ind_stack.empty()) {
      // "We prove $P(n)$ by induction on $n$."
      open_induction(lno);
      ind_marker = true;
    }

    // Line markers: closing phrases first, then case openers.
    size_t lead = 0;
    while (lead < f0.size() && !is_alnum(f0[lead])) {
      lead++;
    }
    for (const char* const* c = kClose; *c; c++) {
      size_t len = strlen(*c);
      if (f0.compare(lead, len, *c) == 0 &&
          (lead + len == f0.size() || !is_alnum(f0[lead + len]))) {
        close_cases(lno);
        while (skip < w0.size() && w0[skip].e <= lead + len) {
          skip++;
        }
        break;
      }
    }
    if (skip == 0 && base_len > 0) {
      open_ind_branch(B_BASE, lno);
      skip = base_len;
    } else if (skip == 0 && step_len > 0) {
      open_ind_branch(B_STEP, lno);
      skip = step_len;
    } else if (skip == 0 && word_base) {
      open_ind_branch(B_BASE, lno);
    } else if (skip == 0 && word_step) {
      open_ind_branch(B_STEP, lno);
    } else if (skip == 0 && !w0.empty()) {
      const std::string& w = w0[0].w;
      if (w == "case" || w == "cazul" || w == "caz") {
        std::string label;
        skip = 1;
        if (w0.size() > 1 && is_case_label(w0[1].w)) {
          label = w0[1].w;
          skip = 2;
        }
        open_case(label, lno);
        case_line = true;
      } else if (w == "if" || w == "daca" || w == "otherwise" ||
                 w == "altfel" || w == "else") {
        open_case("", lno);
        case_line = true;
        skip = 1;
      }
    }
    // "Suppose, for contradiction, that ...": the line's assumptions open a
    // block that lasts until a line states the contradiction.
    std::vector<Word> before_math;
    for (size_t j = 0; j < pw.size(); j++) {
      if (j < math.size() || math.empty()) {
        before_math.insert(before_math.end(), pw[j].begin(), pw[j].end());
      }
    }
    bool assumes = false;
    for (auto& w : before_math) {
      assumes = assumes || in_list(w.w, kAssume);
    }
    bool contra_open = false;
    bool named = has_phrase(before_math, kContraOpen);
    bool extremal = has_phrase(all, kExtremal);
    bool supposes = false;
    for (auto& w : before_math) {
      supposes = supposes || w.w == "suppose" || w.w == "assume" ||
                 w.w == "presupunem" || w.w == "presupun";
    }
    bool in_contra = top() != 0 && g.branches[top()].kind == B_CONTRA;
    // ... and only when it states something to refute: a relation or a
    // property ("$p$ is not prime"), not a bare name ("Suppose $N$ is the
    // largest even integer").
    if (supposes) {
      bool states = false;
      for (size_t j = 0; j < math.size(); j++) {
        std::string pre, post;
        std::string m =
            line.substr(math[j].first, math[j].second - math[j].first);
        states = states || has_rel(m) || m.find("in ") != std::string::npos ||
                 (j + 1 < pw.size() && predicate(pw[j + 1], pre, post));
      }
      supposes = states;
    }
    bool opens = named || (assumes && !math.empty() &&
                           (contra_pending ||
                            has_phrase(before_math, kContraOpenWithAssume) ||
                            (extremal && has_phrase(all, kCounterexample)) ||
                            (supposes && !in_contra && last_close > lno)));
    if (!math.empty() || named) {
      contra_pending = false;
    } else if (has_phrase(all, kContraAnnounce)) {
      contra_pending = true;
    }
    if (!case_line && opens) {
      open_contra(lno);
      contra_open = top() != 0 && g.branches[top()].kind == B_CONTRA &&
                    g.branches[top()].line == lno;
    }
    // "Let $n$ be the smallest ...": the block's counterexample is chosen
    // least; the first math that is a single name is the variable.
    if (extremal && top() != 0 && g.branches[top()].kind == B_CONTRA &&
        g.branches[top()].minimal.empty()) {
      for (auto& m : math) {
        std::string v = line.substr(m.first, m.second - m.first);
        size_t b0 = v.find_first_not_of(" \t");
        size_t e0 = v.find_last_not_of(" \t");
        v = b0 == std::string::npos ? "" : v.substr(b0, e0 - b0 + 1);
        bool name = !v.empty() && isalpha((unsigned char)v[0]);
        for (char c : v) {
          name = name && (isalnum((unsigned char)c) || c == '_');
        }
        if (name) {
          g.branches[top()].minimal = v;
          break;
        }
      }
    }

    // "$x = 2$ or $x = 3$": math joined only by "or"/"sau" in prose is one
    // disjunction, so the segments merge before roles are assigned.
    struct Seg {
      Norm n;
      size_t prose_idx;  // prose chunk just before this segment
    };

    // "$sqrt(2)$ is irrational", "$n$ is even"; "both $a$ and $b$ are even"
    // gives the predicate to every segment of the list.
    std::vector<std::string> pres(math.size()), posts(math.size());
    std::vector<bool> has_pred(math.size(), false);
    for (size_t j = math.size(); j-- > 0;) {
      has_pred[j] = predicate(pw[j + 1], pres[j], posts[j]);
      if (!has_pred[j] && j + 1 < math.size() && has_pred[j + 1] &&
          pw[j + 1].size() == 1 &&
          (pw[j + 1][0].w == "and" || pw[j + 1][0].w == "si")) {
        has_pred[j] = true;
        pres[j] = pres[j + 1];
        posts[j] = posts[j + 1];
      }
    }

    std::vector<Seg> segs;
    for (size_t j = 0; j < math.size(); j++) {
      Norm n = normalize_math(line, math[j].first, math[j].second);
      if (qed_math(n.s)) {
        g.qed_line = lno;
        continue;
      }
      const std::string& pre = pres[j];
      const std::string& post = posts[j];
      bool rel = n.s.find_first_of("=<>|") != std::string::npos ||
                 n.s.find(" in ") != std::string::npos ||
                 n.s.find(" notin ") != std::string::npos;
      if (!rel && has_pred[j]) {
        Norm m;
        m.end = n.end;
        size_t at = n.src.empty() ? math[j].first : n.src[0];
        for (char c : pre) {
          m.s += c;
          m.src.push_back(at);
        }
        m.s += n.s;
        m.src.insert(m.src.end(), n.src.begin(), n.src.end());
        for (char c : post) {
          m.s += c;
          m.src.push_back(n.end);
        }
        n = m;
      }
      bool neg = false;
      int dv = j > 0 && !segs.empty() ? divisibility(pw[j], neg) : 0;
      if (dv != 0 && !has_rel(segs.back().n.s) && !has_rel(n.s)) {
        // "$a$ is divisible by $b$": b | a. "$a$ divides $b$": a | b.
        Norm prev = segs.back().n;
        const Norm& d = dv == 1 ? n : prev;
        const Norm& m = dv == 1 ? prev : n;
        Norm out;
        size_t at = prev.src.empty() ? prose[j].first : prev.src[0];
        auto put = [&](const std::string& s, size_t pos) {
          for (char c : s) {
            out.s += c;
            out.src.push_back(pos);
          }
        };
        auto add = [&](const Norm& x) {
          out.s += x.s;
          out.src.insert(out.src.end(), x.src.begin(), x.src.end());
        };
        put("(", at);
        add(d);
        put(neg ? ") !| (" : ") | (", prose[j].first);
        add(m);
        put(")", n.end);
        out.end = n.end;
        segs.back().n = out;
        continue;
      }
      if (j > 0 && !segs.empty() && pw[j].size() == 1 &&
          (pw[j][0].w == "or" || pw[j][0].w == "sau") &&
          has_rel(segs.back().n.s) && has_rel(n.s)) {
        Norm& prev = segs.back().n;
        for (char c : std::string(" or ")) {
          prev.s += c;
          prev.src.push_back(prose[j].first);
        }
        prev.s += n.s;
        prev.src.insert(prev.src.end(), n.src.begin(), n.src.end());
        prev.end = n.end;
        continue;
      }
      segs.push_back({n, j});
    }

    // "$x^2 equiv 2$ has no solution": the negated relation is the claim.
    for (auto& sg : segs) {
      if (sg.prose_idx + 1 >= pw.size() ||
          phrase_len(pw[sg.prose_idx + 1], 0, kNoSolution) == 0) {
        continue;
      }
      std::string& s = sg.n.s;
      size_t at = s.find(" equiv ");
      if (at != std::string::npos &&
          s.find("equiv", at + 6) == std::string::npos &&
          s.find(" or ") == std::string::npos) {
        s.insert(at + 1, "n");
        sg.n.src.insert(sg.n.src.begin() + (long)at + 1, sg.n.src[at + 1]);
        continue;
      }
      // A single "=": not <=, >= or !=.
      size_t eq = s.find('=');
      if (eq != std::string::npos && s.find('=', eq + 1) == std::string::npos &&
          (eq == 0 ||
           (s[eq - 1] != '<' && s[eq - 1] != '>' && s[eq - 1] != '!')) &&
          s.find_first_of("<>|") == std::string::npos &&
          s.find(" or ") == std::string::npos) {
        s.insert(eq, "!");
        sg.n.src.insert(sg.n.src.begin() + (long)eq, sg.n.src[eq]);
      }
    }

    // "Modulo $3$, $x^2 equiv 2$": the prose names the modulus of the
    // congruences on the line that do not have one.
    for (size_t j = 0; j < segs.size(); j++) {
      const std::vector<Word>& before = pw[segs[j].prose_idx];
      if (before.empty() ||
          (before.back().w != "modulo" && before.back().w != "mod") ||
          has_rel(segs[j].n.s)) {
        continue;
      }
      std::string m = segs[j].n.s;
      bool used = false;
      for (size_t k = 0; k < segs.size(); k++) {
        Norm& o = segs[k].n;
        if (k == j || o.s.find("equiv") == std::string::npos ||
            o.s.find("mod") != std::string::npos) {
          continue;
        }
        for (char c : " (mod " + m + ")") {
          o.s += c;
          o.src.push_back(o.end);
        }
        used = true;
      }
      if (used) {
        segs.erase(segs.begin() + (long)j);
      }
      break;
    }

    // "Let $p$ be the smallest divisor of $n$ greater than $1$": the claims
    // p | n and p > 1, which describe p (it exists when n > 1).
    std::string least_of;
    if (has_phrase(all, kLeastDivisor) && segs.size() >= 2 &&
        !has_rel(segs[0].n.s) && !has_rel(segs[1].n.s)) {
      auto trimmed = [](const std::string& s) {
        size_t b0 = s.find_first_not_of(' ');
        size_t e0 = s.find_last_not_of(' ');
        return b0 == std::string::npos ? std::string()
                                       : s.substr(b0, e0 - b0 + 1);
      };
      std::string p = trimmed(segs[0].n.s), n = trimmed(segs[1].n.s);
      bool name = !p.empty() && isalpha((unsigned char)p[0]);
      for (char c : p) {
        name = name && (isalnum((unsigned char)c) || c == '_');
      }
      if (name && !n.empty()) {
        size_t used = 2;
        if (segs.size() >= 3 && trimmed(segs[2].n.s) == "1") {
          used = 3;
        }
        auto make = [&](const std::string& s, const Norm& at) {
          Norm o;
          size_t pos = at.src.empty() ? 0 : at.src[0];
          for (char c : s) {
            o.s += c;
            o.src.push_back(pos);
          }
          o.end = at.end;
          return o;
        };
        Norm dv = make(p + " | (" + n + ")", segs[0].n);
        Norm gt = make(p + " > 1", segs[1].n);
        segs[0].n = dv;
        segs[1].n = gt;
        segs.erase(segs.begin() + 2, segs.begin() + (long)used);
        least_of = n;
      }
    }

    // Remainders in words: "$n^2$ leaves remainder $1$ when divided by $8$",
    // "$n^2$ dă restul $1$ la împărțirea cu $8$", "the remainder of $n$
    // modulo $8$ is $1$, $3$, $5$ or $7$", "restul împărțirii lui $n$ la $8$
    // este $1$, $3$, $5$ sau $7$". The math becomes A equiv r1, r2 (mod M).
    for (size_t j = 0; j < segs.size(); j++) {
      auto next = [&](size_t k) {  // segs k and k + 1 are neighbours
        return k + 1 < segs.size() &&
               segs[k + 1].prose_idx == segs[k].prose_idx + 1;
      };
      auto between = [&](size_t k) -> const std::vector<Word>& {
        return pw[segs[k + 1].prose_idx];  // prose before seg k + 1
      };
      // A list of residues from seg k: "$1$, $3$, $5$ or $7$".
      auto residues = [&](size_t k, std::string& out) {
        size_t e = k;
        while (true) {
          const std::string& s = segs[e].n.s;
          if (s.find_first_not_of("0123456789- ") != std::string::npos ||
              s.find_first_of("0123456789") == std::string::npos) {
            return k;  // not a number: no list
          }
          out += (e > k ? ", " : "") + s;
          if (!next(e)) {
            return e + 1;
          }
          const std::vector<Word>& sep = between(e);
          bool list = sep.empty() || (sep.size() == 1 &&
                                      (sep[0].w == "or" || sep[0].w == "sau" ||
                                       sep[0].w == "and" || sep[0].w == "si"));
          if (!list) {
            return e + 1;
          }
          e++;
        }
      };
      if (has_rel(segs[j].n.s) || !next(j)) {
        continue;
      }
      std::string a = segs[j].n.s, r, m;
      size_t last = 0;  // one past the last seg used
      const std::vector<Word>& before = pw[segs[j].prose_idx];
      const std::vector<Word>& mid = between(j);
      // "the square of $n$ leaves ...", "pătratul lui $n$ dă ...": the
      // remainder is that of a word before the math, not of the math.
      bool object = !before.empty() && in_list(before.back().w, kOfWords);
      if (!object && has_phrase(mid, kRemainder) &&
          (in_list(mid.back().w, kRemainder) || mid.back().w == "of")) {
        // A, remainder r..., divided by M.
        size_t e = residues(j + 1, r);
        if (e > j + 1 && e < segs.size() &&
            segs[e].prose_idx == segs[e - 1].prose_idx + 1 &&
            divisor_words(pw[segs[e].prose_idx]) && !has_rel(segs[e].n.s)) {
          m = segs[e].n.s;
          last = e + 1;
        }
      } else if (has_phrase(before, kRemainder) && !before.empty() &&
                 (before.back().w == "of" || before.back().w == "lui") &&
                 !has_rel(segs[j + 1].n.s) && next(j + 1)) {
        // The remainder of A divided by M is r....
        bool division = false;
        for (auto& w : before) {
          division = division || w.w.rfind("impart", 0) == 0;
        }
        bool by = divisor_words(mid) ||
                  (division && mid.size() == 1 && mid[0].w == "la");
        bool copula = !between(j + 1).empty();
        for (auto& w : between(j + 1)) {
          copula = copula && in_list(w.w, kRemainderCopula);
        }
        size_t e = by && copula ? residues(j + 2, r) : j + 2;
        if (e > j + 2) {
          m = segs[j + 1].n.s;
          last = e;
        }
      }
      if (last == 0) {
        continue;
      }
      Norm out;
      size_t at = segs[j].n.src.empty() ? 0 : segs[j].n.src[0];
      for (char c : "(" + a + ") equiv " + r + " (mod " + m + ")") {
        out.s += c;
        out.src.push_back(at);
      }
      out.end = segs[last - 1].n.end;
      segs[j].n = out;
      segs.erase(segs.begin() + (long)j + 1, segs.begin() + (long)last);
    }

    // "By the pigeonhole principle, $n + 1$ numbers have $n$ possible
    // remainders, so two of them share one": the math becomes N > k (m - 1).
    std::string pigeon;
    if (has_phrase(all, kPigeonhole) && !segs.empty()) {
      int obj = -1, box = -1, least = -1;
      bool ok = true;
      for (size_t j = 0; j < segs.size() && ok; j++) {
        const Seg& sg = segs[j];
        ok = !has_rel(sg.n.s);
        const std::vector<Word>& before = pw[sg.prose_idx];
        const std::vector<Word>* after =
            sg.prose_idx + 1 < pw.size() ? &pw[sg.prose_idx + 1] : nullptr;
        size_t nb = before.size();
        // "remainders modulo $4$", "la împărțirea cu $4$": a modulus, not a
        // count.
        if (ok && divisor_words(before)) {
          continue;
        }
        bool at_least = nb > 0 && ((before[nb - 1].w == "least") ||
                                   (before[nb - 1].w == "putin" && nb > 1 &&
                                    before[nb - 2].w == "cel"));
        bool is_box = false;
        if (after) {
          for (auto& w : *after) {
            if (in_list(w.w, kPigeonQualifier)) {
              continue;
            }
            is_box = in_list(w.w, kPigeonBox);
            break;
          }
        }
        int& slot = at_least ? least : is_box ? box : obj;
        ok = ok && slot < 0;
        slot = (int)j;
      }
      std::string m;
      if (least >= 0) {
        m = segs[least].n.s;
      } else {
        for (auto& w : all) {
          if (!m.empty()) {
            break;
          }
          if (w.w == "two" || w.w == "doi" || w.w == "doua" || w.w == "same" ||
              w.w == "acelasi" || w.w == "aceeasi" || w.w == "aceeasi") {
            m = "2";
          } else if (w.w == "three" || w.w == "trei") {
            m = "3";
          } else if (w.w == "four" || w.w == "patru") {
            m = "4";
          }
        }
      }
      if (ok && obj >= 0 && box >= 0 && !m.empty()) {
        const Norm& a = segs[obj].n;
        const Norm& k = segs[box].n;
        Norm out;
        size_t at = segs[0].n.src.empty() ? 0 : segs[0].n.src[0];
        auto put = [&](const std::string& s) {
          for (char c : s) {
            out.s += c;
            out.src.push_back(at);
          }
        };
        put("(" + a.s + ") > (" + k.s + ") ((" + m + ") - 1)");
        out.end = segs.back().n.end;
        pigeon = a.s + " objects, " + k.s + " boxes, at least " + m;
        Seg one{out, segs[0].prose_idx};
        segs.assign(1, one);
      }
    }

    // "$n$ has no prime divisor" marks n; "$a$ has a prime divisor $p$"
    // becomes p | a with p a new prime (4zc).
    std::vector<std::string> seg_noprime(segs.size()), seg_pdiv(segs.size());
    for (size_t j = 0; j < segs.size(); j++) {
      size_t after = segs[j].prose_idx + 1;
      if (after >= pw.size()) {
        continue;
      }
      const std::string& s = segs[j].n.s;
      size_t b0 = s.find_first_not_of(' ');
      size_t e0 = b0 == std::string::npos ? b0 : b0;
      while (e0 != std::string::npos && e0 < s.size() &&
             (isalnum((unsigned char)s[e0]) || s[e0] == '_')) {
        e0++;
      }
      std::string name0 =
          b0 == std::string::npos ? std::string() : s.substr(b0, e0 - b0);
      if (name0.empty() || !isalpha((unsigned char)name0[0])) {
        continue;
      }
      if (phrase_len(pw[after], 0, kNoPrimeDivisor) > 0) {
        seg_noprime[j] = name0;
        continue;
      }
      size_t len = phrase_len(pw[after], 0, kPrimeDivisor);
      if (len > 0 && len == pw[after].size() && !has_rel(s) &&
          j + 1 < segs.size() && segs[j + 1].prose_idx == after) {
        std::string p = segs[j + 1].n.s;
        size_t pb = p.find_first_not_of(' '), pe = p.find_last_not_of(' ');
        p = pb == std::string::npos ? "" : p.substr(pb, pe - pb + 1);
        bool name = !p.empty() && isalpha((unsigned char)p[0]);
        for (char c : p) {
          name = name && (isalnum((unsigned char)c) || c == '_');
        }
        if (!name) {
          continue;
        }
        Norm o;
        size_t pos = segs[j].n.src.empty() ? 0 : segs[j].n.src[0];
        for (char c : p + " | (" + s + ")") {
          o.s += c;
          o.src.push_back(pos);
        }
        o.end = segs[j + 1].n.end;
        segs[j].n = o;
        segs.erase(segs.begin() + (long)j + 1);
        seg_noprime.erase(seg_noprime.begin() + (long)j + 1);
        seg_pdiv.erase(seg_pdiv.begin() + (long)j + 1);
        seg_pdiv[j] = p;
      }
    }

    size_t first_claim = g.claims.size();
    int prev_role = -1;
    for (size_t j = 0; j < segs.size(); j++) {
      Connector con;
      if (segs[j].prose_idx == 0) {
        con = read_connector(f0, w0, skip);
      } else {
        size_t k = segs[j].prose_idx;
        con = read_connector(pf[k], pw[k], 0);
      }
      // Two cases on one line: "If $n$ is even, ...; if $n$ is odd, ...".
      // An "if" (or "otherwise") right after a ";" or "," opens the next
      // case, as one at the start of a line does.
      size_t ck = segs[j].prose_idx;
      bool next_case = false;
      if (case_line && j > 0 && ck > 0 && !pw[ck].empty()) {
        // "...; and if", "..., iar dacă", "but if".
        size_t w0i = 0;
        const std::string& joiner = pw[ck][0].w;
        if (pw[ck].size() > 1 &&
            (joiner == "and" || joiner == "but" || joiner == "while" ||
             joiner == "iar" || joiner == "dar" || joiner == "si" ||
             joiner == "insa")) {
          w0i = 1;
        }
        const std::string& w = pw[ck][w0i].w;
        size_t at = pw[ck][0].b;
        size_t semi = pf[ck].find(';'), comma = pf[ck].find(',');
        bool opener = w == "if" || w == "daca" || w == "otherwise" ||
                      w == "altfel" || w == "else";
        if (opener && (semi < at || comma < at)) {
          open_case("", lno);
          next_case = true;
        }
      }
      // "If A, B" with no "then" on the line: B is what follows, not a
      // second condition.
      bool then_later = false;
      for (size_t q = ck; q < pw.size(); q++) {
        for (auto& w : pw[q]) {
          then_later = then_later || in_list(w.w, kDerive);
        }
      }
      // The comma comes after the condition's words ("is even, ").
      size_t after_words = pw[ck].empty() ? 0 : pw[ck].back().e;
      bool consequence =
          case_line && j > 0 && !next_case && prev_role == PR_CASE && ck > 0 &&
          pf[ck].find(',', after_words) != std::string::npos && !then_later;
      int role;
      if (con.role >= 0) {
        role = con.role;
      } else if ((j == 0 && case_line) || next_case) {
        role = PR_CASE;
      } else if (consequence) {
        role = PR_DERIVE;
      } else if (prev_role == PR_ASSUME || prev_role == PR_CASE) {
        role = prev_role;
      } else {
        role = PR_DERIVE;
      }
      // The assumptions of a contradiction block are its conditions.
      if (contra_open && role == PR_ASSUME) {
        role = PR_CASE;
      }
      size_t before_claims = g.claims.size();
      add_claims(line, lno, segs[j].n, role, con.cite, prev_role);
      for (size_t k = before_claims; k < g.claims.size(); k++) {
        g.claims[k].no_prime = seg_noprime[j];
        g.claims[k].prime_divisor = seg_pdiv[j];
      }
      // "$x = 2$ and $x = 3$ work": the words after the list apply to it.
      bool sat = false;
      for (size_t k = j; k < segs.size() && !sat; k++) {
        size_t after = segs[k].prose_idx + 1;
        if (after >= pw.size()) {
          break;
        }
        if (phrase_len(pw[after], 0, kWorks) > 0) {
          sat = true;
        } else if (!(pw[after].size() == 1 &&
                     (pw[after][0].w == "and" || pw[after][0].w == "si"))) {
          break;
        }
      }
      for (size_t k = before_claims; k < g.claims.size(); k++) {
        g.claims[k].satisfies = sat;
      }
    }
    bool charac = has_phrase(all, kCharacteristic);
    bool coprime = has_phrase(all, kCoprime);
    bool euclid = has_phrase(all, kEuclid);
    for (size_t k = first_claim; k < g.claims.size(); k++) {
      g.claims[k].coprime = coprime;
      g.claims[k].euclid = euclid;
      g.claims[k].marker = ind_marker;
      g.claims[k].pigeon = pigeon;
      g.claims[k].least_divisor = least_of;
      g.claims[k].charac = charac;
    }

    if (close_later && !ind_stack.empty() &&
        !g.groups[ind_stack.back()].branches.empty()) {
      close_induction(lno);
    }

    // "..., a contradiction." ends the innermost contradiction block (on the
    // line that opened it, only after its last math).
    if (top() != 0 && g.branches[top()].kind == B_CONTRA) {
      bool closes = contra_open
                        ? !math.empty() && has_phrase(pw.back(), kContraClose)
                        : has_phrase(all, kContraClose);
      if (closes) {
        close_contra(lno);
      }
    }
  }

  void run(const std::string& text) {
    if ((int)text.size() > PROOF_MAX_BYTES) {
      error(1, 1,
            "the proof is longer than " + std::to_string(PROOF_MAX_BYTES) +
                " bytes");
      return;
    }
    // "Suppose $p$ is not prime. ... a contradiction.": a supposition with
    // a contradiction stated after it is a proof by contradiction.
    {
      int no = 0;
      size_t p = 0;
      while (p <= text.size()) {
        size_t q = text.find('\n', p);
        if (q == std::string::npos) {
          q = text.size();
        }
        no++;
        std::vector<Word> ws = words_of(fold_prose(text.substr(p, q - p)));
        if (has_phrase(ws, kContraClose)) {
          last_close = no;
        }
        p = q + 1;
      }
    }
    int lno = 0;
    size_t b = 0;
    while (b <= text.size()) {
      size_t e = text.find('\n', b);
      if (e == std::string::npos) {
        e = text.size();
      }
      std::string line = text.substr(b, e - b);
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (++lno > PROOF_MAX_LINES) {
        error(lno, 1,
              "the proof has more than " + std::to_string(PROOF_MAX_LINES) +
                  " lines");
        return;
      }
      if (!title_line(line)) {
        parse_line(line, lno);
      }
      if ((int)g.claims.size() >= PROOF_MAX_CLAIMS) {
        return;
      }
      b = e + 1;
    }
  }
};

bool proof_parse(const std::string& text, ProofGraph& g,
                 const ParseOpts* opts) {
  Parser p(g, opts);
  p.run(text);
  return g.errors.empty();
}

// -------------------------------------------------------------------- JSON

static std::string stmt_json(const Statement& s) {
  std::string o;
  if (s.kind == S_EXPR) {
    return "{\"kind\":\"expr\",\"expr\":" + json_quote(expr_sexpr(s.expr)) +
           "}";
  }
  if (s.kind == S_MEM) {
    return "{\"kind\":\"mem\",\"expr\":" + json_quote(expr_sexpr(s.expr)) +
           ",\"set\":" + json_quote(s.set) +
           ",\"negated\":" + (s.negated ? "true" : "false") + "}";
  }
  if (s.kind == S_DECL) {
    o = "{\"kind\":\"decl\",\"vars\":[";
    for (size_t i = 0; i < s.vars.size(); i++) {
      o += (i ? "," : "") + json_quote(s.vars[i]);
    }
    o += "],\"set\":";
    o += s.set.empty() ? "null" : json_quote(s.set);
    return o + "}";
  }
  o = "{\"kind\":\"chain\",\"any\":[";
  for (size_t k = 0; k < s.any.size(); k++) {
    const Chain& c = s.any[k];
    o += k ? ",{\"terms\":[" : "{\"terms\":[";
    for (size_t i = 0; i < c.terms.size(); i++) {
      o += (i ? "," : "") + json_quote(expr_sexpr(c.terms[i]));
    }
    o += "],\"links\":[";
    std::vector<RelAtom> links = chain_links(c);
    for (size_t i = 0; i < links.size(); i++) {
      o += i ? "," : "";
      o += "[" + std::to_string(links[i].lhs) + "," +
           std::to_string(links[i].rhs) + "," +
           json_quote(rel_op_text(links[i].op)) + "]";
    }
    o += "],\"closure\":";
    RelAtom cl;
    if (chain_closure(c, cl)) {
      o += "[" + std::to_string(cl.lhs) + "," + std::to_string(cl.rhs) + "," +
           json_quote(rel_op_text(cl.op)) + "]";
    } else {
      o += "null";
    }
    if (c.has_mod) {
      o += ",\"modulus\":" + json_quote(expr_sexpr(c.modulus));
    }
    if (!c.mem_set.empty()) {
      o += ",\"member\":" +
           json_quote((c.mem_neg ? "notin " : "in ") + c.mem_set);
    }
    o += "}";
  }
  return o + "]}";
}

std::string proof_graph_json(const ProofGraph& g) {
  std::string o = "{\"branches\":[";
  for (size_t i = 0; i < g.branches.size(); i++) {
    const ProofBranch& b = g.branches[i];
    o += i ? "," : "";
    o += "{\"id\":" + std::to_string(i) +
         ",\"parent\":" + (b.parent < 0 ? "null" : std::to_string(b.parent)) +
         ",\"depth\":" + std::to_string(b.depth) +
         ",\"group\":" + (b.group < 0 ? "null" : std::to_string(b.group)) +
         ",\"line\":" + std::to_string(b.line) +
         ",\"kind\":" + std::to_string(b.kind) +
         ",\"label\":" + json_quote(b.label) + "}";
  }
  o += "],\"groups\":[";
  for (size_t i = 0; i < g.groups.size(); i++) {
    const ProofGroup& gr = g.groups[i];
    o += i ? "," : "";
    o += "{\"id\":" + std::to_string(i) +
         ",\"kind\":" + std::to_string(gr.kind) +
         ",\"parent\":" + std::to_string(gr.parent) + ",\"branches\":[";
    for (size_t k = 0; k < gr.branches.size(); k++) {
      o += (k ? "," : "") + std::to_string(gr.branches[k]);
    }
    o += "],\"close_line\":" +
         (gr.close_line ? std::to_string(gr.close_line) : "null") + "}";
  }
  o += "],\"claims\":[";
  for (size_t i = 0; i < g.claims.size(); i++) {
    const ProofClaim& c = g.claims[i];
    o += i ? "," : "";
    o += "{\"line\":" + std::to_string(c.line) +
         ",\"col\":" + std::to_string(c.col) +
         ",\"role\":" + json_quote(proof_role_text(c.role)) +
         ",\"branch\":" + std::to_string(c.branch) +
         ",\"arrow\":" + (c.via_arrow ? "true" : "false") +
         (c.marker ? ",\"marker\":true" : "") +
         ",\"math\":" + json_quote(c.math) +
         ",\"cite\":" + (c.cite.empty() ? "null" : json_quote(c.cite)) +
         ",\"statement\":" + stmt_json(c.stmt) + "}";
  }
  o += "],\"qed_line\":" + (g.qed_line ? std::to_string(g.qed_line) : "null") +
       ",\"errors\":[";
  for (size_t i = 0; i < g.errors.size(); i++) {
    const ProofError& e = g.errors[i];
    o += i ? "," : "";
    o += "{\"line\":" + std::to_string(e.line) +
         ",\"col\":" + std::to_string(e.col) +
         ",\"message\":" + json_quote(e.msg) + "}";
  }
  return o + "]}";
}

}  // namespace hm
