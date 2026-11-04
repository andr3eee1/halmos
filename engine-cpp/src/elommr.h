// Elo-MMR rating update (Ebtekar & Liu, 2021), Gaussian-approximation variant
// (Elo-MMR chi), for one multiplayer round with ties.
//
//   1. Diffusion:   sig^2 += gamma^2, gamma chosen so sig converges to
//   sig_limit.
//   2. Performance: p_i solves  sum_j w_j * phi_ij(p) = 0, where each opponent
//   j
//      contributes a logistic term of scale s_j = sqrt(3)/pi * sqrt(sig_j^2 +
//      beta^2): tanh((p-mu_j)/2s_j) + 1 if j ranked better, - 1 if worse,
//      2*tanh(...) if tied (every player ties with themselves).
//   3. Update:      Gaussian posterior of the prior N(mu, sig^2) and
//   observation N(p, beta^2).
//   4. Zero-sum:    mu shifts are re-centred to sum to 0, and integer display
//      deltas are apportioned (largest remainder) so they also sum to exactly
//      0.
#pragma once
#include <cstdint>
#include <vector>

namespace hm {

struct RatingCfg {
  double beta = 200.0;      // performance noise
  double sig_limit = 80.0;  // steady-state uncertainty for regular participants
};

struct RPlayer {
  int64_t user_id;
  int rank;    // 1 = best; equal ranks are ties
  int rating;  // displayed integer rating
  double mu, sig;
};

struct RResult {
  int64_t user_id;
  int rank;
  int old_rating, new_rating;
  double old_mu, old_sig, new_mu, new_sig;
  double perf;
};

std::vector<RResult> elo_mmr_round(const std::vector<RPlayer>& ps,
                                   const RatingCfg& cfg);

}  // namespace hm
