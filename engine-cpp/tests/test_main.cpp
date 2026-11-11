#include "check.h"

int g_pass = 0, g_fail = 0;

int main() {
  struct {
    const char* name;
    void (*fn)();
  } suites[] = {
      {"core", test_core},     {"expr", test_expr},     {"ted", test_ted},
      {"elommr", test_elommr}, {"params", test_params}, {"judge", test_judge},
      {"proof", test_proof},   {"check", test_check},   {"corpus", test_corpus},
  };

  for (auto& s : suites) {
    int f0 = g_fail;
    s.fn();
    printf("%-8s %s\n", s.name, g_fail == f0 ? "ok" : "FAILED");
  }
  printf("%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
