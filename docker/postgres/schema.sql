-- =============================================================================
-- halmos.gg :: PostgreSQL 16 schema (baseline, Phase 1)
--
-- Runs once, as the database owner, from /docker-entrypoint-initdb.d on an
-- empty data directory. Role creation and grants live in roles.sh, which runs
-- after this file.
--
-- Invariants enforced here rather than in application code:
--   * A submission's instance belongs to the same user and problem.
--   * A checkpoint submission targets a checkpoint of the same problem.
--   * A contest submission targets a problem in that contest, by a registered
--     user, inside the contest window.
--   * Verdicts are append-only; the latest judge attempt is mirrored onto the
--     submission by trigger. HALMOS (accepted) is exactly 7/7.
--   * Rating changes are applied to users by trigger with an optimistic
--     check on the pre-contest rating, at most once per (contest, user).
-- =============================================================================

BEGIN;

CREATE EXTENSION IF NOT EXISTS citext;
-- Trigram indexes for searching users by handle or email.
CREATE EXTENSION IF NOT EXISTS pg_trgm;

-- -----------------------------------------------------------------------------
-- Enumerations
-- -----------------------------------------------------------------------------

CREATE TYPE user_role AS ENUM ('member', 'setter', 'admin');

-- 'black' = Halmos Black (B2C Pro).
CREATE TYPE subscription_tier AS ENUM ('free', 'black');

-- numeric    : parameter-seeded final answer verified by a compiled master solver
-- expression : closed-form answer verified by Schwartz-Zippel over F_p
-- proof      : free-form proof graded on the 0..7 scale
CREATE TYPE problem_kind AS ENUM ('numeric', 'expression', 'proof');

CREATE TYPE submission_kind AS ENUM ('answer', 'checkpoint', 'proof');

-- review: waiting for a person (a typed proof the engine could not settle, a
-- photo-only proof, or a proof problem without automatic checking).
CREATE TYPE submission_status AS ENUM ('queued', 'judging', 'judged', 'review');

-- 'halmos' is the accepted verdict (7/7, the Halmos tombstone).
CREATE TYPE verdict_code AS ENUM (
  'halmos',
  'partial',
  'wrong_answer',
  'parse_error',
  'time_limit',
  'plagiarism',
  'judge_error',
  -- Proofs (docs/proof-engine.md): every step verified but the goal never
  -- stated; a division by an expression that can be zero.
  'unproven_goal',
  'domain_error'
);

-- How a proof that breaks after reaching milestones is scored: keep the
-- milestone points, or zero on any error.
CREATE TYPE proof_scoring AS ENUM ('milestones', 'strict');

CREATE TYPE plagiarism_status AS ENUM ('flagged', 'confirmed', 'dismissed');

-- -----------------------------------------------------------------------------
-- Shared trigger functions
-- -----------------------------------------------------------------------------

CREATE FUNCTION touch_updated_at() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
  NEW.updated_at := now();
  RETURN NEW;
END
$$;

-- -----------------------------------------------------------------------------
-- Users
-- -----------------------------------------------------------------------------

-- Accounts are never hard-deleted (submissions and rating history reference
-- them with ON DELETE RESTRICT); account deletion is anonymization.
CREATE TABLE users (
  id                bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  handle            citext NOT NULL UNIQUE
                      CHECK (handle ~ '^[A-Za-z0-9_]{3,24}$'),
  email             citext NOT NULL UNIQUE
                      CHECK (char_length(email) <= 254 AND email ~ '^[^@\s]+@[^@\s]+\.[^@\s]+$'),
  password_hash     text NOT NULL
                      CHECK (password_hash LIKE '$argon2id$%'),
  display_name      text CHECK (char_length(display_name) <= 64),
  country_code      char(2) CHECK (country_code ~ '^[A-Z]{2}$'),
  role              user_role NOT NULL DEFAULT 'member',
  tier              subscription_tier NOT NULL DEFAULT 'free',
  -- Elo-MMR state: (mu, sigma) is the Bayesian skill estimate, `rating` is the
  -- integer shown on profiles and leaderboards, both written by halmosd.
  rating            integer NOT NULL DEFAULT 1500,
  rating_mu         double precision NOT NULL DEFAULT 1500,
  rating_sigma      double precision NOT NULL DEFAULT 350 CHECK (rating_sigma > 0),
  max_rating        integer NOT NULL DEFAULT 1500,
  rated_contests    integer NOT NULL DEFAULT 0 CHECK (rated_contests >= 0),
  email_verified_at timestamptz,
  banned_at         timestamptz,
  created_at        timestamptz NOT NULL DEFAULT now(),
  updated_at        timestamptz NOT NULL DEFAULT now(),
  CHECK (max_rating >= rating)
);

