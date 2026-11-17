#include <cstring>

#include "check.h"

int g_pass = 0, g_fail = 0;

// halmos_tests [suite]: every suite, or only the one named (scripts/coverage.sh
// runs "corpus" alone on a release build, for its timings).
int main(int argc, char** argv) {
  struct {
    const char* name;
    void (*fn)();
  } suites[] = {
      {"core", test_core},     {"expr", test_expr},     {"ted", test_ted},
      {"elommr", test_elommr}, {"params", test_params}, {"judge", test_judge},
      {"proof", test_proof},   {"check", test_check},   {"corpus", test_corpus},
  };

  for (auto& s : suites) {
    if (argc > 1 && strcmp(argv[1], s.name) != 0) {
      continue;
    }
    int f0 = g_fail;
    s.fn();
    printf("%-8s %s\n", s.name, g_fail == f0 ? "ok" : "FAILED");
  }
  printf("%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
