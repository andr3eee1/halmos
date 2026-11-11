// The benchmark of olympiad-style solutions in tests/corpus.txt: every
// entry must get its expected verdict ("review" when the judge leaves it to
// a person). Prints how many solutions the judge settles on its own.
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "proof_check.h"

#ifndef HALMOS_CORPUS
#define HALMOS_CORPUS "tests/corpus.txt"
#endif

namespace {

struct Entry {
  std::string name;
  std::string spec;
  std::string expect;
  std::string proof;
  int line = 0;
};

std::vector<Entry> load(const std::string& path) {
  std::ifstream in(path);
  std::vector<Entry> out;
  std::string line;
  int no = 0;
  bool body = false;
  while (std::getline(in, line)) {
    no++;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.rfind("=== ", 0) == 0) {
      out.push_back(Entry());
      out.back().name = line.substr(4);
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

}  // namespace

void test_corpus() {
  std::vector<Entry> entries = load(HALMOS_CORPUS);
  CHECK(entries.size() >= 40);
  std::map<std::string, int> got_count;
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
    hm::ProofCheckOut o = hm::proof_check(in);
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
  }
  printf("corpus   %d solutions: %d as expected, %d settled by the judge (",
         (int)entries.size(), right, settled);
  bool first = true;
  for (auto& kv : got_count) {
    printf("%s%s %d", first ? "" : ", ", kv.first.c_str(), kv.second);
    first = false;
  }
  printf(")\n");
}