CREATE INDEX users_leaderboard_idx ON users (rating DESC, id)
  WHERE banned_at IS NULL AND rated_contests > 0;
-- Admin users: staff first, then newest; search by handle or email.
CREATE INDEX users_admin_order_idx ON users ((role <> 'member') DESC, created_at DESC);
CREATE INDEX users_handle_trgm_idx ON users USING gin ((handle::text) gin_trgm_ops);
CREATE INDEX users_email_trgm_idx ON users USING gin ((email::text) gin_trgm_ops);
CREATE INDEX users_created_idx ON users (created_at);

CREATE TRIGGER users_touch BEFORE UPDATE ON users
  FOR EACH ROW EXECUTE FUNCTION touch_updated_at();

-- -----------------------------------------------------------------------------
-- Problems
-- -----------------------------------------------------------------------------

-- param_schema declares the symbolic parameters a template is instantiated
-- with, keyed by parameter name, e.g.
--   {"a": {"type": "int",   "min": 2,    "max": 50},
--    "b": {"type": "int",   "min": 1,    "max": 1000},
--    "p": {"type": "prime", "min": 1000, "max": 100000}}
-- solver_key names the compiled master solver registered inside halmosd.
CREATE TABLE problems (
  id               bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  slug             citext NOT NULL UNIQUE
                     CHECK (slug ~ '^[a-z0-9]+(-[a-z0-9]+)*$' AND char_length(slug) <= 64),
  title            text NOT NULL CHECK (char_length(title) BETWEEN 1 AND 200),
  statement_typst  text NOT NULL,
  kind             problem_kind NOT NULL,
  difficulty       integer CHECK (difficulty BETWEEN 800 AND 4000),
  tags             text[] NOT NULL DEFAULT '{}',
  param_schema     jsonb NOT NULL DEFAULT '{}' CHECK (jsonb_typeof(param_schema) = 'object'),
  solver_key       text CHECK (solver_key ~ '^[a-z0-9_]{1,64}$'),
  template_version integer NOT NULL DEFAULT 1 CHECK (template_version > 0),
  time_limit_ms    integer NOT NULL DEFAULT 2000 CHECK (time_limit_ms BETWEEN 100 AND 30000),
  author_id        bigint REFERENCES users (id) ON DELETE SET NULL,
  is_public        boolean NOT NULL DEFAULT false,
  -- Automatic proof checking (proof problems only): {"variables": [...],
  -- "hypotheses": [...], "goal": "..."}; NULL = graded by a person.
  proof_spec       jsonb CHECK (proof_spec IS NULL OR (jsonb_typeof(proof_spec) = 'object'
                                AND coalesce(jsonb_typeof(proof_spec -> 'goal'), '') = 'string')),
  proof_scoring    proof_scoring NOT NULL DEFAULT 'milestones',
  -- Largest step (tree edit distance) accepted without review; 0 = no limit.
  proof_max_step   integer NOT NULL DEFAULT 40 CHECK (proof_max_step BETWEEN 0 AND 1000),
  created_at       timestamptz NOT NULL DEFAULT now(),
  updated_at       timestamptz NOT NULL DEFAULT now(),
  CHECK (kind <> 'numeric' OR solver_key IS NOT NULL),
  CONSTRAINT problems_proof_spec_kind_check CHECK (proof_spec IS NULL OR kind = 'proof')
);

CREATE INDEX problems_tags_idx ON problems USING gin (tags);
CREATE INDEX problems_public_difficulty_idx ON problems (difficulty, id) WHERE is_public;
CREATE INDEX problems_updated_idx ON problems (updated_at DESC);

