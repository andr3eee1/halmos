#include "elommr.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace hm {

static const double PI = 3.14159265358979323846;

struct Opp {
  double mu, s, w;  // logistic location, scale, weight 1/s
  int rank;
};

// g(p) = sum_j w_j * phi_ij(p); strictly increasing in p.
static void perf_eval(const std::vector<Opp>& o, int rank, double p, double& g,
                      double& dg) {
  g = 0;
  dg = 0;
  for (auto& x : o) {
    double t = std::tanh((p - x.mu) / (2 * x.s));
    double sech2 = 1 - t * t;
    // d/dp of -log-likelihood: an opponent who beat us contributes tanh+1,
    // one we beat tanh-1, a tie both.
    double k = x.rank == rank ? 2.0 : 1.0;
    double off = x.rank < rank ? 1.0 : (x.rank > rank ? -1.0 : 0.0);
    g += x.w * (k * t + off);
    dg += x.w * k * sech2 / (2 * x.s);
  }
}

// Safeguarded Newton on a bracket that always contains the unique root.
static double solve_perf(const std::vector<Opp>& o, int rank, double guess) {
  double lo = -10000, hi = 20000, p = guess;
  for (int it = 0; it < 100; it++) {
    double g, dg;
    perf_eval(o, rank, p, g, dg);
    if (g > 0) {
      hi = p;
    } else {
      lo = p;
    }
    double np = dg > 0 ? p - g / dg : (lo + hi) / 2;
    if (!(np > lo && np < hi)) {
      np = (lo + hi) / 2;
    }
    if (std::fabs(np - p) < 1e-7 || hi - lo < 1e-7) {
      return np;
    }
    p = np;
  }
  return p;
}

std::vector<RResult> elo_mmr_round(const std::vector<RPlayer>& ps,
                                   const RatingCfg& cfg) {
  size_t n = ps.size();
  std::vector<RResult> out(n);
  if (n == 0) {
    return out;
  }
  double b2 = cfg.beta * cfg.beta, l2 = cfg.sig_limit * cfg.sig_limit;
  double gamma2 = l2 * l2 / (b2 - l2);
  std::vector<double> sig_pre(n);
  std::vector<Opp> opp(n);
  for (size_t i = 0; i < n; i++) {
    sig_pre[i] = std::sqrt(ps[i].sig * ps[i].sig + gamma2);
    double s = std::sqrt(3.0) / PI * std::sqrt(sig_pre[i] * sig_pre[i] + b2);
    opp[i] = {ps[i].mu, s, 1.0 / s, ps[i].rank};
  }
  std::vector<double> mu_new(n), sig_new(n);
  for (size_t i = 0; i < n; i++) {
    double p = solve_perf(opp, ps[i].rank, ps[i].mu);
    double prec = 1.0 / (sig_pre[i] * sig_pre[i]), pb = 1.0 / b2;
    mu_new[i] = (ps[i].mu * prec + p * pb) / (prec + pb);
    sig_new[i] = 1.0 / std::sqrt(prec + pb);
    out[i].perf = p;
  }
  // Zero-sum: remove the mean mu shift.
  double shift = 0;
  for (size_t i = 0; i < n; i++) {
    shift += mu_new[i] - ps[i].mu;
  }
  shift /= (double)n;
  for (size_t i = 0; i < n; i++) {
    mu_new[i] -= shift;
  }
  // Integer deltas tracking mu, apportioned to sum to exactly 0.
  std::vector<double> u(n);
  double tbar = 0;
  for (size_t i = 0; i < n; i++) {
    u[i] = mu_new[i] - ps[i].rating;
    tbar += u[i];
  }
  tbar /= (double)n;
  std::vector<int> d(n);
  long long sum = 0;
  for (size_t i = 0; i < n; i++) {
    u[i] -= tbar;
    d[i] = (int)std::floor(u[i]);
    sum += d[i];
  }
  std::vector<size_t> ord(n);
  std::iota(ord.begin(), ord.end(), 0);
  std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
    double fa = u[a] - d[a], fb = u[b] - d[b];
    if (fa != fb) {
      return fa > fb;
    }
    return ps[a].user_id < ps[b].user_id;
  });
  for (size_t k = 0; sum < 0 && k < n; k++) {
    d[ord[k]]++;
    sum++;
  }
  for (size_t i = 0; i < n; i++) {
    out[i].user_id = ps[i].user_id;
    out[i].rank = ps[i].rank;
    out[i].old_rating = ps[i].rating;
    out[i].new_rating = ps[i].rating + d[i];
    out[i].old_mu = ps[i].mu;
    out[i].old_sig = ps[i].sig;
    out[i].new_mu = mu_new[i];
    out[i].new_sig = sig_new[i];
  }
  return out;
}

}  // namespace hm
