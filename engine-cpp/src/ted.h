// Zhang-Shasha ordered tree edit distance (unit insert/delete/relabel costs).
// Time O(|A||B| min(depth,leaves)_A min(depth,leaves)_B), memory O(|A||B|).
#pragma once
#include <string>
#include <vector>

namespace hm {

// Nodes are numbered 1..n in postorder; index 0 is the empty forest.
struct Tree {
  std::vector<std::string> lab;
  std::vector<int> lml;  // leftmost leaf descendant
  std::vector<int> kr;   // keyroots, ascending
};

const int TREE_MAX_NODES = 2000;

// Parses "(op child ...)" / "atom" as produced by expr_sexpr.
bool tree_from_sexpr(const std::string& s, Tree& t, std::string& err);

inline int tree_size(const Tree& t) {
  return (int)t.lab.size() - 1;
}

int ted_distance(const Tree& a, const Tree& b);
// 1 - d / max(|A|, |B|), in [0, 1].
double ted_similarity(int dist, int na, int nb);

}  // namespace hm