CREATE TRIGGER problems_touch BEFORE UPDATE ON problems
  FOR EACH ROW EXECUTE FUNCTION touch_updated_at();

-- Intermediate checkpoints: closed-form expressions checked for equivalence
-- against master_expr by Schwartz-Zippel over F_p (p = 1e9+7). master_expr may
-- reference the problem's template parameters; `variables` lists the free
-- variables a contestant is allowed to use.
-- On proof problems the same rows are milestones: master_expr is an equation
-- and `points` is earned by a proof step that states it.
CREATE TABLE problem_checkpoints (
  id           bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  problem_id   bigint NOT NULL REFERENCES problems (id) ON DELETE CASCADE,
  ordinal      smallint NOT NULL CHECK (ordinal >= 1),
  label        text NOT NULL CHECK (char_length(label) BETWEEN 1 AND 80),
  prompt_typst text NOT NULL,
  master_expr  text NOT NULL CHECK (char_length(master_expr) BETWEEN 1 AND 4096),
  variables    text[] NOT NULL DEFAULT '{}',
  points       smallint NOT NULL CHECK (points BETWEEN 1 AND 7),
  UNIQUE (problem_id, ordinal),
  UNIQUE (id, problem_id)
);

-- Parameterized seeds. When user u first opens problem P the API derives
--   seed = HMAC-SHA256(SEED_HMAC_KEY, "halmos:v1:" || u || ":" || P || ":" || template_version)
-- and expands it into concrete parameters (a_u, b_u, p_u) per param_schema.
-- The key never touches the database; seed and params are persisted so the
-- judge and later audits see exactly what the contestant was shown.
CREATE TABLE problem_instances (
  id               bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  problem_id       bigint NOT NULL REFERENCES problems (id) ON DELETE RESTRICT,
  user_id          bigint NOT NULL REFERENCES users (id) ON DELETE RESTRICT,
  template_version integer NOT NULL CHECK (template_version > 0),
  seed             bytea NOT NULL CHECK (octet_length(seed) = 32),
  params           jsonb NOT NULL CHECK (jsonb_typeof(params) = 'object'),
  issued_at        timestamptz NOT NULL DEFAULT now(),
  UNIQUE (problem_id, user_id, template_version),
  UNIQUE (id, user_id, problem_id)
);

CREATE INDEX problem_instances_user_idx ON problem_instances (user_id);

-- -----------------------------------------------------------------------------
-- Contests
-- -----------------------------------------------------------------------------

CREATE TABLE contests (
  id                    bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  slug                  citext NOT NULL UNIQUE
                          CHECK (slug ~ '^[a-z0-9]+(-[a-z0-9]+)*$' AND char_length(slug) <= 64),
  title                 text NOT NULL CHECK (char_length(title) BETWEEN 1 AND 200),
  description_typst     text NOT NULL DEFAULT '',
  starts_at             timestamptz NOT NULL,
  ends_at               timestamptz NOT NULL,
  -- Scoreboard freeze: public standings stop updating at freeze_at.
  freeze_at             timestamptz,
  wrong_penalty_seconds integer NOT NULL DEFAULT 600 CHECK (wrong_penalty_seconds >= 0),
  is_rated              boolean NOT NULL DEFAULT true,
  is_published          boolean NOT NULL DEFAULT false,
  -- Set by halmosd in the same transaction that inserts rating_changes.
  ratings_applied_at    timestamptz,
  created_by            bigint REFERENCES users (id) ON DELETE SET NULL,
  created_at            timestamptz NOT NULL DEFAULT now(),
  updated_at            timestamptz NOT NULL DEFAULT now(),
  CHECK (ends_at > starts_at),
  CHECK (ends_at - starts_at <= interval '14 days'),
  CHECK (freeze_at IS NULL OR (freeze_at > starts_at AND freeze_at <= ends_at)),
  CHECK (ratings_applied_at IS NULL OR is_rated)
);

CREATE INDEX contests_schedule_idx ON contests (starts_at) WHERE is_published;

CREATE TRIGGER contests_touch BEFORE UPDATE ON contests
  FOR EACH ROW EXECUTE FUNCTION touch_updated_at();

