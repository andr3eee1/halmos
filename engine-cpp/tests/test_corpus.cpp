// The benchmark of olympiad-style solutions in tests/corpus.txt: every
// entry must get its expected verdict ("review" when the judge leaves it to
// a person). Prints how many solutions the judge settles on its own.
//
// With HALMOS_COVERAGE set to a directory, it also writes the coverage
// report of the judge there (scripts/coverage.sh): coverage.json, one record
// per solution, and coverage.txt, the summary for the terminal.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "json.h"
#include "proof_check.h"
#include "reader.h"

#ifndef HALMOS_CORPUS
#define HALMOS_CORPUS "tests/corpus.txt"
#endif

namespace {

struct Entry {
  std::string name;
  std::string section;
  std::string spec;
  std::string expect;
  std::string proof;
  int line = 0;
};

// What the judge did with one solution, for the coverage report.
struct Record {
  const Entry* e = nullptr;
  std::string got;
  int score = 0;
  std::string goal;                 // prove, find, minimum, maximum
  std::vector<std::string> domain;  // integers, geometry, functions, ...
  int lines = 0;                    // non-empty lines of the proof
  int math_lines = 0;               // lines with a checked claim
  int read_lines = 0;               // lines rewritten by the reader
  int steps = 0;
  std::map<std::string, int> status;   // step status -> count
  std::map<std::string, int> tactics;  // tactic of verified steps -> count
  std::vector<std::pair<std::string, int>> deductions;  // kind, points
  std::vector<std::string> hints;                       // review hint rules
  std::string first_issue;
  bool reached = false;
  long long evaluations = 0;
  double ms = 0;
};

// "# ------------------------------------------------ number theory"
std::string section_of(const std::string& line) {
  if (line.rfind("# ---", 0) != 0) {
    return "";
  }
  size_t k = line.find_first_not_of("# -");
  return k == std::string::npos ? "" : line.substr(k);
}

std::vector<Entry> load(const std::string& path) {
  std::ifstream in(path);
  std::vector<Entry> out;
  std::string line, section = "other";
  int no = 0;
  bool body = false;
  while (std::getline(in, line)) {
    no++;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    std::string sec = section_of(line);
    if (!sec.empty()) {
      section = sec;
    }
    if (line.rfind("=== ", 0) == 0) {
      out.push_back(Entry());
      out.back().name = line.substr(4);
      out.back().section = section;
      out.back().line = no;
      body = false;
      continue;
    }
    if (out.empty()) {
      continue;
    }
    Entry& e = out.back();
    if (!body && line.rfind("spec: ", 0) == 0) {
      e.spec = line.substr(6);
    } else if (!body && line.rfind("expect: ", 0) == 0) {
      e.expect = line.substr(8);
      body = true;
    } else if (body && !(line.rfind("#", 0) == 0 && e.proof.empty())) {
      if (line.empty() && e.proof.empty()) {
        continue;
      }
      e.proof += line + "\n";
    }
  }
  // Trailing blank lines and comments of the next section.
  for (auto& e : out) {
    while (true) {
      size_t cut = e.proof.rfind(
          '\n', e.proof.size() >= 2 ? e.proof.size() - 2 : std::string::npos);
      std::string last =
          cut == std::string::npos ? e.proof : e.proof.substr(cut + 1);
      bool drop = last == "\n" || last.rfind("#", 0) == 0;
      if (!drop || e.proof.empty()) {
        break;
      }
      e.proof = cut == std::string::npos ? "" : e.proof.substr(0, cut + 1);
    }
  }
  return out;
}

std::string str_of(const hm::JVal* v) {
  return v && v->t == hm::J_STR ? v->s : "";
}

long long int_of(const hm::JVal* v) {
  int64_t n = 0;
  return v && hm::json_int(*v, n) ? n : 0;
}

// Fills a record from the judge's report (proof_check.cpp, "Report").
void read_report(const std::string& report, Record& r) {
  hm::JVal v;
  std::string err;
  if (!hm::json_parse(report, v, err)) {
    return;
  }
  std::set<int> math, read;
  if (const hm::JVal* steps = hm::json_get(v, "steps")) {
    for (const hm::JVal& s : steps->arr) {
      r.steps++;
      std::string st = str_of(hm::json_get(s, "status"));
      r.status[st]++;
      int line = (int)int_of(hm::json_get(s, "line"));
      math.insert(line);
      if (str_of(hm::json_get(s, "via")) == "reader") {
        read.insert(line);
      }
      std::string t = str_of(hm::json_get(s, "tactic"));
      if (!t.empty() && (st == "ok" || st == "case" || st == "gap")) {
        r.tactics[t]++;
      }
    }
  }
  r.math_lines = (int)math.size();
  r.read_lines = (int)read.size();
  if (const hm::JVal* d = hm::json_get(v, "deductions")) {
    for (const hm::JVal& x : d->arr) {
      r.deductions.push_back({str_of(hm::json_get(x, "kind")),
                              (int)int_of(hm::json_get(x, "points"))});
    }
  }
  if (const hm::JVal* f = hm::json_get(v, "first_issue")) {
    r.first_issue = str_of(hm::json_get(*f, "kind"));
  }
  if (const hm::JVal* g = hm::json_get(v, "goal")) {
    const hm::JVal* reached = hm::json_get(*g, "reached");
    r.reached = reached && reached->t == hm::J_BOOL && reached->b;
  }
  if (const hm::JVal* h = hm::json_get(v, "hints")) {
    if (const hm::JVal* hl = hm::json_get(*h, "lines")) {
      for (const hm::JVal& x : hl->arr) {
        r.hints.push_back(str_of(hm::json_get(x, "rule")));
      }
    }
  }
  r.evaluations = int_of(hm::json_get(v, "evaluations"));
}

std::string quote_map(const std::map<std::string, int>& m) {
  std::string s = "{";
  for (auto& kv : m) {
    s += (s.size() > 1 ? "," : "") + hm::json_quote(kv.first) + ":" +
         std::to_string(kv.second);
  }
  return s + "}";
}

std::string quote_list(const std::vector<std::string>& v) {
  std::string s = "[";
  for (size_t i = 0; i < v.size(); i++) {
    s += (i ? "," : "") + hm::json_quote(v[i]);
  }
  return s + "]";
}

// The headline numbers, one line (scripts/coverage.sh keeps their history).
std::string summary_json(const std::vector<Record>& recs, bool model) {
  int n = (int)recs.size(), expected = 0, decided = 0, false_halmos = 0;
  int missed = 0;
  long long lines = 0, math = 0, read = 0, steps = 0;
  double ms = 0;
  for (const Record& r : recs) {
    expected += r.got == r.e->expect;
    decided += r.got != "review";
    false_halmos += r.got == "halmos" && r.e->expect != "halmos";
    missed += r.e->expect == "halmos" && r.got != "halmos";
    lines += r.lines;
    math += r.math_lines;
    read += r.read_lines;
    steps += r.steps;
    ms += r.ms;
  }
  char t[48];
  snprintf(t, sizeof t, "%.1f", ms);
  std::ostringstream o;
  o << "{\"solutions\":" << n << ",\"expected\":" << expected
    << ",\"decided\":" << decided << ",\"review\":" << (n - decided)
    << ",\"false_halmos\":" << false_halmos << ",\"missed_halmos\":" << missed
    << ",\"lines\":" << lines << ",\"math_lines\":" << math
    << ",\"read_lines\":" << read << ",\"steps\":" << steps << ",\"ms\":" << t
    << ",\"model\":" << (model ? "true" : "false") << "}";
  return o.str();
}

std::string coverage_json(const std::vector<Record>& recs, bool model) {
#ifdef NDEBUG
  std::string build = "release";
#else
  std::string build = "debug";
#endif
  std::ostringstream o;
  o << "{\"build\":\"" << build
    << "\",\"summary\":" << summary_json(recs, model) << ",\"entries\":[";
  for (size_t i = 0; i < recs.size(); i++) {
    const Record& r = recs[i];
    o << (i ? ",\n" : "\n") << "{\"name\":" << hm::json_quote(r.e->name)
      << ",\"section\":" << hm::json_quote(r.e->section)
      << ",\"line\":" << r.e->line
      << ",\"expect\":" << hm::json_quote(r.e->expect)
      << ",\"got\":" << hm::json_quote(r.got) << ",\"score\":" << r.score
      << ",\"goal\":" << hm::json_quote(r.goal)
      << ",\"domain\":" << quote_list(r.domain) << ",\"lines\":" << r.lines
      << ",\"math_lines\":" << r.math_lines
      << ",\"read_lines\":" << r.read_lines << ",\"steps\":" << r.steps
      << ",\"status\":" << quote_map(r.status)
      << ",\"tactics\":" << quote_map(r.tactics) << ",\"deductions\":[";
    for (size_t k = 0; k < r.deductions.size(); k++) {
      o << (k ? "," : "")
        << "{\"kind\":" << hm::json_quote(r.deductions[k].first)
        << ",\"points\":" << r.deductions[k].second << "}";
    }
    char ms[32];
    snprintf(ms, sizeof ms, "%.3f", r.ms);
    o << "],\"hints\":" << quote_list(r.hints) << ",\"first_issue\":"
      << (r.first_issue.empty() ? "null" : hm::json_quote(r.first_issue))
      << ",\"reached\":" << (r.reached ? "true" : "false")
      << ",\"evaluations\":" << r.evaluations << ",\"ms\":" << ms << "}";
  }
  o << "\n]}\n";
  return o.str();
}

// A bar of `width` cells for part/whole.
std::string bar(double part, double whole, int width) {
  int full = whole > 0 ? (int)(part / whole * width + 0.5) : 0;
  full = std::min(std::max(full, 0), width);
  std::string s;
  for (int i = 0; i < width; i++) {
    s += i < full ? "█" : "░";
  }
  return s;
}

std::string pct(double part, double whole) {
  char b[16];
  snprintf(b, sizeof b, "%3.0f%%", whole > 0 ? 100.0 * part / whole : 0.0);
  return b;
}

std::string pad(const std::string& s, size_t w) {
  return s.size() >= w ? s : s + std::string(w - s.size(), ' ');
}

std::string num(long long n, int w) {
  char b[32];
  snprintf(b, sizeof b, "%*lld", w, n);
  return b;
}

// The list "a 3 · b 2" of a count map, largest first.
std::string counts(const std::map<std::string, int>& m) {
  std::vector<std::pair<int, std::string>> v;
  for (auto& kv : m) {
    v.push_back({-kv.second, kv.first});
  }
  std::sort(v.begin(), v.end());
  std::string s;
  for (auto& x : v) {
    s += (s.empty() ? "" : " · ") + x.second + " " + std::to_string(-x.first);
  }
  return s.empty() ? "none" : s;
}

std::string coverage_text(const std::vector<Record>& recs) {
  int n = (int)recs.size(), expected = 0, decided = 0, review = 0;
  int false_halmos = 0, missed = 0;
  long long lines = 0, math = 0, read = 0, steps = 0, evals = 0;
  double ms = 0;
  std::map<std::string, int> verdicts, status, tactics, hints, deductions;

  struct Area {
    int n = 0, decided = 0, expected = 0, halmos = 0;
  };

  std::vector<std::string> order;
  std::map<std::string, Area> areas;
  for (const Record& r : recs) {
    expected += r.got == r.e->expect;
    decided += r.got != "review";
    review += r.got == "review";
    false_halmos += r.got == "halmos" && r.e->expect != "halmos";
    missed += r.e->expect == "halmos" && r.got != "halmos";
    verdicts[r.got]++;
    lines += r.lines;
    math += r.math_lines;
    read += r.read_lines;
    steps += r.steps;
    evals += r.evaluations;
    ms += r.ms;
    for (auto& kv : r.status) {
      status[kv.first] += kv.second;
    }
    for (auto& kv : r.tactics) {
      tactics[kv.first] += kv.second;
    }
    for (auto& h : r.hints) {
      hints[h]++;
    }
    for (auto& d : r.deductions) {
      deductions[d.first] += d.second;
    }
    if (!areas.count(r.e->section)) {
      order.push_back(r.e->section);
    }
    Area& a = areas[r.e->section];
    a.n++;
    a.decided += r.got != "review";
    a.expected += r.got == r.e->expect;
    a.halmos += r.got == "halmos";
  }

  std::ostringstream o;
  std::string rule(64, '-');
  o << rule << "\n  JUDGE COVERAGE  ·  " << n
    << " labelled solutions (engine-cpp/tests/corpus.txt)\n"
    << rule << "\n";
  o << "  as expected     " << num(expected, 3) << "/" << n << "  "
    << bar(expected, n, 24) << " " << pct(expected, n) << "\n";
  o << "  decided alone   " << num(decided, 3) << "/" << n << "  "
    << bar(decided, n, 24) << " " << pct(decided, n) << "\n";
  o << "  sent to review  " << num(review, 3) << "\n";
  o << "  false HALMOS    " << num(false_halmos, 3)
    << (false_halmos == 0 ? "      ok (must stay 0)" : "      FAIL") << "\n";
  o << "  missed HALMOS   " << num(missed, 3)
    << "      correct proofs the judge did not accept\n\n";

  o << "  verdicts        " << counts(verdicts) << "\n\n";

  o << "  " << pad("area", 24) << "   n  decided        expected\n";
  for (auto& name : order) {
    const Area& a = areas[name];
    o << "  " << pad(name, 24) << num(a.n, 4) << "  " << bar(a.decided, a.n, 8)
      << " " << pct(a.decided, a.n) << "  " << num(a.expected, 3) << "/" << a.n
      << "\n";
  }

  o << "\n  lines           " << lines << " in all: " << math
    << " with a claim (" << pct(math, lines) << "), " << (lines - math)
    << " words only, " << read << " read by the model\n";
  o << "  steps           " << steps << ": " << counts(status) << "\n";
  o << "  checked by      " << counts(tactics) << "\n";
  o << "  points off      " << counts(deductions) << "\n";
  o << "  review hints    " << counts(hints) << "\n";

  std::vector<const Record*> slow;
  for (const Record& r : recs) {
    slow.push_back(&r);
  }
  std::sort(slow.begin(), slow.end(), [](const Record* a, const Record* b) {
    return a->ms > b->ms;
  });
  o << "  slowest        ";
  for (size_t i = 0; i < slow.size() && i < 3; i++) {
    char b[96];
    snprintf(b, sizeof b, " %s %.0f ms%s", slow[i]->e->name.c_str(),
             slow[i]->ms, i + 1 < 3 ? " ·" : "");
    o << b;
  }
  char t[96];
  snprintf(t, sizeof t, "\n  time            %.2f s in all, %.1f ms a proof, ",
           ms / 1000, n ? ms / n : 0.0);
  o << t << evals << " evaluations\n" << rule << "\n";
  return o.str();
}

void write_file(const std::string& path, const std::string& text) {
  std::ofstream f(path, std::ios::binary);
  f << text;
}

}  // namespace

