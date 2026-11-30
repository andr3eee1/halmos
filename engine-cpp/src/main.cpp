// halmosd: the halmos.gg judge daemon and its operator CLI.
//
// halmosd
//     Run the daemon (env: DATABASE_URL, REDIS_URL, ...).
// halmosd --health | --version
//     Exit 0 iff Postgres and Redis answer | print the engine version.
// halmosd solvers
//     List the compiled master solvers.
// halmosd solve KEY PARAMS
//     Run a master solver: solve modular_tower '{"a":7,"b":12,"p":1009}'.
// halmosd seed KEY USER PROBLEM VERSION
//     Derive an instance seed (hex).
// halmosd instantiate SCHEMA SEEDHEX
//     Expand a seed into parameters.
// halmosd check MASTER CANDIDATE [VARS] [PARAMS]
//     Judge an expression offline.
// halmosd parse EXPR
//     Print the surface tree of an expression.
// halmosd parse-proof < PROOF
//     Print the proof graph of a typed proof read from stdin, as JSON.
// halmosd check-proof SPEC [MILESTONES] < PROOF
//     Check a typed proof read from stdin and print the verdict and report.
// halmosd infer-spec < STATEMENT
//     Print the proof spec read from a statement, or why there is none.
// halmosd rules
//     Print the built-in grading rules as JSON.
// halmosd ted TREE_A TREE_B
//     Zhang-Shasha distance of two S-expressions.
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>
#include <vector>

#include "db.h"
#include "equiv.h"
#include "expr.h"
#include "judge.h"
#include "params.h"
#include "proof_infer.h"
#include "proof_parse.h"
#include "queue.h"
#include "reader.h"
#include "rules.h"
#include "sha256.h"
#include "solvers.h"
#include "ted.h"

using namespace hm;

static const char* ENGINE_VERSION = "halmosd/" HALMOS_VERSION;

struct Cfg {
  std::string db_url, redis_url;
  std::string judge_q, judge_proc, rating_q, rating_proc, events;
  // "Try the judge" (problem editor): trial jobs in, replies out.
  std::string trial_q, trial_proc, trial_reply;
  int workers, trials, plag_min_nodes, plag_window;
  double plag_sim;
  RatingCfg rating;
  ReaderCfg reader;  // READER_URL; empty = no reader
  std::string host;
};

static std::atomic<bool> g_stop{false};
static std::mutex g_log_mu;

static void on_signal(int) {
  g_stop = true;
}

static void logj(const char* level, const char* fmt, ...) {
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  char ts[32];
  time_t t = time(nullptr);
  tm g;
  gmtime_r(&t, &g);
  strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &g);
  std::lock_guard<std::mutex> lk(g_log_mu);
  fprintf(stderr, "{\"ts\":\"%s\",\"level\":\"%s\",\"msg\":%s}\n", ts, level,
          json_quote(msg).c_str());
  fflush(stderr);
}

static std::string env_s(const char* k, const char* def) {
  const char* v = getenv(k);
  return v && *v ? v : def;
}

static int env_i(const char* k, int def, int lo, int hi) {
  const char* v = getenv(k);
  if (!v || !*v) {
    return def;
  }
  int x = atoi(v);
  return x < lo ? lo : (x > hi ? hi : x);
}

static double env_d(const char* k, double def) {
  const char* v = getenv(k);
  return v && *v ? atof(v) : def;
}

static Cfg load_cfg() {
  Cfg c;
  c.db_url = env_s("DATABASE_URL", "");
  c.redis_url = env_s("REDIS_URL", "redis://127.0.0.1:6379/0");
  c.judge_q = env_s("JUDGE_QUEUE_KEY", "halmos:judge:queue");
  c.judge_proc = c.judge_q + ":processing";
  c.trial_q = env_s("TRIAL_QUEUE_KEY", "halmos:judge:trial");
  c.trial_proc = c.trial_q + ":processing";
  c.trial_reply = c.trial_q + ":reply:";
  c.rating_q = env_s("RATING_QUEUE_KEY", "halmos:rating:queue");
  c.rating_proc = c.rating_q + ":processing";
  c.events = env_s("EVENTS_CHANNEL", "halmos:events");
  c.workers = env_i("HALMOSD_WORKERS", 3, 1, 64);
  c.trials = env_i("HALMOSD_SZ_TRIALS", 24, 4, 256);
  c.plag_min_nodes = env_i("HALMOSD_PLAG_MIN_NODES", 15, 1, TREE_MAX_NODES);
  c.plag_window = env_i("HALMOSD_PLAG_WINDOW", 300, 0, 5000);
  c.plag_sim = env_d("HALMOSD_PLAG_SIMILARITY", 0.9);
  c.rating.beta = env_d("HALMOSD_ELO_BETA", 200.0);
  c.rating.sig_limit = env_d("HALMOSD_ELO_SIG_LIMIT", 80.0);
  c.reader.url = env_s("READER_URL", "");
  c.reader.timeout_ms = env_i("READER_TIMEOUT_MS", 20000, 1000, 120000);
  char h[256] = {0};
  if (gethostname(h, sizeof h - 1) != 0 || !*h) {
    strcpy(h, "halmosd");
  }
  c.host = h;
  return c;
}