CREATE TABLE contest_problems (
  contest_id bigint NOT NULL REFERENCES contests (id) ON DELETE CASCADE,
  problem_id bigint NOT NULL REFERENCES problems (id) ON DELETE RESTRICT,
  label      varchar(2) NOT NULL CHECK (label ~ '^[A-Z][0-9]?$'),
  -- Contest weight of the problem; a 7/7 verdict earns all of it.
  points     integer NOT NULL DEFAULT 7 CHECK (points > 0),
  PRIMARY KEY (contest_id, problem_id),
  UNIQUE (contest_id, label)
);

CREATE INDEX contest_problems_problem_idx ON contest_problems (problem_id);

CREATE TABLE contest_registrations (
  contest_id    bigint NOT NULL REFERENCES contests (id) ON DELETE CASCADE,
  user_id       bigint NOT NULL REFERENCES users (id) ON DELETE RESTRICT,
  registered_at timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (contest_id, user_id)
);

CREATE INDEX contest_registrations_user_idx ON contest_registrations (user_id);

-- -----------------------------------------------------------------------------
-- Submissions and verdicts
-- -----------------------------------------------------------------------------

CREATE TABLE submissions (
  id             bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  user_id        bigint NOT NULL REFERENCES users (id) ON DELETE RESTRICT,
  problem_id     bigint NOT NULL REFERENCES problems (id) ON DELETE RESTRICT,
  contest_id     bigint REFERENCES contests (id) ON DELETE RESTRICT,
  instance_id    bigint,
  checkpoint_id  bigint,
  kind           submission_kind NOT NULL,
  payload        text NOT NULL CHECK (char_length(payload) BETWEEN 1 AND 65536),
  -- Set by trigger from payload; used for exact-duplicate detection.
  payload_sha256 bytea NOT NULL CHECK (octet_length(payload_sha256) = 32),
  -- Canonical serialized AST written by halmosd; input to Zhang-Shasha.
  ast_canonical  text,
  status         submission_status NOT NULL DEFAULT 'queued',
  verdict        verdict_code,
  score          smallint CHECK (score BETWEEN 0 AND 7),
  latest_attempt smallint NOT NULL DEFAULT 0 CHECK (latest_attempt >= 0),
  created_at     timestamptz NOT NULL DEFAULT now(),
  judged_at      timestamptz,
  UNIQUE (id, problem_id),
  FOREIGN KEY (instance_id, user_id, problem_id)
    REFERENCES problem_instances (id, user_id, problem_id),
  FOREIGN KEY (checkpoint_id, problem_id)
    REFERENCES problem_checkpoints (id, problem_id),
  FOREIGN KEY (contest_id, problem_id)
    REFERENCES contest_problems (contest_id, problem_id),
  FOREIGN KEY (contest_id, user_id)
    REFERENCES contest_registrations (contest_id, user_id),
  CHECK (
    (kind = 'answer'     AND instance_id IS NOT NULL AND checkpoint_id IS NULL) OR
    (kind = 'checkpoint' AND instance_id IS NOT NULL AND checkpoint_id IS NOT NULL) OR
    (kind = 'proof'      AND checkpoint_id IS NULL)
  ),
  -- A rejudge moves status back to 'queued' while keeping the previous
  -- verdict visible until the new attempt lands.
  CHECK (status <> 'judged' OR verdict IS NOT NULL),
  CHECK ((verdict IS NULL) = (score IS NULL)),
  CHECK ((verdict IS NULL) = (judged_at IS NULL)),
  CHECK ((verdict IS NULL) = (latest_attempt = 0))
);

CREATE INDEX submissions_user_idx ON submissions (user_id, created_at DESC);
CREATE INDEX submissions_contest_idx ON submissions (contest_id, created_at) WHERE contest_id IS NOT NULL;
CREATE INDEX submissions_problem_verdict_idx ON submissions (problem_id, verdict);
CREATE INDEX submissions_payload_idx ON submissions (problem_id, payload_sha256);
-- Recovery sweep: re-enqueue anything not yet judged after a worker restart.
CREATE INDEX submissions_pending_idx ON submissions (id) WHERE status <> 'judged';
-- List pages at scale (scripts/bench/run.sh): solvers counted from the
-- index alone, the last day for the admin overview, and the admin filters
-- newest first.
CREATE INDEX submissions_solved_idx ON submissions (problem_id, kind, user_id)
  WHERE verdict = 'halmos';
