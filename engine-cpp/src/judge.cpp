#include "judge.h"

#include <algorithm>
#include <ctime>

#include "equiv.h"
#include "expr.h"
#include "json.h"
#include "proof_infer.h"
#include "sha256.h"
#include "solvers.h"

namespace hm {

static int64_t cpu_now_us() {
  timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static JudgeOut out_of(const char* verdict, int score,
                       const std::string& details) {
  JudgeOut o;
  o.verdict = verdict;
  o.score = score;
  o.details = details;
  return o;
}

static std::string err_json(const std::string& msg) {
  return "{\"error\":" + json_quote(msg) + "}";
}

static JudgeOut judge_answer(const JudgeIn& in, const JVal& params) {
  const SolverDef* s = solver_find(in.solver_key);
  if (!s) {
    return out_of("judge_error", 0,
                  err_json("unknown solver '" + in.solver_key + "'"));
  }
  SolveOut so = s->fn(params);
  if (!so.ok) {
    return out_of("judge_error", 0,
                  err_json("solver " + in.solver_key + ": " + so.err));
  }
  std::string want, got, err;
  if (!normalize_answer(so.answer, want, err)) {
    return out_of("judge_error", 0,
                  err_json("solver produced a malformed answer: " + err));
  }
  if (!normalize_answer(in.payload, got, err)) {
    return out_of("parse_error", 0, err_json(err));
  }
  if (got == want) {
    return out_of("halmos", 7, "{\"answer\":" + json_quote(got) + "}");
  }
  uint8_t h[32];
  sha256(want.data(), want.size(), h);
  return out_of("wrong_answer", 0,
                "{\"answer\":" + json_quote(got) + ",\"expected_sha256\":\"" +
                    hex_encode(h, 32) + "\"}");
}

static JudgeOut judge_checkpoint(const JudgeIn& in, const JVal& params) {
  std::vector<Binding> binds;
  for (auto& kv : params.obj) {
    int64_t v;
    if (!json_int(kv.second, v)) {
      return out_of(
          "judge_error", 0,
          err_json("instance parameter '" + kv.first + "' is not an integer"));
    }
    binds.push_back({kv.first, v});
  }
  Expr master, cand;
  ExprErr pe;
  std::string err;
  if (!expr_parse(in.master_expr, master, pe)) {
    return out_of("judge_error", 0,
                  err_json("master expression: " + pe.msg + " at " +
                           std::to_string(pe.pos)));
  }
  if (!expr_check_exponents(master, err)) {
    return out_of("judge_error", 0, err_json("master expression: " + err));
  }
  for (auto& v : expr_vars(master)) {
    bool ok = std::find(in.variables.begin(), in.variables.end(), v) !=
              in.variables.end();
    for (auto& b : binds) {
      if (b.name == v) {
        ok = true;
      }
    }
    if (!ok) {
      return out_of(
          "judge_error", 0,
          err_json("master expression uses undeclared variable '" + v + "'"));
    }
  }
  if (!expr_parse(in.payload, cand, pe)) {
    return out_of("parse_error", 0,
                  "{\"error\":" + json_quote(pe.msg) +
                      ",\"position\":" + std::to_string(pe.pos) + "}");
  }
  std::string ast = expr_sexpr(cand);
  auto with_ast = [&](JudgeOut o) {
    o.ast = ast;
    return o;
  };
  for (auto& v : expr_vars(cand)) {
    if (std::find(in.variables.begin(), in.variables.end(), v) ==
        in.variables.end()) {
      std::string allowed;
      for (auto& a : in.variables) {
        if (!allowed.empty()) {
          allowed += ", ";
        }
        allowed += a;
      }
      return with_ast(
          out_of("parse_error", 0,
                 err_json("unknown variable '" + v + "'" +
                          (allowed.empty() ? "; the answer must be a constant"
                                           : "; allowed: " + allowed))));
    }
  }
  if (!expr_check_exponents(cand, err)) {
    return with_ast(out_of("parse_error", 0, err_json(err)));
  }
  EquivRes r = equiv_check(master, cand, in.variables, binds, in.sample_seed,
                           in.trials, (int64_t)in.time_limit_ms * 1000);
  JudgeOut o;
  switch (r.status) {
    case EQ_SAME:
      o = out_of("halmos", 7,
                 "{\"trials\":" + std::to_string(r.trials) +
                     ",\"skipped\":" + std::to_string(r.skipped) + "}");
      break;
    case EQ_DIFF: {
      std::string w = "{";
      for (size_t i = 0; i < r.witness.size(); i++) {
        if (i) {
          w += ',';
        }
        w += json_quote(r.witness[i].first) + ':' +
             std::to_string(r.witness[i].second);
      }
      w += '}';
      o = out_of(
          "wrong_answer", 0,
          "{\"trials\":" + std::to_string(r.trials) + ",\"witness\":" + w +
              ",\"expected\":" + std::to_string(r.want) +
              ",\"got\":" + std::to_string(r.got) + ",\"modulus\":1000000007}");
      break;
    }
    case EQ_UNDEF:
      o = out_of("wrong_answer", 0, err_json(r.err));
      break;
    case EQ_TIMEOUT:
      o = out_of("time_limit", 0, err_json(r.err));
      break;
    default:
      o = out_of("judge_error", 0, err_json(r.err));
      break;
  }
  o.sz_trials = r.trials;
  return with_ast(o);
}

static JudgeOut review_of(const std::string& reason) {
  JudgeOut o;
  o.review = true;
  o.details = "{\"engine\":\"proof/1\",\"reason\":" + json_quote(reason) + "}";
  return o;
}

// Typed proofs are checked by proof_check against the problem's proof
// spec or, when the setter configured none, the one its statement states
// ("Prove that $sqrt(2)$ is irrational."). Anything else (photos only, a
// statement the judge cannot read) waits for a person.
static JudgeOut check_proof(const JudgeIn& in, const JVal& params) {
  ProofCheckIn pc;
  std::string err;
  std::string inferred;  // the spec read from the statement, as JSON
  if (in.proof_spec_json.empty()) {
    std::string why;
    if (!proof_spec_infer(in.statement, pc.spec, why)) {
      return review_of("this problem has no automatic proof checking (" + why +
                       ")");
    }
    inferred = proof_spec_json(pc.spec);
  } else if (!proof_spec_from_json(in.proof_spec_json, pc.spec, err)) {
    return out_of("judge_error", 0, err_json(err));
  }
  if (in.payload.find('$') == std::string::npos) {
    return review_of("the proof has no typed math to check");
  }
  for (auto& kv : params.obj) {
    int64_t v;
    if (!json_int(kv.second, v)) {
      return out_of(
          "judge_error", 0,
          err_json("instance parameter '" + kv.first + "' is not an integer"));
    }
    pc.params.push_back({kv.first, v});
  }
  pc.spec.strict = in.proof_strict;
  pc.spec.max_step = in.proof_max_step;
  pc.text = in.payload;
  pc.milestones = in.milestones;
  pc.accepted_lines = in.accepted_lines;
  pc.seed = in.sample_seed;
  pc.reader = in.reader;
  ProofCheckOut r = proof_check(pc);
  JudgeOut o;
  o.review = r.review;
  o.verdict = r.verdict;
  o.score = r.score;
  o.details = r.report;
  // The report says what was checked, so a reviewer can see the reading.
  if (!inferred.empty() && o.details.size() >= 2 && o.details.back() == '}') {
    o.details.pop_back();
    o.details += ",\"spec_from_statement\":" + inferred + "}";
  }
  return o;
}

// A reviewer's grade is final: the engine still writes its report (with the
// accepted lines), and the grade replaces its verdict.
static JudgeOut judge_proof(const JudgeIn& in, const JVal& params) {
  JudgeOut o = check_proof(in, params);
  if (in.review_verdict.empty()) {
    return o;
  }
  std::string review = "{\"by\":" + json_quote(in.reviewer) +
                       ",\"verdict\":" + json_quote(in.review_verdict) +
                       ",\"score\":" + std::to_string(in.review_score) +
                       ",\"note\":" + json_quote(in.review_note) + "}";
  if (o.details.size() >= 2 && o.details.back() == '}') {
    o.details.pop_back();
    o.details += (o.details.size() > 1 ? "," : "") +
                 std::string("\"review\":") + review + "}";
  } else {
    o.details = "{\"review\":" + review + "}";
  }
  o.review = false;
  o.verdict = in.review_verdict;
  o.score = in.review_score;
  return o;
}

JudgeOut judge_run(const JudgeIn& in) {
  int64_t t0 = cpu_now_us();
  JudgeOut o;
  JVal params;
  std::string err;
  if (!json_parse(in.params_json.empty() ? "{}" : in.params_json, params,
                  err) ||
      params.t != J_OBJ) {
    o = out_of("judge_error", 0,
               err_json("instance params are not a JSON object: " + err));
  } else if (in.kind == SUB_PROOF) {
    o = judge_proof(in, params);
  } else if (in.kind == SUB_ANSWER) {
    o = judge_answer(in, params);
  } else {
    o = judge_checkpoint(in, params);
  }
  o.cpu_us = cpu_now_us() - t0;
  return o;
}

int sub_kind_from(const std::string& label) {
  if (label == "answer") {
    return SUB_ANSWER;
  }
  if (label == "checkpoint") {
    return SUB_CHECKPOINT;
  }
  return SUB_PROOF;
}

}  // namespace hm
