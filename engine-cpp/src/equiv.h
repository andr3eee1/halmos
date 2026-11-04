// Probabilistic identity testing (Schwartz-Zippel) of two expressions over
// F_p, p = 1e9+7. For polynomial/rational expressions of total degree d, a
// false "equivalent" verdict after k independent points has probability at
// most (d/p)^k.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "expr.h"

namespace hm {

enum EqStatus { EQ_SAME, EQ_DIFF, EQ_UNDEF, EQ_TIMEOUT, EQ_ERROR };

// A template parameter fixed for the whole test, e.g. a=7 from the instance.
struct Binding {
  std::string name;
  int64_t v;
};

struct EquivRes {
  int status = EQ_ERROR;
  int trials = 0;   // agreeing points evaluated
  int skipped = 0;  // points where master or candidate was undefined
  std::vector<std::pair<std::string, uint64_t>>
      witness;  // EQ_DIFF: distinguishing point
  uint64_t want = 0, got = 0;
  std::string err;
};

uint64_t splitmix64(uint64_t& state);

// free_vars are sampled uniformly in [0, p-2]; params are substituted as-is.
// budget_us bounds wall time; 0 means unbounded.
EquivRes equiv_check(const Expr& master, const Expr& cand,
                     const std::vector<std::string>& free_vars,
                     const std::vector<Binding>& params, uint64_t seed,
                     int trials, int64_t budget_us);

}  // namespace hm
