#include "equiv.h"

#include <chrono>

#include "field.h"

namespace hm {

uint64_t splitmix64(uint64_t& s) {
  uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

static int64_t now_us() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

EquivRes equiv_check(const Expr& master, const Expr& cand,
                     const std::vector<std::string>& free_vars,
                     const std::vector<Binding>& params, uint64_t seed,
                     int trials, int64_t budget_us) {
  EquivRes r;
  if (trials < 1) {
    trials = 1;
  }
  // Constant expressions agree everywhere or nowhere: one point decides.
  if (free_vars.empty()) {
    trials = 1;
  }
  int64_t start = now_us();
  std::vector<VarVal> vals;
  for (auto& b : params) {
    vals.push_back({b.name, mred(b.v, P), mred(b.v, Q)});
  }
  size_t base = vals.size();
  for (auto& v : free_vars) {
    vals.push_back({v, 0, 0});
  }
  uint64_t rng = seed;
  int master_undef = 0, cand_undef = 0;
  int max_attempts = trials * 8 + 8;
  for (int a = 0; a < max_attempts; a++) {
    if (budget_us > 0 && now_us() - start > budget_us) {
      r.status = EQ_TIMEOUT;
      r.err = "evaluation exceeded the time limit";
      return r;
    }
    for (size_t i = base; i < vals.size(); i++) {
      uint64_t x = splitmix64(rng) % Q;
      vals[i].f = x;
      vals[i].x = x;
    }
    uint64_t mv, cv;
    bool deg;
    std::string err;
    if (!expr_eval(master, vals, mv, deg, err)) {
      r.status = EQ_ERROR;
      r.err = "master expression: " + err;
      return r;
    }
    if (deg) {
      master_undef++;
      r.skipped++;
      continue;
    }
    if (!expr_eval(cand, vals, cv, deg, err)) {
      r.status = EQ_ERROR;
      r.err = "candidate expression: " + err;
      return r;
    }
    if (deg) {
      cand_undef++;
      r.skipped++;
      if (cand_undef >= trials) {
        r.status = EQ_UNDEF;
        r.err = "expression is undefined where the reference answer is defined";
        return r;
      }
      continue;
    }
    if (mv != cv) {
      r.status = EQ_DIFF;
      r.want = mv;
      r.got = cv;
      for (size_t i = base; i < vals.size(); i++) {
        r.witness.emplace_back(vals[i].name, vals[i].f);
      }
      return r;
    }
    if (++r.trials >= trials) {
      r.status = EQ_SAME;
      return r;
    }
  }
  if (master_undef > cand_undef) {
    r.status = EQ_ERROR;
    r.err = "master expression is undefined at almost every sampled point";
  } else {
    r.status = EQ_UNDEF;
    r.err = "expression is undefined at almost every sampled point";
  }
  return r;
}

}  // namespace hm
