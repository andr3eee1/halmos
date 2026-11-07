#include "lp.h"

namespace hm {

namespace {

struct Tableau {
  int m = 0;     // constraint rows; row m is the objective
  int cols = 0;  // variable columns; column cols is the right-hand side
  std::vector<std::vector<Rat>> t;
  std::vector<int> basis;
  std::vector<bool> dead;  // redundant rows
  int64_t* work = nullptr;
  int64_t limit = 0;

  bool pivot(int r, int j) {
    std::vector<Rat>& row = t[r];
    Rat p = row[j];
    std::vector<int> nz;
    for (int k = 0; k <= cols; k++) {
      if (row[k].n != 0) {
        if (!rat_div(row[k], p, row[k])) {
          return false;
        }
        nz.push_back(k);
      }
    }
    for (int i = 0; i <= m; i++) {
      if (i == r || t[i][j].n == 0) {
        continue;
      }
      Rat f = t[i][j];
      for (int k : nz) {
        Rat x;
        if (!rat_mul(f, row[k], x) || !rat_sub(t[i][k], x, t[i][k])) {
          return false;
        }
      }
      *work += (int64_t)nz.size();
    }
    basis[r] = j;
    return *work <= limit;
  }

  // Minimizes the objective row over columns allowed[j]. 1 optimal,
  // 2 unbounded, -1 gave up.
  int run(const std::vector<bool>& allowed) {
    for (int iter = 0; iter < 20000; iter++) {
      int enter = -1;
      for (int j = 0; j < cols; j++) {
        if (allowed[j] && t[m][j].n < 0) {
          enter = j;
          break;
        }
      }
      if (enter < 0) {
        return 1;
      }
      int leave = -1;
      Rat best;
      for (int i = 0; i < m; i++) {
        if (dead[i] || t[i][enter].n <= 0) {
          continue;
        }
        Rat ratio;
        if (!rat_div(t[i][cols], t[i][enter], ratio)) {
          return -1;
        }
        int c = leave < 0 ? -1 : rat_cmp(ratio, best);
        if (leave < 0 || c < 0 || (c == 0 && basis[i] < basis[leave])) {
          leave = i;
          best = ratio;
        }
      }
      if (leave < 0) {
        return 2;
      }
      if (!pivot(leave, enter)) {
        return -1;
      }
    }
    return -1;
  }

  // Objective row for minimizing cost . x with the current basis.
  bool set_objective(const std::vector<Rat>& cost) {
    std::vector<Rat>& z = t[m];
    for (int k = 0; k <= cols; k++) {
      z[k] = k < cols ? cost[k] : Rat{0, 1};
    }
    for (int i = 0; i < m; i++) {
      Rat cb = cost[basis[i]];
      if (dead[i] || cb.n == 0) {
        continue;
      }
      for (int k = 0; k <= cols; k++) {
        Rat x;
        if (t[i][k].n != 0 &&
            (!rat_mul(cb, t[i][k], x) || !rat_sub(z[k], x, z[k]))) {
          return false;
        }
      }
    }
    return true;
  }
};

}  // namespace

int lp_solve(const std::vector<std::vector<Rat>>& a, const std::vector<Rat>& b,
             const std::vector<Rat>& c, LpOut& out, int64_t& work,
             int64_t limit) {
  int m = (int)a.size();
  int n = m ? (int)a[0].size() : (int)c.size();
  Tableau tb;
  tb.m = m;
  tb.cols = n + m;
  tb.work = &work;
  tb.limit = limit;
  tb.t.assign(m + 1, std::vector<Rat>(n + m + 1, Rat{0, 1}));
  tb.basis.assign(m, 0);
  tb.dead.assign(m, false);
  for (int i = 0; i < m; i++) {
    bool neg = b[i].n < 0;
    for (int j = 0; j < n; j++) {
      tb.t[i][j] = neg ? Rat{-a[i][j].n, a[i][j].d} : a[i][j];
    }
    tb.t[i][n + i] = Rat{1, 1};
    tb.t[i][n + m] = neg ? Rat{-b[i].n, b[i].d} : b[i];
    tb.basis[i] = n + i;
  }

  // Phase 1: drive the artificial variables to zero.
  std::vector<Rat> cost(n + m, Rat{0, 1});
  for (int i = 0; i < m; i++) {
    cost[n + i] = Rat{1, 1};
  }
  std::vector<bool> all(n + m, true);
  if (!tb.set_objective(cost)) {
    return -1;
  }
  int r = tb.run(all);
  if (r != 1) {
    return -1;
  }
  if (tb.t[m][n + m].n != 0) {
    return 0;  // the minimum of the artificial sum is positive
  }
  for (int i = 0; i < m; i++) {
    if (tb.basis[i] < n) {
      continue;
    }
    int j = 0;
    while (j < n && tb.t[i][j].n == 0) {
      j++;
    }
    if (j == n) {
      tb.dead[i] = true;
    } else if (!tb.pivot(i, j)) {
      return -1;
    }
  }

  // Phase 2: maximize c . x, that is minimize -c . x, without artificials.
  std::vector<bool> orig(n + m, false);
  for (int j = 0; j < n; j++) {
    orig[j] = true;
  }
  bool unbounded = false;
  if (!c.empty()) {
    std::vector<Rat> cost2(n + m, Rat{0, 1});
    for (int j = 0; j < n; j++) {
      cost2[j] = Rat{-c[j].n, c[j].d};
    }
    if (!tb.set_objective(cost2)) {
      return -1;
    }
    r = tb.run(orig);
    if (r < 0) {
      return -1;
    }
    unbounded = r == 2;
  }

  out.x.assign(n, Rat{0, 1});
  for (int i = 0; i < m; i++) {
    if (!tb.dead[i] && tb.basis[i] < n) {
      out.x[tb.basis[i]] = tb.t[i][n + m];
    }
  }
  out.obj = Rat{0, 1};
  for (int j = 0; j < (int)c.size(); j++) {
    Rat x;
    if (!rat_mul(c[j], out.x[j], x) || !rat_add(out.obj, x, out.obj)) {
      return -1;
    }
  }
  out.unbounded = unbounded;
  return 1;
}

}  // namespace hm