CREATE INDEX submissions_user_solved_idx ON submissions (user_id, problem_id)
  WHERE verdict = 'halmos' AND kind = 'answer';
CREATE INDEX submissions_created_idx ON submissions (created_at) INCLUDE (verdict);
CREATE INDEX submissions_verdict_id_idx ON submissions (verdict, id);
CREATE INDEX submissions_kind_id_idx ON submissions (kind, id);

-- Photos attached to proof submissions (handwritten work from a phone). The
-- image bytes live on the API's upload volume under storage_key; the API
-- re-encodes every upload (orientation applied, metadata stripped).
CREATE TABLE submission_attachments (
  id            bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  submission_id bigint NOT NULL REFERENCES submissions (id) ON DELETE CASCADE,
  ordinal       smallint NOT NULL CHECK (ordinal BETWEEN 1 AND 6),
  content_type  text NOT NULL CHECK (content_type IN ('image/jpeg', 'image/png')),
  byte_size     integer NOT NULL CHECK (byte_size BETWEEN 1 AND 10485760),
  width         integer NOT NULL CHECK (width BETWEEN 1 AND 10000),
  height        integer NOT NULL CHECK (height BETWEEN 1 AND 10000),
  sha256        bytea NOT NULL CHECK (octet_length(sha256) = 32),
  storage_key   text NOT NULL UNIQUE CHECK (storage_key ~ '^[a-z0-9/._-]{1,200}$'),
  created_at    timestamptz NOT NULL DEFAULT now(),
  UNIQUE (submission_id, ordinal)
);

CREATE FUNCTION submissions_before_insert() RETURNS trigger
LANGUAGE plpgsql AS $$
DECLARE
  c record;
BEGIN
  NEW.payload_sha256 := sha256(convert_to(NEW.payload, 'UTF8'));

  IF NEW.contest_id IS NOT NULL THEN
    SELECT starts_at, ends_at, is_published INTO c FROM contests WHERE id = NEW.contest_id;
    IF NOT FOUND OR NOT c.is_published THEN
      RAISE EXCEPTION 'contest % is not open for submissions', NEW.contest_id
        USING ERRCODE = 'check_violation';
    END IF;
    IF NEW.created_at < c.starts_at OR NEW.created_at >= c.ends_at THEN
      RAISE EXCEPTION 'submission time % is outside contest % window [%, %)',
        NEW.created_at, NEW.contest_id, c.starts_at, c.ends_at
        USING ERRCODE = 'check_violation';
    END IF;
  END IF;

  RETURN NEW;
END
$$;

CREATE TRIGGER submissions_before_insert BEFORE INSERT ON submissions
  FOR EACH ROW EXECUTE FUNCTION submissions_before_insert();

-- Append-only judge results. Every judge run (including rejudges) is a new row
-- with attempt = previous attempt + 1.
CREATE TABLE verdicts (
  id             bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  submission_id  bigint NOT NULL REFERENCES submissions (id) ON DELETE CASCADE,
  attempt        smallint NOT NULL CHECK (attempt >= 1),
  verdict        verdict_code NOT NULL,
  score          smallint NOT NULL CHECK (score BETWEEN 0 AND 7),
  -- Evidence: parse error offsets, Schwartz-Zippel sample points, the
  -- distinguishing evaluation for a wrong expression, solver output digest.
  details        jsonb NOT NULL DEFAULT '{}' CHECK (jsonb_typeof(details) = 'object'),
  sz_trials      smallint CHECK (sz_trials >= 0),
  cpu_time_us    integer CHECK (cpu_time_us >= 0),
  judge_host     text NOT NULL CHECK (char_length(judge_host) BETWEEN 1 AND 128),
  engine_version text NOT NULL CHECK (char_length(engine_version) BETWEEN 1 AND 64),
  created_at     timestamptz NOT NULL DEFAULT now(),
  UNIQUE (submission_id, attempt),
  CHECK (
    (verdict = 'halmos'  AND score = 7) OR
    (verdict = 'partial' AND score BETWEEN 1 AND 6) OR
    (verdict NOT IN ('halmos', 'partial') AND score = 0)
  )
);

