// Pure judging logic: no I/O. The daemon loads a submission and its problem
// data, calls judge_run, and persists the result.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "proof_check.h"

namespace hm {

enum SubKind { SUB_ANSWER, SUB_CHECKPOINT, SUB_PROOF };

struct JudgeIn {
  int kind;
  std::string payload;
  std::string params_json;  // problem_instances.params
  std::string solver_key;   // answer: problems.solver_key
  std::string master_expr;  // checkpoint: problem_checkpoints.master_expr
  std::vector<std::string> variables;  // checkpoint: allowed free variables
  uint64_t sample_seed = 0;            // Schwartz-Zippel point stream
  int time_limit_ms = 2000;
  int trials = 24;
  // proof: problems.proof_spec (empty = not configured), proof_scoring,
  // proof_max_step, and the problem's checkpoints as milestones.
  std::string proof_spec_json;
  // proof: problems.statement_typst, read for a spec when none is set.
  std::string statement;
  bool proof_strict = false;
  int proof_max_step = 40;
  std::vector<ProofMilestone> milestones;
  // proof: the latest reviewer decision (proof_reviews), if any. Accepted
  // lines count as verified; a verdict overrides the engine's.
  std::vector<int> accepted_lines;
  std::string review_verdict;  // empty = no grade
  int review_score = 0;
  std::string review_note;
  std::string reviewer;  // handle
  // proof: the optional reader (docs/proof-reader.md); empty = off.
  std::function<std::string(const std::string&, int)> reader;
};

struct JudgeOut {
  // A person decides: the submission goes to the review queue with
  // `details` as the engine's report, and no verdict is recorded.
  bool review = false;
  std::string verdict;  // verdict_code enum label
  int score = 0;
  std::string details;  // JSON object
  int sz_trials = -1;   // -1 = NULL
  std::string ast;      // surface S-expression; empty = NULL
  int64_t cpu_us = 0;
};

JudgeOut judge_run(const JudgeIn& in);
int sub_kind_from(const std::string& label);

}  // namespace hm
