#include "check.h"
#include "json.h"
#include "judge.h"

using namespace hm;

static JudgeOut answer(const char* payload, const char* solver,
                       const char* params) {
  JudgeIn in;
  in.kind = SUB_ANSWER;
  in.payload = payload;
  in.solver_key = solver;
  in.params_json = params;
  return judge_run(in);
}

static JudgeOut checkpoint(const char* payload, const char* master,
                           std::vector<std::string> vars,
                           const char* params = "{}") {
  JudgeIn in;
  in.kind = SUB_CHECKPOINT;
  in.payload = payload;
  in.master_expr = master;
  in.variables = vars;
  in.params_json = params;
  in.sample_seed = 7;
  return judge_run(in);
}

static bool details_ok(const JudgeOut& o) {
  JVal v;
  std::string err;
  return json_parse(o.details, v, err) && v.t == J_OBJ;
}

void test_judge() {
  const char* tower = R"({"a":7,"b":12,"p":1009})";
  JudgeOut o = answer(" 767 ", "modular_tower", tower);
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK_EQ(o.score, 7);
  CHECK(details_ok(o));
  CHECK(o.ast.empty());
  o = answer("768", "modular_tower", tower);
  CHECK_EQ(o.verdict, std::string("wrong_answer"));
  CHECK_EQ(o.score, 0);
  CHECK(o.details.find("expected_sha256") != std::string::npos);
  CHECK(o.details.find(R"("767")") ==
        std::string::npos);  // the expected answer is never revealed
  o = answer("seven hundred", "modular_tower", tower);
  CHECK_EQ(o.verdict, std::string("parse_error"));
  CHECK(details_ok(o));
  o = answer("1534/2", "modular_tower", tower);
  CHECK_EQ(o.verdict, std::string("halmos"));
  o = answer("1", "no_such_solver", tower);
  CHECK_EQ(o.verdict, std::string("judge_error"));
  o = answer("1", "modular_tower", R"({"a":7})");
  CHECK_EQ(o.verdict, std::string("judge_error"));
  o = answer("1", "modular_tower", "not json");
  CHECK_EQ(o.verdict, std::string("judge_error"));

  o = checkpoint("(n^2+n)/2", "n(n+1)/2", {"n"});
  CHECK_EQ(o.verdict, std::string("halmos"));
  CHECK_EQ(o.score, 7);
  CHECK_EQ(o.sz_trials, 24);
  CHECK_EQ(o.ast, std::string("(/ (+ (^ n 2) n) 2)"));
  CHECK(details_ok(o));
  o = checkpoint("n^2/2", "n(n+1)/2", {"n"});
  CHECK_EQ(o.verdict, std::string("wrong_answer"));
  CHECK(o.details.find(R"("witness":{"n":)") != std::string::npos);
  CHECK(details_ok(o));
  o = checkpoint("n^2/2+", "n(n+1)/2", {"n"});
  CHECK_EQ(o.verdict, std::string("parse_error"));
  CHECK(o.details.find(R"("position":6)") != std::string::npos);
  CHECK(o.ast.empty());
  o = checkpoint("m+1", "n+1", {"n"});
  CHECK_EQ(o.verdict, std::string("parse_error"));
  CHECK(o.details.find("allowed: n") != std::string::npos);
  CHECK_EQ(o.ast, std::string("(+ m 1)"));
  o = checkpoint("4^(n/2)", "2^n", {"n"});
  CHECK_EQ(o.verdict, std::string("parse_error"));
  o = checkpoint("1/(n-n)", "n", {"n"});
  CHECK_EQ(o.verdict, std::string("wrong_answer"));
  // Template parameters from the instance: a=7, p=1009.
  o = checkpoint("7^n mod", "a^n", {"n"}, R"({"a":7})");
  CHECK_EQ(o.verdict, std::string("parse_error"));
  o = checkpoint("7^n", "a^n", {"n"}, R"({"a":7,"p":1009})");
  CHECK_EQ(o.verdict, std::string("halmos"));
  o = checkpoint("a^n", "a^n", {"n"}, R"({"a":7})");
  CHECK_EQ(o.verdict,
           std::string(
               "parse_error"));  // contestants see numbers, not template names
  o = checkpoint("1008", "p-1", {}, R"({"p":1009})");
  CHECK_EQ(o.verdict, std::string("halmos"));
  // Misconfigured problems are judge errors, never contestant errors.
  o = checkpoint("n", "n+", {"n"});
  CHECK_EQ(o.verdict, std::string("judge_error"));
  o = checkpoint("n", "n+k", {"n"});
  CHECK_EQ(o.verdict, std::string("judge_error"));
  o = checkpoint("n", "a^n", {"n"}, R"({"a":"seven"})");
  CHECK_EQ(o.verdict, std::string("judge_error"));

  JudgeIn proof;
  proof.kind = SUB_PROOF;
  proof.payload = "Suppose not.";
  // No proof spec: the proof goes to human review (see test_check.cpp).
  CHECK(judge_run(proof).review);
  CHECK_EQ(sub_kind_from("answer"), (int)SUB_ANSWER);
  CHECK_EQ(sub_kind_from("checkpoint"), (int)SUB_CHECKPOINT);
  CHECK_EQ(sub_kind_from("proof"), (int)SUB_PROOF);
}