-- SECURITY DEFINER so the judge role can record a verdict without holding
-- UPDATE on the verdict columns of submissions.
CREATE FUNCTION verdicts_apply() RETURNS trigger
LANGUAGE plpgsql SECURITY DEFINER SET search_path = public, pg_temp AS $$
BEGIN
  UPDATE submissions
     SET status         = 'judged',
         verdict        = NEW.verdict,
         score          = NEW.score,
         judged_at      = NEW.created_at,
         latest_attempt = NEW.attempt
   WHERE id = NEW.submission_id
     AND latest_attempt < NEW.attempt;
  IF NOT FOUND THEN
    RAISE EXCEPTION 'stale verdict: attempt % for submission % is not newer than the recorded attempt',
      NEW.attempt, NEW.submission_id
      USING ERRCODE = 'check_violation';
  END IF;
  RETURN NULL;
END
$$;

CREATE TRIGGER verdicts_apply AFTER INSERT ON verdicts
  FOR EACH ROW EXECUTE FUNCTION verdicts_apply();

-- The engine's report for a proof it sent to review (status 'review'): every
-- step's status, the flagged lines and the milestones found. Judged proofs
-- keep their report in verdicts.details instead. Append-only; the latest row
-- is current.
CREATE TABLE proof_reports (
  id             bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  submission_id  bigint NOT NULL REFERENCES submissions (id) ON DELETE CASCADE,
  report         jsonb NOT NULL CHECK (jsonb_typeof(report) = 'object'),
  engine_version text NOT NULL CHECK (char_length(engine_version) BETWEEN 1 AND 64),
  created_at     timestamptz NOT NULL DEFAULT now()
);

CREATE INDEX proof_reports_submission_idx ON proof_reports (submission_id, id DESC);

-- Reviewer decisions on proofs, written by the API for staff. The judge
-- reads the latest one on every attempt: accepted_lines count as verified,
-- and a verdict replaces the engine's (verdicts are still written only by
-- the judge). Append-only.
CREATE TABLE proof_reviews (
  id             bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  submission_id  bigint NOT NULL REFERENCES submissions (id) ON DELETE CASCADE,
  reviewer_id    bigint REFERENCES users (id) ON DELETE SET NULL,
  accepted_lines integer[] NOT NULL DEFAULT '{}',
  verdict        verdict_code,
  score          smallint CHECK (score BETWEEN 0 AND 7),
  note           text NOT NULL DEFAULT '' CHECK (char_length(note) <= 2000),
  created_at     timestamptz NOT NULL DEFAULT now(),
  CHECK ((verdict IS NULL) = (score IS NULL)),
  CHECK (verdict IS NULL OR
         (verdict = 'halmos'  AND score = 7) OR
         (verdict = 'partial' AND score BETWEEN 1 AND 6) OR
         (verdict NOT IN ('halmos', 'partial') AND score = 0))
);

CREATE INDEX proof_reviews_submission_idx ON proof_reviews (submission_id, id DESC);

-- -----------------------------------------------------------------------------
-- Plagiarism (Zhang-Shasha tree edit distance)
-- -----------------------------------------------------------------------------

CREATE TABLE plagiarism_reports (
  id                 bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  problem_id         bigint NOT NULL REFERENCES problems (id) ON DELETE RESTRICT,
  submission_a       bigint NOT NULL,
  submission_b       bigint NOT NULL,
  tree_edit_distance integer NOT NULL CHECK (tree_edit_distance >= 0),
  -- 1 - TED / max(|T_a|, |T_b|)
  similarity         real NOT NULL CHECK (similarity BETWEEN 0 AND 1),
  status             plagiarism_status NOT NULL DEFAULT 'flagged',
  reviewed_by        bigint REFERENCES users (id) ON DELETE SET NULL,
  reviewed_at        timestamptz,
  created_at         timestamptz NOT NULL DEFAULT now(),
  FOREIGN KEY (submission_a, problem_id) REFERENCES submissions (id, problem_id) ON DELETE CASCADE,
  FOREIGN KEY (submission_b, problem_id) REFERENCES submissions (id, problem_id) ON DELETE CASCADE,
  UNIQUE (submission_a, submission_b),
  CHECK (submission_a < submission_b),
  CHECK ((status = 'flagged') = (reviewed_at IS NULL))
);

