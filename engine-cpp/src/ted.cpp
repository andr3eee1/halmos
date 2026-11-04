#include "ted.h"

#include <algorithm>

namespace hm {

struct RawNode {
  std::string lab;
  std::vector<int> kids;
};

struct SP {
  const std::string* s;
  size_t i;
  std::vector<RawNode> nodes;
  std::string err;
};

static void sws(SP& p) {
  while (p.i < p.s->size() && (*p.s)[p.i] == ' ') {
    p.i++;
  }
}

static bool atom_char(char c) {
  return c != ' ' && c != '(' && c != ')';
}

static int s_node(SP& p, int depth) {
  if (depth > 512) {
    p.err = "tree is nested too deeply";
    return -1;
  }
  if ((int)p.nodes.size() >= TREE_MAX_NODES) {
    p.err = "tree has too many nodes";
    return -1;
  }
  sws(p);
  const std::string& s = *p.s;
  if (p.i >= s.size()) {
    p.err = "unexpected end of tree";
    return -1;
  }
  if (s[p.i] == '(') {
    p.i++;
    sws(p);
    size_t b = p.i;
    while (p.i < s.size() && atom_char(s[p.i])) {
      p.i++;
    }
    if (p.i == b) {
      p.err = "missing node label";
      return -1;
    }
    int id = (int)p.nodes.size();
    p.nodes.push_back({s.substr(b, p.i - b), {}});
    for (;;) {
      sws(p);
      if (p.i >= s.size()) {
        p.err = "unterminated '('";
        return -1;
      }
      if (s[p.i] == ')') {
        p.i++;
        return id;
      }
      int c = s_node(p, depth + 1);
      if (c < 0) {
        return -1;
      }
      p.nodes[id].kids.push_back(c);
    }
  }
  if (s[p.i] == ')') {
    p.err = "unexpected ')'";
    return -1;
  }
  size_t b = p.i;
  while (p.i < s.size() && atom_char(s[p.i])) {
    p.i++;
  }
  p.nodes.push_back({s.substr(b, p.i - b), {}});
  return (int)p.nodes.size() - 1;
}

// Postorder numbering; returns the postorder index of `id`.
static int post(const std::vector<RawNode>& nd, int id, Tree& t) {
  int first = -1;
  for (int c : nd[id].kids) {
    int pc = post(nd, c, t);
    if (first < 0) {
      first = t.lml[pc];
    }
  }
  t.lab.push_back(nd[id].lab);
  int me = (int)t.lab.size() - 1;
  t.lml.push_back(first < 0 ? me : first);
  return me;
}

bool tree_from_sexpr(const std::string& s, Tree& t, std::string& err) {
  SP p{&s, 0, {}, ""};
  t = Tree();
  int root = s_node(p, 0);
  if (root < 0) {
    err = p.err;
    return false;
  }
  sws(p);
  if (p.i != s.size()) {
    err = "trailing characters after tree";
    return false;
  }
  t.lab.push_back("");
  t.lml.push_back(0);
  post(p.nodes, root, t);
  int n = tree_size(t);
  std::vector<char> seen(n + 1, 0);
  for (int i = n; i >= 1; i--) {
    if (!seen[t.lml[i]]) {
      seen[t.lml[i]] = 1;
      t.kr.push_back(i);
    }
  }
  std::reverse(t.kr.begin(), t.kr.end());
  return true;
}

int ted_distance(const Tree& a, const Tree& b) {
  int n = tree_size(a), m = tree_size(b);
  if (n == 0 || m == 0) {
    return n + m;
  }
  int W = m + 1;
  std::vector<int> td((size_t)(n + 1) * W, 0), fd((size_t)(n + 1) * W, 0);
  auto TD = [&](int i, int j) -> int& {
    return td[(size_t)i * W + j];
  };
  auto FD = [&](int i, int j) -> int& {
    return fd[(size_t)i * W + j];
  };
  for (int i : a.kr) {
    for (int j : b.kr) {
      int li = a.lml[i], lj = b.lml[j];
      FD(li - 1, lj - 1) = 0;
      for (int x = li; x <= i; x++) {
        FD(x, lj - 1) = FD(x - 1, lj - 1) + 1;
      }
      for (int y = lj; y <= j; y++) {
        FD(li - 1, y) = FD(li - 1, y - 1) + 1;
      }
      for (int x = li; x <= i; x++) {
        for (int y = lj; y <= j; y++) {
          int del = FD(x - 1, y) + 1, ins = FD(x, y - 1) + 1;
          if (a.lml[x] == li && b.lml[y] == lj) {
            int rel = FD(x - 1, y - 1) + (a.lab[x] == b.lab[y] ? 0 : 1);
            FD(x, y) = std::min({del, ins, rel});
            TD(x, y) = FD(x, y);
          } else {
            int sub = FD(a.lml[x] - 1, b.lml[y] - 1) + TD(x, y);
            FD(x, y) = std::min({del, ins, sub});
          }
        }
      }
    }
  }
  return TD(n, m);
}

double ted_similarity(int dist, int na, int nb) {
  int mx = std::max(na, nb);
  if (mx == 0) {
    return 1.0;
  }
  double s = 1.0 - (double)dist / mx;
  return s < 0 ? 0 : s;
}

}  // namespace hm
