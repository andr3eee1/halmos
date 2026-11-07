#include "proof_parse.h"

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
    {"\xE2\x88\x92", "-"},        // − minus sign
    {"\xC2\xB7", "*"},            // · middle dot
    {"\xE2\x8B\x85", "*"},        // ⋅ dot operator
    {"\xC3\x97", "*"},            // × times
    {"\xE2\x89\xA4", "<="},       // ≤
    {"\xE2\x89\xA5", ">="},       // ≥
    {"\xE2\x89\xA0", "!="},       // ≠
    {"\xE2\x87\x92", "=>"},       // ⇒
    {"\xE2\x87\x94", "<=>"},      // ⇔
    {"\xE2\x88\x88", " in "},     // ∈
    {"\xE2\x84\x9D", "RR"},       // ℝ
    {"\xE2\x84\xA4", "ZZ"},       // ℤ
    {"\xE2\x84\x95", "NN"},       // ℕ
    {"\xE2\x84\x9A", "QQ"},       // ℚ
    {"\xE2\x84\x82", "CC"},       // ℂ
    {"\xC2\xB2", "^2"},           // ²
    {"\xC2\xB3", "^3"},           // ³
    {"\xE2\x89\xA1", " equiv "},  // ≡
    {"\xE2\x88\xA3", "|"},        // ∣ divides
    {"\xE2\x88\xA4", "!|"},       // ∤ does not divide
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
    "let",        "assume", "suppose", "given", "consider",   "for",
    "denote",     "define", "set",     "fie",   "presupunem", "presupun",
    "consideram", "pentru", "notam",   nullptr};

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
    if (in_list(w, kDerive)) {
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

struct Parser {
  ProofGraph& g;
  std::vector<int> stack;       // open branches, root first
  std::vector<int> open_group;  // per branch: its open case group, or -1

  explicit Parser(ProofGraph& graph) : g(graph) {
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
  }

  void open_case(const std::string& label, int line) {
    int cur_depth = g.branches[top()].depth;
    int d;
    if (!label.empty()) {
      d = 1;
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
      d = cur_depth >= 1 ? cur_depth : 1;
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
      gid = (int)g.groups.size();
      g.groups.push_back(ProofGroup());
      g.groups[gid].parent = parent;
      open_group[parent] = gid;
    }
    ProofBranch b;
    b.parent = parent;
    b.depth = d;
    b.group = gid;
    b.line = line;
    b.label = label;
    int id = (int)g.branches.size();
    g.branches.push_back(b);
    open_group.push_back(-1);
    g.groups[gid].branches.push_back(id);
    stack.push_back(id);
  }

  void close_cases(int line) {
    if (top() == 0) {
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
      if (!stmt_parse(p.n.s, c.stmt, err)) {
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

    std::string f0 = fold_prose(
        line.substr(prose[0].first, prose[0].second - prose[0].first));
    std::vector<Word> w0 = words_of(f0);
    size_t skip = 0;
    bool case_line = false;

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
    if (skip == 0 && !w0.empty()) {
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

    for (auto& pr : prose) {
      std::vector<Word> ws =
          words_of(fold_prose(line.substr(pr.first, pr.second - pr.first)));
      for (auto& w : ws) {
        if (in_list(w.w, kQed)) {
          g.qed_line = lno;
        }
      }
    }

    // "$x = 2$ or $x = 3$": math joined only by "or"/"sau" in prose is one
    // disjunction, so the segments merge before roles are assigned.
    struct Seg {
      Norm n;
      size_t prose_idx;  // prose chunk just before this segment
    };

    std::vector<Seg> segs;
    for (size_t j = 0; j < math.size(); j++) {
      Norm n = normalize_math(line, math[j].first, math[j].second);
      if (j > 0) {
        std::string f = fold_prose(
            line.substr(prose[j].first, prose[j].second - prose[j].first));
        std::vector<Word> ws = words_of(f);
        if (ws.size() == 1 && (ws[0].w == "or" || ws[0].w == "sau")) {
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
      }
      segs.push_back({n, j});
    }

    int prev_role = -1;
    for (size_t j = 0; j < segs.size(); j++) {
      Connector con;
      if (segs[j].prose_idx == 0) {
        con = read_connector(f0, w0, skip);
      } else {
        const auto& pr = prose[segs[j].prose_idx];
        std::string f = fold_prose(line.substr(pr.first, pr.second - pr.first));
        con = read_connector(f, words_of(f), 0);
      }
      int role;
      if (con.role >= 0) {
        role = con.role;
      } else if (j == 0 && case_line) {
        role = PR_CASE;
      } else if (prev_role == PR_ASSUME || prev_role == PR_CASE) {
        role = prev_role;
      } else {
        role = PR_DERIVE;
      }
      add_claims(line, lno, segs[j].n, role, con.cite, prev_role);
    }
  }

  void run(const std::string& text) {
    if ((int)text.size() > PROOF_MAX_BYTES) {
      error(1, 1,
            "the proof is longer than " + std::to_string(PROOF_MAX_BYTES) +
                " bytes");
      return;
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
      parse_line(line, lno);
      if ((int)g.claims.size() >= PROOF_MAX_CLAIMS) {
        return;
      }
      b = e + 1;
    }
  }
};

bool proof_parse(const std::string& text, ProofGraph& g) {
  Parser p(g);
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
         ",\"label\":" + json_quote(b.label) + "}";
  }
  o += "],\"groups\":[";
  for (size_t i = 0; i < g.groups.size(); i++) {
    const ProofGroup& gr = g.groups[i];
    o += i ? "," : "";
    o += "{\"id\":" + std::to_string(i) +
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