CREATE INDEX plagiarism_reports_open_idx ON plagiarism_reports (problem_id, similarity DESC)
  WHERE status = 'flagged';
CREATE INDEX plagiarism_reports_b_idx ON plagiarism_reports (submission_b);

-- -----------------------------------------------------------------------------
-- Final standings and Elo-MMR rating history
-- -----------------------------------------------------------------------------

-- Frozen final standings, written by the API once a contest ends. Live
-- standings during a contest are served from Redis.
CREATE TABLE contest_results (
  contest_id      bigint NOT NULL,
  user_id         bigint NOT NULL,
  rank            integer NOT NULL CHECK (rank >= 1),
  score           integer NOT NULL CHECK (score >= 0),
  penalty_seconds integer NOT NULL CHECK (penalty_seconds >= 0),
  solved          smallint NOT NULL CHECK (solved >= 0),
  PRIMARY KEY (contest_id, user_id),
  FOREIGN KEY (contest_id, user_id)
    REFERENCES contest_registrations (contest_id, user_id) ON DELETE CASCADE
);

CREATE INDEX contest_results_rank_idx ON contest_results (contest_id, rank);

CREATE TABLE rating_changes (
  contest_id  bigint NOT NULL,
  user_id     bigint NOT NULL,
  rank        integer NOT NULL CHECK (rank >= 1),
  old_rating  integer NOT NULL,
  new_rating  integer NOT NULL,
  delta       integer GENERATED ALWAYS AS (new_rating - old_rating) STORED,
  old_mu      double precision NOT NULL,
  old_sigma   double precision NOT NULL CHECK (old_sigma > 0),
  new_mu      double precision NOT NULL,
  new_sigma   double precision NOT NULL CHECK (new_sigma > 0),
  performance double precision NOT NULL,
  created_at  timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (contest_id, user_id),
  FOREIGN KEY (contest_id, user_id)
    REFERENCES contest_results (contest_id, user_id) ON DELETE RESTRICT
);

CREATE INDEX rating_changes_user_idx ON rating_changes (user_id, created_at DESC);

-- Applies a rating change to the user. Refuses unrated or already-applied
-- contests and any row computed from a stale pre-contest rating.
CREATE FUNCTION rating_changes_apply() RETURNS trigger
LANGUAGE plpgsql SECURITY DEFINER SET search_path = public, pg_temp AS $$
DECLARE
  c record;
BEGIN
  SELECT is_rated, ratings_applied_at INTO c FROM contests WHERE id = NEW.contest_id;
  IF NOT c.is_rated THEN
    RAISE EXCEPTION 'contest % is unrated', NEW.contest_id USING ERRCODE = 'check_violation';
  END IF;
  IF c.ratings_applied_at IS NOT NULL THEN
    RAISE EXCEPTION 'ratings for contest % were already applied at %', NEW.contest_id, c.ratings_applied_at
      USING ERRCODE = 'check_violation';
  END IF;

  UPDATE users
     SET rating         = NEW.new_rating,
         rating_mu      = NEW.new_mu,
         rating_sigma   = NEW.new_sigma,
         max_rating     = greatest(max_rating, NEW.new_rating),
         rated_contests = rated_contests + 1
   WHERE id = NEW.user_id
     AND rating = NEW.old_rating;
  IF NOT FOUND THEN
    RAISE EXCEPTION 'stale rating for user % in contest %: expected old_rating %',
      NEW.user_id, NEW.contest_id, NEW.old_rating
      USING ERRCODE = 'check_violation';
  END IF;
  RETURN NULL;
END
$$;

CREATE TRIGGER rating_changes_apply AFTER INSERT ON rating_changes
  FOR EACH ROW EXECUTE FUNCTION rating_changes_apply();

COMMIT;