void test_corpus() {
  std::vector<Entry> entries = load(HALMOS_CORPUS);
  CHECK(entries.size() >= 40);
  std::map<std::string, int> got_count;
  std::vector<Record> recs;
  // With READER_URL set the model reads what the rules miss; every verdict
  // must stay the same (docs/proof-reader.md, the soundness gate).
  hm::ReaderCfg rc;
  const char* url = std::getenv("READER_URL");
  rc.url = url ? url : "";
  bool model = !rc.url.empty();
  int settled = 0, right = 0;
  for (auto& e : entries) {
    hm::ProofCheckIn in;
    std::string err;
    if (!hm::proof_spec_from_json(e.spec, in.spec, err)) {
      fprintf(stderr, "corpus.txt:%d (%s): bad spec: %s\n", e.line,
              e.name.c_str(), err.c_str());
      CHECK(false);
      continue;
    }
    in.text = e.proof;
    if (model) {
      in.reader = [&rc](const std::string& s, int variant) {
        return hm::reader_translate(rc, s, variant);
      };
    }
    auto t0 = std::chrono::steady_clock::now();
    hm::ProofCheckOut o = hm::proof_check(in);
    auto t1 = std::chrono::steady_clock::now();
    std::string got = o.review ? "review" : o.verdict;
    got_count[got]++;
    settled += got != "review";
    right += got == e.expect;
    if (got != e.expect) {
      fprintf(stderr, "corpus.txt:%d (%s): expected %s, got %s\n%s\n", e.line,
              e.name.c_str(), e.expect.c_str(), got.c_str(),
              o.report.substr(0, 600).c_str());
    }
    CHECK_EQ(got, e.expect);

    Record r;
    r.e = &e;
    r.got = got;
    r.score = o.review ? 0 : o.score;
    r.ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const hm::ProofSpec& sp = in.spec;
    r.goal = !sp.find.empty()       ? "find"
             : !sp.minimize.empty() ? "minimum"
             : !sp.maximize.empty() ? "maximum"
                                    : "prove";
    if (sp.integers) {
      r.domain.push_back("integers");
    }
    if (sp.geometry) {
      r.domain.push_back("geometry");
    }
    if (!sp.functions.empty()) {
      r.domain.push_back("functions");
    }
    if (!sp.complex.empty()) {
      r.domain.push_back("complex");
    }
    if (!sp.forall.empty()) {
      r.domain.push_back("for all");
    }
    std::istringstream lines(e.proof);
    std::string l;
    while (std::getline(lines, l)) {
      r.lines += l.find_first_not_of(" \t\r") != std::string::npos;
    }
    read_report(o.report, r);
    recs.push_back(r);
  }
  printf("corpus   %d solutions: %d as expected, %d settled by the judge (",
         (int)entries.size(), right, settled);
  bool first = true;
  for (auto& kv : got_count) {
    printf("%s%s %d", first ? "" : ", ", kv.first.c_str(), kv.second);
    first = false;
  }
  printf(")\n");

  if (const char* dir = std::getenv("HALMOS_COVERAGE")) {
    std::string d = dir;
    write_file(d + "/coverage.json", coverage_json(recs, model));
    write_file(d + "/summary.json", summary_json(recs, model) + "\n");
    write_file(d + "/coverage.txt", coverage_text(recs));
  }
}