static void nap(int ms) {
  for (int t = 0; t < ms && !g_stop; t += 100) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

// Connects (or reconnects) both clients with capped exponential backoff.
static bool ensure_clients(Db& db, Rq& rq, const Cfg& c, const char* who) {
  int backoff = 500;
  while (!g_stop) {
    std::string e1, e2;
    bool okd = db.c ? db_ensure(db, e1) : db_connect(db, c.db_url, e1);
    bool okr = rq.c ? rq_ensure(rq, e2) : rq_connect(rq, c.redis_url, e2);
    if (okd && okr) {
      return true;
    }
    if (!okd) {
      logj("warn", "%s: postgres unavailable: %s", who, e1.c_str());
    }
    if (!okr) {
      logj("warn", "%s: redis unavailable: %s", who, e2.c_str());
    }
    nap(backoff);
    backoff = backoff * 2 > 30000 ? 30000 : backoff * 2;
  }
  return false;
}

static uint64_t sample_seed(int64_t id, int attempt) {
  std::string m =
      "halmos:sz:" + std::to_string(id) + ":" + std::to_string(attempt);
  uint8_t h[32];
  sha256(m.data(), m.size(), h);
  uint64_t s = 0;
  for (int i = 0; i < 8; i++) {
    s = s << 8 | h[i];
  }
  return s;
}

static void plagiarism_scan(Db& db, const Cfg& c, const Claim& cl,
                            const std::string& ast) {
  if (c.plag_window <= 0 || cl.kind != SUB_CHECKPOINT || ast.empty()) {
    return;
  }
  Tree mine;
  std::string err;
  if (!tree_from_sexpr(ast, mine, err) || tree_size(mine) < c.plag_min_nodes) {
    return;
  }
  std::vector<std::pair<int64_t, std::string>> others;
  if (!db_plag_candidates(db, cl, c.plag_window, others, err)) {
    logj("warn", "plagiarism candidates for %lld: %s", (long long)cl.id,
         err.c_str());
    return;
  }
  int flagged = 0;
  for (auto& o : others) {
    Tree t;
    if (!tree_from_sexpr(o.second, t, err) || tree_size(t) < c.plag_min_nodes) {
      continue;
    }
    int d = ted_distance(mine, t);
    double sim = ted_similarity(d, tree_size(mine), tree_size(t));
    if (sim < c.plag_sim) {
      continue;
    }
    if (!db_plag_insert(db, cl.problem_id, cl.id, o.first, d, sim, err)) {
      logj("warn", "plagiarism insert: %s", err.c_str());
    } else {
      flagged++;
    }
  }
  if (flagged) {
    logj("info",
         "submission %lld: %d plagiarism report(s) at similarity >= %.2f",
         (long long)cl.id, flagged, c.plag_sim);
  }
}

// 1 = done (judged or nothing to do), -1 = transient failure, job should be
// retried.
static int process(Db& db, Rq& rq, const Cfg& c, int64_t id) {
  Claim cl;
  std::string err;
  int rc = db_claim(db, id, cl, err);
  if (rc < 0) {
    logj("error", "claim %lld: %s", (long long)id, err.c_str());
    return -1;
  }
  if (rc == 0) {
    return 1;
  }
  JudgeIn in;
  JudgeOut out;
  rc = db_load(db, cl, in, err);
  if (rc < 0) {
    logj("error", "load %lld: %s", (long long)id, err.c_str());
    std::string e2;
    if (!db_release(db, id, e2)) {
      logj("error", "release %lld: %s", (long long)id, e2.c_str());
    }
    return -1;
  }
  if (rc == 0) {
    out.verdict = "judge_error";
    out.score = 0;
    out.details = "{\"error\":" + json_quote(err) + "}";
  } else {
    in.sample_seed = sample_seed(cl.id, cl.latest_attempt + 1);
    in.trials = c.trials;
    if (!c.reader.url.empty()) {
      ReaderCfg rc2 = c.reader;
      in.reader = [rc2](const std::string& s, int variant) {
        return reader_translate(rc2, s, variant);
      };
    }
    out = judge_run(in);
  }
  bool recorded = out.review
                      ? db_record_review(db, cl, out, ENGINE_VERSION, err)
                      : db_record(db, cl, out, c.host, ENGINE_VERSION, err);
  if (!recorded) {
    logj("error", "record result for %lld: %s", (long long)id, err.c_str());
    std::string e2;
    if (!db_release(db, id, e2)) {
      logj("error", "release %lld: %s", (long long)id, e2.c_str());
    }
    return -1;
  }
  if (out.review) {
    logj("info", "submission %lld: sent to review (%lld us)", (long long)id,
         (long long)out.cpu_us);
  } else {
    logj("info", "submission %lld attempt %d: %s %d/7 (%lld us)", (long long)id,
         cl.latest_attempt + 1, out.verdict.c_str(), out.score,
         (long long)out.cpu_us);
  }
  plagiarism_scan(db, c, cl, out.ast);
  std::string ev =
      "{\"type\":\"verdict\",\"submission_id\":" + std::to_string(cl.id) +
      ",\"user_id\":" + std::to_string(cl.user_id) +
      ",\"problem_id\":" + std::to_string(cl.problem_id) + ",\"contest_id\":" +
      (cl.contest_id < 0 ? std::string("null")
                         : std::to_string(cl.contest_id)) +
      ",\"checkpoint_id\":" +
      (cl.checkpoint_id < 0 ? std::string("null")
                            : std::to_string(cl.checkpoint_id)) +
      ",\"attempt\":" +
      std::to_string(cl.latest_attempt + (out.review ? 0 : 1)) +
      ",\"status\":" + (out.review ? "\"review\"" : "\"judged\"") +
      ",\"verdict\":" + (out.review ? "null" : json_quote(out.verdict)) +
      ",\"score\":" + (out.review ? "null" : std::to_string(out.score)) + "}";
  if (!rq_publish(rq, c.events, ev, err)) {
    logj("warn", "publish verdict event: %s", err.c_str());
  }
  return 1;
}

static bool parse_id(const std::string& s, int64_t& id) {
  if (s.empty() || s.size() > 19) {
    return false;
  }
  for (char ch : s) {
    if (ch < '0' || ch > '9') {
      return false;
    }
  }
  id = strtoll(s.c_str(), nullptr, 10);
  return id > 0;
}

// Shared loop: reliable-pop ids from `q`, run `job`, then acknowledge.
template <typename F>
static void queue_loop(const Cfg& c, const std::string& q,
                       const std::string& proc, const char* who, F job) {
  Db db;
  Rq rq;
  while (!g_stop) {
    if (!ensure_clients(db, rq, c, who)) {
      break;
    }
    std::string item, err;
    int r = rq_blmove(rq, q, proc, 2, item, err);
    if (r < 0) {
      logj("warn", "%s: BLMOVE %s: %s", who, q.c_str(), err.c_str());
      rq_close(rq);
      nap(1000);
      continue;
    }
    if (r == 0) {
      continue;
    }
    int64_t id;
    int rc = 1;
    if (!parse_id(item, id)) {
      logj("warn", "%s: dropping malformed job '%s'", who, item.c_str());
    } else {
      rc = job(db, rq, id);
    }
    if (rc < 0) {
      // Transient failure: requeue for another attempt after a short pause.
      if (!rq_lpush(rq, q, item, err)) {
        logj("error", "%s: requeue %s: %s", who, item.c_str(), err.c_str());
      }
      db_close(db);
      nap(1000);
    }
    if (!rq_lrem(rq, proc, item, err)) {
      logj("warn", "%s: ack %s: %s", who, item.c_str(), err.c_str());
    }
  }
  db_close(db);
  rq_close(rq);
}

// "Try the judge": a proof checked as a submission to the problem would
// be, from what the setter has in the editor, and nothing stored. The job
// is JSON: {"id", "proof_spec" (object or null: read the statement),
// "statement", "scoring", "max_step", "milestones", "text"}; the reply,
// {"review", "verdict", "score", "report"}, goes to trial_reply + id for a
// minute.
static void trial_job(Rq& rq, const Cfg& c, const std::string& item) {
  JVal v;
  std::string err;
  if (item.size() > 200000 || !json_parse(item, v, err) || v.t != J_OBJ) {
    logj("warn", "trial: dropping malformed job");
    return;
  }
  const JVal* id = json_get(v, "id");
  if (!id || id->t != J_STR || id->s.empty() || id->s.size() > 64) {
    logj("warn", "trial: job without an id");
    return;
  }
  for (char ch : id->s) {
    if (!isalnum((unsigned char)ch) && ch != '-') {
      logj("warn", "trial: bad id");
      return;
    }
  }
  JudgeIn in;
  in.kind = SUB_PROOF;
  in.params_json = "{}";
  const JVal* spec = json_get(v, "proof_spec");
  if (spec && spec->t == J_OBJ) {
    in.proof_spec_json = json_dump(*spec);
  }
  const JVal* st = json_get(v, "statement");
  in.statement = st && st->t == J_STR ? st->s : "";
  const JVal* sc = json_get(v, "scoring");
  in.proof_strict = sc && sc->t == J_STR && sc->s == "strict";
  const JVal* ms = json_get(v, "max_step");
  int64_t msv;
  if (ms && json_int(*ms, msv) && msv >= 0 && msv <= 1000) {
    in.proof_max_step = (int)msv;
  }
  if (const JVal* arr = json_get(v, "milestones")) {
    for (auto& m : arr->arr) {
      const JVal* o = json_get(m, "ordinal");
      const JVal* r = json_get(m, "relation");
      const JVal* p = json_get(m, "points");
      int64_t ov, pv;
      if (o && r && p && r->t == J_STR && json_int(*o, ov) &&
          json_int(*p, pv)) {
        in.milestones.push_back({(int)ov, r->s, (int)pv});
      }
    }
  }
  const JVal* text = json_get(v, "text");
  in.payload = text && text->t == J_STR ? text->s : "";
  in.sample_seed = 0x68616c6d6f73ULL;
  if (!c.reader.url.empty()) {
    ReaderCfg rc = c.reader;
    in.reader = [rc](const std::string& s, int variant) {
      return reader_translate(rc, s, variant);
    };
  }
  JudgeOut o = judge_run(in);
  std::string reply =
      std::string("{\"review\":") + (o.review ? "true" : "false") +
      ",\"verdict\":" + (o.review ? "null" : json_quote(o.verdict)) +
      ",\"score\":" + std::to_string(o.review ? 0 : o.score) +
      ",\"report\":" + (o.details.empty() ? "{}" : o.details) + "}";
  std::string key = c.trial_reply + id->s;
  if (!rq_lpush(rq, key, reply, err) || !rq_expire(rq, key, 60, err)) {
    logj("warn", "trial: reply: %s", err.c_str());
  }
}

static void trial_loop(const Cfg& c) {
  Rq rq;
  std::string err;
  while (!g_stop) {
    bool up = rq.c ? rq_ensure(rq, err) : rq_connect(rq, c.redis_url, err);
    if (!up) {
      nap(1000);
      continue;
    }
    std::string item;
    int r = rq_blmove(rq, c.trial_q, c.trial_proc, 2, item, err);
    if (r < 0) {
      logj("warn", "trial: BLMOVE: %s", err.c_str());
      rq_close(rq);
      nap(1000);
      continue;
    }
    if (r == 0) {
      continue;
    }
    trial_job(rq, c, item);
    if (!rq_lrem(rq, c.trial_proc, item, err)) {
      logj("warn", "trial: ack: %s", err.c_str());
    }
  }
  rq_close(rq);
}

static int rating_job(Db& db, Rq& rq, const Cfg& c, int64_t contest_id) {
  int players = 0;
  std::string msg;
  int rc = db_apply_ratings(db, contest_id, c.rating, players, msg);
  if (rc < 0) {
    logj("error", "ratings for contest %lld: %s", (long long)contest_id,
         msg.c_str());
    return -1;
  }
  if (rc == 0) {
    logj("info", "ratings for contest %lld skipped: %s", (long long)contest_id,
         msg.c_str());
    return 1;
  }
  logj("info", "ratings for contest %lld applied to %d players",
       (long long)contest_id, players);
  std::string ev = "{\"type\":\"ratings\",\"contest_id\":" +
                   std::to_string(contest_id) +
                   ",\"players\":" + std::to_string(players) + "}",
              err;
  if (!rq_publish(rq, c.events, ev, err)) {
    logj("warn", "publish ratings event: %s", err.c_str());
  }
  return 1;
}

static int run_daemon() {
  Cfg c = load_cfg();
  if (c.db_url.empty()) {
    logj("error", "DATABASE_URL is not set");
    return 2;
  }
  if (c.rating.beta <= c.rating.sig_limit) {
    logj("error", "HALMOSD_ELO_BETA must exceed HALMOSD_ELO_SIG_LIMIT");
    return 2;
  }
  signal(SIGTERM, on_signal);
  signal(SIGINT, on_signal);
  signal(SIGPIPE, SIG_IGN);
  logj("info", "%s starting on %s with %d judge worker(s)", ENGINE_VERSION,
       c.host.c_str(), c.workers);
  if (!c.reader.url.empty()) {
    logj("info", "proof reader at %s (docs/proof-reader.md)",
         c.reader.url.c_str());
  }
  {
    // Recovery: requeue jobs a previous process left in flight, then reconcile
    // with the database so nothing queued in Postgres is missing from Redis.
    // Assumes a single judge-worker container per deployment.
    Db db;
    Rq rq;
    if (!ensure_clients(db, rq, c, "recovery")) {
      return 0;
    }
    std::string err;
    long a = rq_drain(rq, c.judge_proc, c.judge_q, err);
    long b = rq_drain(rq, c.rating_proc, c.rating_q, err);
    std::vector<int64_t> ids;
    if (!db_recover(db, ids, err)) {
      logj("error", "recovery scan: %s", err.c_str());
    }
    for (int64_t id : ids) {
      if (!rq_lpush(rq, c.judge_q, std::to_string(id), err)) {
        logj("error", "recovery enqueue: %s", err.c_str());
      }
    }
    logj("info",
         "recovery: %ld judge and %ld rating job(s) resumed, "
         "%zu queued submission(s) re-enqueued",
         a < 0 ? 0 : a, b < 0 ? 0 : b, ids.size());
    db_close(db);
    rq_close(rq);
  }
  std::vector<std::thread> ts;
  for (int i = 0; i < c.workers; i++) {
    ts.emplace_back([&c, i] {
      std::string who = "judge-" + std::to_string(i);
      queue_loop(c, c.judge_q, c.judge_proc, who.c_str(),
                 [&c](Db& db, Rq& rq, int64_t id) {
                   return process(db, rq, c, id);
                 });
    });
  }
  ts.emplace_back([&c] {
    trial_loop(c);
  });
  ts.emplace_back([&c] {
    queue_loop(c, c.rating_q, c.rating_proc, "rating",
               [&c](Db& db, Rq& rq, int64_t id) {
                 return rating_job(db, rq, c, id);
               });
  });
  for (auto& t : ts) {
    t.join();
  }
  logj("info", "%s stopped", ENGINE_VERSION);
  return 0;
}

static int run_health() {
  Cfg c = load_cfg();
  setenv("PGCONNECT_TIMEOUT", "3", 0);
  Db db;
  Rq rq;
  std::string err;
  if (c.db_url.empty()) {
    fprintf(stderr, "DATABASE_URL is not set\n");
    return 1;
  }
  if (!db_connect(db, c.db_url, err) || !db_ping(db, err)) {
    fprintf(stderr, "postgres: %s\n", err.c_str());
    return 1;
  }
  db_close(db);
  if (!rq_connect(rq, c.redis_url, err) || !rq_ping(rq, err)) {
    fprintf(stderr, "redis: %s\n", err.c_str());
    return 1;
  }
  rq_close(rq);
  return 0;
}

static int usage() {
  fprintf(stderr,
          "usage: halmosd [--health | --version]\n"
          "       halmosd solvers\n"
          "       halmosd solve KEY PARAMS_JSON\n"
          "       halmosd seed KEY USER_ID PROBLEM_ID TEMPLATE_VERSION\n"
          "       halmosd instantiate PARAM_SCHEMA_JSON SEED_HEX\n"
          "       halmosd check MASTER CANDIDATE [VAR,VAR...] [PARAMS_JSON]\n"
          "       halmosd parse EXPR\n"
          "       halmosd parse-proof < PROOF\n"
          "       halmosd check-proof SPEC_JSON [MILESTONES_JSON] < PROOF\n"
          "       halmosd infer-spec < STATEMENT\n"
          "       halmosd rules\n"
          "       halmosd ted TREE_A TREE_B\n");
  return 2;
}

static std::vector<std::string> split_csv(const std::string& s) {
  std::vector<std::string> v;
  size_t b = 0;
  while (b <= s.size()) {
    size_t e = s.find(',', b);
    if (e == std::string::npos) {
      e = s.size();
    }
    if (e > b) {
      v.push_back(s.substr(b, e - b));
    }
    b = e + 1;
  }
  return v;
}

int main(int argc, char** argv) {
  if (argc == 1) {
    return run_daemon();
  }
  std::string cmd = argv[1];
  std::string err;
  if (cmd == "--health") {
    return run_health();
  }
  if (cmd == "--version") {
    printf("%s\n", ENGINE_VERSION);
    return 0;
  }
  if (cmd == "solvers") {
    int n;
    const SolverDef* t = solver_table(n);
    for (int i = 0; i < n; i++) {
      printf("%-20s %s\n", t[i].key, t[i].summary);
    }
    return 0;
  }
  if (cmd == "solve" && argc == 4) {
    const SolverDef* s = solver_find(argv[2]);
    if (!s) {
      fprintf(stderr, "unknown solver '%s'\n", argv[2]);
      return 1;
    }
    JVal p;
    if (!json_parse(argv[3], p, err)) {
      fprintf(stderr, "params: %s\n", err.c_str());
      return 1;
    }
    SolveOut o = s->fn(p);
    if (!o.ok) {
      fprintf(stderr, "%s\n", o.err.c_str());
      return 1;
    }
    printf("%s\n", o.answer.c_str());
    return 0;
  }
  if (cmd == "seed" && argc == 6) {
    std::string seed =
        seed_derive(argv[2], strtoll(argv[3], nullptr, 10),
                    strtoll(argv[4], nullptr, 10), atoi(argv[5]));
    printf("%s\n",
           hex_encode((const uint8_t*)seed.data(), seed.size()).c_str());
    return 0;
  }
  if (cmd == "instantiate" && argc == 4) {
    JVal schema;
    std::string seed, out;
    if (!json_parse(argv[2], schema, err)) {
      fprintf(stderr, "schema: %s\n", err.c_str());
      return 1;
    }
    if (!hex_decode(argv[3], seed) || seed.size() != 32) {
      fprintf(stderr, "seed must be 64 hex characters\n");
      return 1;
    }
    if (!params_expand(schema, seed, out, err)) {
      fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    printf("%s\n", out.c_str());
    return 0;
  }
  if (cmd == "check" && argc >= 4 && argc <= 6) {
    JudgeIn in;
    in.kind = SUB_CHECKPOINT;
    in.master_expr = argv[2];
    in.payload = argv[3];
    if (argc >= 5) {
      in.variables = split_csv(argv[4]);
    }
    in.params_json = argc >= 6 ? argv[5] : "{}";
    in.sample_seed = 0x68616c6d6f73ULL;
    JudgeOut o = judge_run(in);
    printf("{\"verdict\":%s,\"score\":%d,\"details\":%s,\"ast\":%s}\n",
           json_quote(o.verdict).c_str(), o.score, o.details.c_str(),
           o.ast.empty() ? "null" : json_quote(o.ast).c_str());
    return o.verdict == "halmos" ? 0 : 1;
  }
  if (cmd == "parse" && argc == 3) {
    Expr e;
    ExprErr pe;
    if (!expr_parse(argv[2], e, pe)) {
      fprintf(stderr, "parse error at %d: %s\n", pe.pos, pe.msg.c_str());
      return 1;
    }
    printf("%s\n", expr_sexpr(e).c_str());
    return 0;
  }
  if (cmd == "parse-proof" && argc == 2) {
    std::string text;
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, stdin)) > 0) {
      text.append(buf, got);
    }
    ProofGraph g;
    bool ok = proof_parse(text, g);
    printf("%s\n", proof_graph_json(g).c_str());
    return ok ? 0 : 1;
  }
  if (cmd == "rules" && argc == 2) {
    printf("%s\n", rules_json().c_str());
    return 0;
  }
  if (cmd == "infer-spec" && argc == 2) {
    std::string text;
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, stdin)) > 0) {
      text.append(buf, got);
    }
    ProofSpec s;
    std::string why;
    if (!proof_spec_infer(text, s, why)) {
      fprintf(stderr, "%s\n", why.c_str());
      return 1;
    }
    printf("%s\n", proof_spec_json(s).c_str());
    return 0;
  }
  if (cmd == "check-proof" && (argc == 3 || argc == 4)) {
    // SPEC: {"variables", "hypotheses", "goal"} plus, for this command only,
    // "scoring" ("milestones" | "strict"), "max_step" and "params".
    // MILESTONES: [{"ordinal": 1, "relation": "...", "points": 2}, ...].
    ProofCheckIn pc;
    JVal spec;
    if (!proof_spec_from_json(argv[2], pc.spec, err) ||
        !json_parse(argv[2], spec, err)) {
      fprintf(stderr, "spec: %s\n", err.c_str());
      return 2;
    }
    const JVal* scoring = json_get(spec, "scoring");
    pc.spec.strict = scoring && scoring->t == J_STR && scoring->s == "strict";
    const JVal* max_step = json_get(spec, "max_step");
    int64_t ms;
    if (max_step && json_int(*max_step, ms)) {
      pc.spec.max_step = (int)ms;
    }
    const JVal* params = json_get(spec, "params");
    if (params && params->t == J_OBJ) {
      for (auto& kv : params->obj) {
        int64_t v;
        if (json_int(kv.second, v)) {
          pc.params.push_back({kv.first, v});
        }
      }
    }
    if (argc == 4) {
      JVal arr;
      if (!json_parse(argv[3], arr, err) || arr.t != J_ARR) {
        fprintf(stderr, "milestones: expected a JSON array\n");
        return 2;
      }
      for (auto& m : arr.arr) {
        const JVal* o = json_get(m, "ordinal");
        const JVal* r = json_get(m, "relation");
        const JVal* p = json_get(m, "points");
        int64_t ov, pv;
        if (!o || !r || !p || r->t != J_STR || !json_int(*o, ov) ||
            !json_int(*p, pv)) {
          fprintf(stderr, "milestones: need ordinal, relation, points\n");
          return 2;
        }
        pc.milestones.push_back({(int)ov, r->s, (int)pv});
      }
    }
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, stdin)) > 0) {
      pc.text.append(buf, got);
    }
    pc.seed = 0x68616c6d6f73ULL;
    const JVal* seed = json_get(spec, "seed");
    int64_t sv;
    if (seed && json_int(*seed, sv)) {
      pc.seed = (uint64_t)sv;
    }
    ReaderCfg rcfg;
    rcfg.url = env_s("READER_URL", "");
    if (!rcfg.url.empty()) {
      pc.reader = [rcfg](const std::string& s, int variant) {
        return reader_translate(rcfg, s, variant);
      };
    }
    ProofCheckOut o = proof_check(pc);
    printf("{\"review\":%s,\"verdict\":%s,\"score\":%d,\"report\":%s}\n",
           o.review ? "true" : "false",
           o.review ? "null" : json_quote(o.verdict).c_str(), o.score,
           o.report.c_str());
    return o.verdict == "halmos" ? 0 : 1;
  }
  if (cmd == "ted" && argc == 4) {
    Tree a, b;
    if (!tree_from_sexpr(argv[2], a, err) ||
        !tree_from_sexpr(argv[3], b, err)) {
      fprintf(stderr, "%s\n", err.c_str());
      return 1;
    }
    int d = ted_distance(a, b);
    printf("{\"distance\":%d,\"similarity\":%.4f,\"nodes\":[%d,%d]}\n", d,
           ted_similarity(d, tree_size(a), tree_size(b)), tree_size(a),
           tree_size(b));
    return 0;
  }
  return usage();
}
