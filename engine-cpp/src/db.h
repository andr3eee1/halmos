// PostgreSQL access for halmosd (libpq). One connection per thread; connects
// as the least-privilege role halmos_judge.
#pragma once
#include <libpq-fe.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "elommr.h"
#include "judge.h"

namespace hm {

struct Db {
  PGconn* c = nullptr;
  std::string url;
};

// Owns one PGresult for the duration of a scope.
struct PgRes {
  PGresult* r = nullptr;

  explicit PgRes(PGresult* x) : r(x) {}

  ~PgRes() {
    if (r) {
      PQclear(r);
    }
  }

  PgRes(const PgRes&) = delete;
  PgRes& operator=(const PgRes&) = delete;
};

struct Claim {
  int64_t id = 0, user_id = 0, problem_id = 0;
  int64_t contest_id = -1, instance_id = -1, checkpoint_id = -1;  // -1 = NULL
  int kind = SUB_PROOF;
  std::string payload;
  int latest_attempt = 0;
};

bool db_connect(Db& d, const std::string& url, std::string& err);
void db_close(Db& d);
// Reconnects when the connection is broken.
bool db_ensure(Db& d, std::string& err);

// 1 = claimed (status queued -> judging), 0 = nothing to do, -1 = error.
int db_claim(Db& d, int64_t id, Claim& c, std::string& err);
// Releases a claimed submission back to 'queued' after a transient failure.
bool db_release(Db& d, int64_t id, std::string& err);
// 1 = loaded, 0 = problem data missing (judge_error), -1 = error.
int db_load(Db& d, const Claim& c, JudgeIn& in, std::string& err);
bool db_record(Db& d, const Claim& c, const JudgeOut& o,
               const std::string& host, const std::string& version,
               std::string& err);
// Moves a claimed proof to the review queue and stores the engine's report.
bool db_record_review(Db& d, const Claim& c, const JudgeOut& o,
                      const std::string& version, std::string& err);
bool db_plag_candidates(Db& d, const Claim& c, int window,
                        std::vector<std::pair<int64_t, std::string>>& out,
                        std::string& err);
bool db_plag_insert(Db& d, int64_t problem_id, int64_t a, int64_t b, int dist,
                    double sim, std::string& err);
// Resets stale 'judging' rows (crashed worker) and lists every queued id.
bool db_recover(Db& d, std::vector<int64_t>& ids, std::string& err);
// 1 = applied, 0 = skipped (msg says why), -1 = error.
int db_apply_ratings(Db& d, int64_t contest_id, const RatingCfg& cfg,
                     int& players, std::string& msg);
bool db_ping(Db& d, std::string& err);

}  // namespace hm
