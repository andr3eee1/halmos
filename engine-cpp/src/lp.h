// Exact linear programming over the rationals: two-phase simplex with
// Bland's rule, so it cannot cycle. Small systems only (the inequality
// checker's certificate searches); every operation is counted, and the solver
// gives up past a work limit or on coefficient overflow.
#pragma once
#include <cstdint>
#include <vector>

#include "rat.h"

namespace hm {

struct LpOut {
  std::vector<Rat> x;      // a solution, x >= 0
  Rat obj;                 // c . x
  bool unbounded = false;  // c . x has no maximum over the feasible set
};

// Finds x >= 0 with a x = b (a has one row per equation). With a nonempty
// objective c, the solution maximizes c . x. Returns 1 when feasible, 0 when
// infeasible, -1 when it gave up. work is increased by the operations done;
// the solver gives up once it passes limit.
int lp_solve(const std::vector<std::vector<Rat>>& a, const std::vector<Rat>& b,
             const std::vector<Rat>& c, LpOut& out, int64_t& work,
             int64_t limit);

}  // namespace hm
