// Compiled master solvers for parameter-seeded problems, plus exact
// normalization of contestant numeric answers.
#pragma once
#include <string>

#include "json.h"

namespace hm {

struct SolveOut {
  bool ok;
  std::string
      answer;  // normalized form, comparable with normalize_answer output
  std::string err;
};

typedef SolveOut (*SolverFn)(const JVal& params);

struct SolverDef {
  const char* key;
  const char* summary;
  SolverFn fn;
};

const SolverDef* solver_find(const std::string& key);
const SolverDef* solver_table(int& count);

// Accepts an optionally signed integer or fraction ("-12", "84/36", " 7 ").
// Produces the reduced canonical form ("-12", "7/3"); integers of any length,
// fractions with numerator and denominator below 10^38.
bool normalize_answer(const std::string& in, std::string& out,
                      std::string& err);

}  // namespace hm
