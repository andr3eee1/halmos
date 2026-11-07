#include "db.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "json.h"

namespace hm {

static PGresult* q(Db& d, const char* sql,
                   const std::vector<const char*>& args) {
  return PQexecParams(d.c, sql, (int)args.size(), nullptr, args.data(), nullptr,
                      nullptr, 0);
}

static bool ok_cmd(PGresult* r) {
  return r && PQresultStatus(r) == PGRES_COMMAND_OK;
}

static bool ok_rows(PGresult* r) {
  return r && PQresultStatus(r) == PGRES_TUPLES_OK;
}

static std::string pg_err(Db& d, PGresult* r) {
  const char* m = r ? PQresultErrorMessage(r) : nullptr;
  std::string s = m && *m ? m : PQerrorMessage(d.c);
  while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) {
    s.pop_back();
  }
  return s;
}

static int64_t col_i64(PGresult* r, int row, int col, int64_t null_v) {
  if (PQgetisnull(r, row, col)) {
    return null_v;
  }
  return strtoll(PQgetvalue(r, row, col), nullptr, 10);
}

static std::string col_str(PGresult* r, int row, int col) {
  return PQgetisnull(r, row, col)
             ? std::string()
             : std::string(PQgetvalue(r, row, col),
                           (size_t)PQgetlength(r, row, col));
}

