#include <cmath>

#include "check.h"
#include "elommr.h"

using namespace hm;

static RPlayer fresh(int64_t id, int rank) {
  return {id, rank, 1500, 1500.0, 350.0};
}

static long long sum_delta(const std::vector<RResult>& rs) {
  long long s = 0;
  for (auto& r : rs) {
    s += r.new_rating - r.old_rating;
  }
  return s;
}

void test_elommr() {
  RatingCfg cfg;

  std::vector<RResult> two = elo_mmr_round({fresh(1, 1), fresh(2, 2)}, cfg);
  CHECK(two[0].new_rating > 1500);
  CHECK(two[1].new_rating < 1500);
  CHECK_EQ(two[0].new_rating - 1500, 1500 - two[1].new_rating);
  CHECK_EQ(sum_delta(two), 0LL);
  CHECK(two[0].new_sig < 350 && two[1].new_sig < 350);
  CHECK(std::fabs(two[0].new_mu - 1500 + (two[1].new_mu - 1500)) < 1e-6);
  CHECK(two[0].perf > two[1].perf);

  std::vector<RResult> tie = elo_mmr_round({fresh(1, 1), fresh(2, 1)}, cfg);
  CHECK_EQ(tie[0].new_rating, 1500);
  CHECK_EQ(tie[1].new_rating, 1500);
  CHECK(std::fabs(tie[0].new_mu - 1500) < 1e-6);

  // Ten equal newcomers: deltas strictly decrease with rank and sum to 0.
  std::vector<RPlayer> ten;
  for (int i = 0; i < 10; i++) {
    ten.push_back(fresh(100 + i, i + 1));
  }
  std::vector<RResult> r10 = elo_mmr_round(ten, cfg);
  for (int i = 1; i < 10; i++) {
    CHECK(r10[i].new_rating < r10[i - 1].new_rating);
  }
  CHECK_EQ(sum_delta(r10), 0LL);
  CHECK(r10[0].new_rating - 1500 == 1500 - r10[9].new_rating);

  // An upset gains more than a win between equals.
  RPlayer low{1, 1, 1300, 1300.0, 120.0}, high{2, 2, 1700, 1700.0, 120.0};
  std::vector<RResult> up = elo_mmr_round({low, high}, cfg);
  RPlayer e1{1, 1, 1500, 1500.0, 120.0}, e2{2, 2, 1500, 1500.0, 120.0};
  std::vector<RResult> even = elo_mmr_round({e1, e2}, cfg);
  CHECK(up[0].new_rating - up[0].old_rating >
        even[0].new_rating - even[0].old_rating);
  CHECK_EQ(sum_delta(up), 0LL);
  // An expected result moves established ratings only a little.
  RPlayer fav{2, 1, 1700, 1700.0, 120.0}, dog{1, 2, 1300, 1300.0, 120.0};
  std::vector<RResult> exp = elo_mmr_round({fav, dog}, cfg);
  CHECK(exp[0].new_rating >= exp[0].old_rating);
  CHECK(exp[0].new_rating - exp[0].old_rating <
        even[0].new_rating - even[0].old_rating);

  // Integer deltas stay exactly zero-sum on awkward fields with ties.
  std::vector<RPlayer> mix;
  int ranks[] = {1, 2, 2, 4, 5, 5, 5, 8, 9, 10, 11};
  for (int i = 0; i < 11; i++) {
    mix.push_back({200 + i, ranks[i], 1200 + 97 * i, 1200.0 + 97 * i + 0.37 * i,
                   90.0 + 13 * i});
  }
  std::vector<RResult> rm = elo_mmr_round(mix, cfg);
  CHECK_EQ(sum_delta(rm), 0LL);
  double mu_shift = 0;
  for (auto& r : rm) {
    mu_shift += r.new_mu - r.old_mu;
  }
  CHECK(std::fabs(mu_shift) < 1e-6);
  CHECK(std::fabs(rm[1].perf - rm[2].perf) <
        1e-6);  // tied players share one performance

  // Uncertainty converges towards sig_limit for a regular participant.
  RPlayer reg = fresh(1, 1), opp = fresh(2, 2);
  for (int i = 0; i < 200; i++) {
    std::vector<RResult> rr = elo_mmr_round({reg, opp}, cfg);
    reg.mu = rr[0].new_mu;
    reg.sig = rr[0].new_sig;
    reg.rating = rr[0].new_rating;
    opp.mu = rr[1].new_mu;
    opp.sig = rr[1].new_sig;
    opp.rating = rr[1].new_rating;
    reg.rank = i % 2 ? 1 : 2;
    opp.rank = i % 2 ? 2 : 1;
  }
  CHECK(std::fabs(reg.sig - cfg.sig_limit) < 0.5);
  CHECK(std::abs(reg.rating - (int)std::lround(reg.mu)) <= 2);

  CHECK(elo_mmr_round({}, cfg).empty());
  std::vector<RResult> solo = elo_mmr_round({fresh(7, 1)}, cfg);
  CHECK_EQ(solo[0].new_rating, 1500);
}