static bool exec_simple(Db& d, const char* sql, std::string& err) {
  PgRes r(PQexec(d.c, sql));
  if (!ok_cmd(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  return true;
}

bool db_connect(Db& d, const std::string& url, std::string& err) {
  db_close(d);
  d.url = url;
  d.c = PQconnectdb(url.c_str());
  if (PQstatus(d.c) != CONNECTION_OK) {
    err = pg_err(d, nullptr);
    db_close(d);
    return false;
  }
  PgRes r(PQexec(d.c, "SET application_name = 'halmosd'"));
  return true;
}

void db_close(Db& d) {
  if (d.c) {
    PQfinish(d.c);
  }
  d.c = nullptr;
}

bool db_ensure(Db& d, std::string& err) {
  if (d.c && PQstatus(d.c) == CONNECTION_OK) {
    return true;
  }
  return db_connect(d, d.url, err);
}

bool db_ping(Db& d, std::string& err) {
  PgRes r(PQexec(d.c, "SELECT 1"));
  if (!ok_rows(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  return true;
}

int db_claim(Db& d, int64_t id, Claim& c, std::string& err) {
  std::string sid = std::to_string(id);
  PgRes r(q(d,
            "UPDATE submissions SET status = 'judging' "
            " WHERE id = $1 AND status = 'queued' "
            "RETURNING id, user_id, problem_id, contest_id, instance_id, "
            "          checkpoint_id, kind::text, payload, latest_attempt",
            {sid.c_str()}));
  if (!ok_rows(r.r)) {
    err = pg_err(d, r.r);
    return -1;
  }
  if (PQntuples(r.r) == 0) {
    return 0;
  }
  c.id = col_i64(r.r, 0, 0, 0);
  c.user_id = col_i64(r.r, 0, 1, 0);
  c.problem_id = col_i64(r.r, 0, 2, 0);
  c.contest_id = col_i64(r.r, 0, 3, -1);
  c.instance_id = col_i64(r.r, 0, 4, -1);
  c.checkpoint_id = col_i64(r.r, 0, 5, -1);
  c.kind = sub_kind_from(col_str(r.r, 0, 6));
  c.payload = col_str(r.r, 0, 7);
  c.latest_attempt = (int)col_i64(r.r, 0, 8, 0);
  return 1;
}

bool db_release(Db& d, int64_t id, std::string& err) {
  std::string sid = std::to_string(id);
  PgRes r(q(d,
            "UPDATE submissions SET status = 'queued' "
            " WHERE id = $1 AND status = 'judging'",
            {sid.c_str()}));
  if (!ok_cmd(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  return true;
}

int db_load(Db& d, const Claim& c, JudgeIn& in, std::string& err) {
  std::string pid = std::to_string(c.problem_id);
  std::string iid = std::to_string(c.instance_id);
  std::string kid = std::to_string(c.checkpoint_id);
  PgRes r(
      q(d,
        "SELECT p.solver_key, p.time_limit_ms, i.params::text, "
        "       k.master_expr, array_to_json(k.variables)::text, "
        "       p.proof_spec::text, p.proof_scoring::text, p.proof_max_step, "
        "       p.statement_typst "
        "  FROM problems p "
        "  LEFT JOIN problem_instances i ON i.id = $2 "
        "  LEFT JOIN problem_checkpoints k ON k.id = $3 "
        " WHERE p.id = $1",
        {pid.c_str(), c.instance_id < 0 ? nullptr : iid.c_str(),
         c.checkpoint_id < 0 ? nullptr : kid.c_str()}));
  if (!ok_rows(r.r)) {
    err = pg_err(d, r.r);
    return -1;
  }
  if (PQntuples(r.r) == 0) {
    err = "problem " + pid + " not found";
    return 0;
  }
  in.kind = c.kind;
  in.payload = c.payload;
  in.solver_key = col_str(r.r, 0, 0);
  in.time_limit_ms = (int)col_i64(r.r, 0, 1, 2000);
  in.params_json = col_str(r.r, 0, 2);
  if (c.instance_id >= 0 && PQgetisnull(r.r, 0, 2)) {
    err = "instance not found";
    return 0;
  }
  in.master_expr = col_str(r.r, 0, 3);
  in.variables.clear();
  if (c.kind == SUB_CHECKPOINT) {
    if (PQgetisnull(r.r, 0, 3)) {
      err = "checkpoint not found";
      return 0;
    }
    JVal arr;
    std::string jerr;
    if (!json_parse(col_str(r.r, 0, 4), arr, jerr) || arr.t != J_ARR) {
      err = "checkpoint variables are malformed";
      return 0;
    }
    for (auto& v : arr.arr) {
      if (v.t == J_STR) {
        in.variables.push_back(v.s);
      }
    }
  }
  in.proof_spec_json.clear();
  in.statement.clear();
  in.milestones.clear();
  if (c.kind == SUB_PROOF) {
    if (!PQgetisnull(r.r, 0, 5)) {
      in.proof_spec_json = col_str(r.r, 0, 5);
    }
    in.statement = col_str(r.r, 0, 8);
    in.proof_strict = col_str(r.r, 0, 6) == "strict";
    in.proof_max_step = (int)col_i64(r.r, 0, 7, 40);
    // The problem's checkpoints are the proof's milestones.
    PgRes m(q(d,
              "SELECT ordinal, master_expr, points FROM problem_checkpoints "
              " WHERE problem_id = $1 ORDER BY ordinal",
              {pid.c_str()}));
    if (!ok_rows(m.r)) {
      err = pg_err(d, m.r);
      return -1;
    }
    for (int i = 0; i < PQntuples(m.r); i++) {
      ProofMilestone ms;
      ms.ordinal = (int)col_i64(m.r, i, 0, 0);
      ms.relation = col_str(m.r, i, 1);
      ms.points = (int)col_i64(m.r, i, 2, 0);
      in.milestones.push_back(ms);
    }
  }
  in.accepted_lines.clear();
  in.review_verdict.clear();
  in.review_score = 0;
  in.review_note.clear();
  in.reviewer.clear();
  if (c.kind == SUB_PROOF) {
    // The latest reviewer decision applies to every later attempt.
    std::string sid = std::to_string(c.id);
    PgRes v(
        q(d,
          "SELECT array_to_json(r.accepted_lines)::text, r.verdict::text, "
          "       r.score, r.note, u.handle "
          "  FROM proof_reviews r LEFT JOIN users u ON u.id = r.reviewer_id "
          " WHERE r.submission_id = $1 ORDER BY r.id DESC LIMIT 1",
          {sid.c_str()}));
    if (!ok_rows(v.r)) {
      err = pg_err(d, v.r);
      return -1;
    }
    if (PQntuples(v.r) == 1) {
      JVal lines;
      std::string jerr;
      if (json_parse(col_str(v.r, 0, 0), lines, jerr) && lines.t == J_ARR) {
        for (auto& x : lines.arr) {
          int64_t n;
          if (json_int(x, n)) {
            in.accepted_lines.push_back((int)n);
          }
        }
      }
      if (!PQgetisnull(v.r, 0, 1)) {
        in.review_verdict = col_str(v.r, 0, 1);
        in.review_score = (int)col_i64(v.r, 0, 2, 0);
      }
      in.review_note = col_str(v.r, 0, 3);
      in.reviewer = col_str(v.r, 0, 4);
    }
  }
  return 1;
}

bool db_record_review(Db& d, const Claim& c, const JudgeOut& o,
                      const std::string& version, std::string& err) {
  if (!exec_simple(d, "BEGIN", err)) {
    return false;
  }
  std::string sid = std::to_string(c.id);
  PgRes u(q(d,
            "UPDATE submissions SET status = 'review' "
            " WHERE id = $1 AND status = 'judging'",
            {sid.c_str()}));
  if (!ok_cmd(u.r)) {
    err = pg_err(d, u.r);
    std::string e2;
    exec_simple(d, "ROLLBACK", e2);
    return false;
  }
  PgRes r(q(d,
            "INSERT INTO proof_reports (submission_id, report, engine_version) "
            "VALUES ($1, $2::jsonb, $3)",
            {sid.c_str(), o.details.c_str(), version.c_str()}));
  if (!ok_cmd(r.r)) {
    err = pg_err(d, r.r);
    std::string e2;
    exec_simple(d, "ROLLBACK", e2);
    return false;
  }
  return exec_simple(d, "COMMIT", err);
}

bool db_record(Db& d, const Claim& c, const JudgeOut& o,
               const std::string& host, const std::string& version,
               std::string& err) {
  if (!exec_simple(d, "BEGIN", err)) {
    return false;
  }
  std::string sid = std::to_string(c.id);
  if (!o.ast.empty()) {
    PgRes r(q(d, "UPDATE submissions SET ast_canonical = $2 WHERE id = $1",
              {sid.c_str(), o.ast.c_str()}));
    if (!ok_cmd(r.r)) {
      err = pg_err(d, r.r);
      std::string e2;
      exec_simple(d, "ROLLBACK", e2);
      return false;
    }
  }
  std::string attempt = std::to_string(c.latest_attempt + 1);
  std::string score = std::to_string(o.score);
  std::string trials = std::to_string(o.sz_trials);
  std::string cpu = std::to_string(std::min<int64_t>(o.cpu_us, 2000000000));
  PgRes r(q(d,
            "INSERT INTO verdicts (submission_id, attempt, verdict, score, "
            "                      details, sz_trials, cpu_time_us, "
            "                      judge_host, engine_version) "
            "VALUES ($1, $2, $3::verdict_code, $4, $5::jsonb, $6, $7, $8, $9)",
            {sid.c_str(), attempt.c_str(), o.verdict.c_str(), score.c_str(),
             o.details.c_str(), o.sz_trials < 0 ? nullptr : trials.c_str(),
             cpu.c_str(), host.c_str(), version.c_str()}));
  if (!ok_cmd(r.r)) {
    err = pg_err(d, r.r);
    std::string e2;
    exec_simple(d, "ROLLBACK", e2);
    return false;
  }
  return exec_simple(d, "COMMIT", err);
}

bool db_plag_candidates(Db& d, const Claim& c, int window,
                        std::vector<std::pair<int64_t, std::string>>& out,
                        std::string& err) {
  out.clear();
  std::string kid = std::to_string(c.checkpoint_id);
  std::string sid = std::to_string(c.id);
  std::string uid = std::to_string(c.user_id);
  std::string cid = std::to_string(c.contest_id);
  std::string lim = std::to_string(window);
  PgRes r(q(d,
            "SELECT id, ast_canonical FROM submissions "
            " WHERE checkpoint_id = $1 AND id <> $2 AND user_id <> $3 "
            "   AND ast_canonical IS NOT NULL "
            "   AND contest_id IS NOT DISTINCT FROM $4::bigint "
            " ORDER BY id DESC LIMIT $5",
            {kid.c_str(), sid.c_str(), uid.c_str(),
             c.contest_id < 0 ? nullptr : cid.c_str(), lim.c_str()}));
  if (!ok_rows(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  for (int i = 0; i < PQntuples(r.r); i++) {
    out.emplace_back(col_i64(r.r, i, 0, 0), col_str(r.r, i, 1));
  }
  return true;
}

bool db_plag_insert(Db& d, int64_t problem_id, int64_t a, int64_t b, int dist,
                    double sim, std::string& err) {
  if (a > b) {
    std::swap(a, b);
  }
  char simbuf[32];
  snprintf(simbuf, sizeof simbuf, "%.4f", sim);
  std::string pid = std::to_string(problem_id);
  std::string sa = std::to_string(a);
  std::string sb = std::to_string(b);
  std::string ds = std::to_string(dist);
  PgRes r(q(d,
            "INSERT INTO plagiarism_reports (problem_id, submission_a, "
            "                                submission_b, tree_edit_distance, "
            "                                similarity) "
            "VALUES ($1, $2, $3, $4, $5) "
            "ON CONFLICT (submission_a, submission_b) DO NOTHING",
            {pid.c_str(), sa.c_str(), sb.c_str(), ds.c_str(), simbuf}));
  if (!ok_cmd(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  return true;
}

bool db_recover(Db& d, std::vector<int64_t>& ids, std::string& err) {
  ids.clear();
  {
    PgRes r(PQexec(
        d.c,
        "UPDATE submissions SET status = 'queued' WHERE status = 'judging'"));
    if (!ok_cmd(r.r)) {
      err = pg_err(d, r.r);
      return false;
    }
  }
  PgRes r(PQexec(d.c,
                 "SELECT id FROM submissions "
                 " WHERE status = 'queued' ORDER BY id"));
  if (!ok_rows(r.r)) {
    err = pg_err(d, r.r);
    return false;
  }
  for (int i = 0; i < PQntuples(r.r); i++) {
    ids.push_back(col_i64(r.r, i, 0, 0));
  }
  return true;
}

static std::string fmt_double(double v) {
  char b[40];
  snprintf(b, sizeof b, "%.17g", v);
  return b;
}

int db_apply_ratings(Db& d, int64_t contest_id, const RatingCfg& cfg,
                     int& players, std::string& msg) {
  players = 0;
  std::string cid = std::to_string(contest_id), e2;
  if (!exec_simple(d, "BEGIN", msg)) {
    return -1;
  }
  auto rollback = [&](int rc) {
    exec_simple(d, "ROLLBACK", e2);
    return rc;
  };
  {
    PgRes r(q(d,
              "SELECT is_rated, ratings_applied_at IS NOT NULL, "
              "       ends_at <= now() "
              "  FROM contests WHERE id = $1 FOR UPDATE",
              {cid.c_str()}));
    if (!ok_rows(r.r)) {
      msg = pg_err(d, r.r);
      return rollback(-1);
    }
    if (PQntuples(r.r) == 0) {
      msg = "contest not found";
      return rollback(0);
    }
    if (col_str(r.r, 0, 0) != "t") {
      msg = "contest is unrated";
      return rollback(0);
    }
    if (col_str(r.r, 0, 1) == "t") {
      msg = "ratings already applied";
      return rollback(0);
    }
    if (col_str(r.r, 0, 2) != "t") {
      msg = "contest has not ended";
      return rollback(0);
    }
  }
  std::vector<RPlayer> ps;
  {
    PgRes r(q(d,
              "SELECT r.user_id, r.rank, u.rating, u.rating_mu, u.rating_sigma "
              "  FROM contest_results r JOIN users u ON u.id = r.user_id "
              " WHERE r.contest_id = $1 ORDER BY r.rank, r.user_id",
              {cid.c_str()}));
    if (!ok_rows(r.r)) {
      msg = pg_err(d, r.r);
      return rollback(-1);
    }
    for (int i = 0; i < PQntuples(r.r); i++) {
      RPlayer p;
      p.user_id = col_i64(r.r, i, 0, 0);
      p.rank = (int)col_i64(r.r, i, 1, 1);
      p.rating = (int)col_i64(r.r, i, 2, 1500);
      p.mu = strtod(PQgetvalue(r.r, i, 3), nullptr);
      p.sig = strtod(PQgetvalue(r.r, i, 4), nullptr);
      ps.push_back(p);
    }
  }
  if (ps.empty()) {
    msg = "contest has no final standings";
    return rollback(0);
  }
  std::vector<RResult> rs = elo_mmr_round(ps, cfg);
  for (auto& x : rs) {
    std::string uid = std::to_string(x.user_id);
    std::string rank = std::to_string(x.rank);
    std::string old_rating = std::to_string(x.old_rating);
    std::string new_rating = std::to_string(x.new_rating);
    std::string old_mu = fmt_double(x.old_mu);
    std::string old_sig = fmt_double(x.old_sig);
    std::string new_mu = fmt_double(x.new_mu);
    std::string new_sig = fmt_double(x.new_sig);
    std::string perf = fmt_double(x.perf);
    PgRes r(q(d,
              "INSERT INTO rating_changes (contest_id, user_id, rank, "
              "                            old_rating, new_rating, "
              "                            old_mu, old_sigma, new_mu, "
              "                            new_sigma, performance) "
              "VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)",
              {cid.c_str(), uid.c_str(), rank.c_str(), old_rating.c_str(),
               new_rating.c_str(), old_mu.c_str(), old_sig.c_str(),
               new_mu.c_str(), new_sig.c_str(), perf.c_str()}));
    if (!ok_cmd(r.r)) {
      msg = pg_err(d, r.r);
      return rollback(-1);
    }
  }
  {
    PgRes r(q(d, "UPDATE contests SET ratings_applied_at = now() WHERE id = $1",
              {cid.c_str()}));
    if (!ok_cmd(r.r)) {
      msg = pg_err(d, r.r);
      return rollback(-1);
    }
  }
  if (!exec_simple(d, "COMMIT", msg)) {
    return -1;
  }
  players = (int)ps.size();
  return 1;
}

}  // namespace hm
