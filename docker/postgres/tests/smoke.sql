SELECT s.id, 1, 'image/jpeg', 1234, 1200, 1600, sha256('page'::bytea), 'sub/' || s.id || '/1-abc.jpg'
  FROM submissions s JOIN users u ON u.id = s.user_id
 WHERE s.kind = 'proof' AND u.handle = 'noether';-- =============================================================================
-- halmos.gg :: schema + grants smoke test
--
-- Exercises the full submission -> verdict -> standings -> rating lifecycle as
-- the real application roles, plus the invariants the schema must refuse.
-- Everything runs in one transaction that is rolled back at the end.
--
--   docker compose -f docker/docker-compose.yml exec -T postgres \
--     sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
--     < docker/postgres/tests/smoke.sql
-- =============================================================================

\set ON_ERROR_STOP on
BEGIN;

-- Runs stmt with the caller's privileges and requires it to fail with the
-- given SQLSTATE. Created inside the transaction, so it is rolled back too.
CREATE FUNCTION smoke_expect(stmt text, expected_state text) RETURNS void
LANGUAGE plpgsql AS $$
DECLARE
  got text;
BEGIN
  BEGIN
    EXECUTE stmt;
  EXCEPTION WHEN OTHERS THEN
    GET STACKED DIAGNOSTICS got = RETURNED_SQLSTATE;
    IF got <> expected_state THEN
      RAISE EXCEPTION 'expected SQLSTATE % but got % for: %', expected_state, got, stmt;
    END IF;
    RETURN;
  END;
  RAISE EXCEPTION 'expected SQLSTATE % but statement succeeded: %', expected_state, stmt;
END
$$;

-- ------------------------------------------------------------ API fixtures

SET LOCAL ROLE halmos_api;

INSERT INTO users (handle, email, password_hash) VALUES
  ('noether',   'noether@example.org',   '$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$aGFzaGhhc2g'),
  ('ramanujan', 'ramanujan@example.org', '$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$aGFzaGhhc2g'),
  ('outsider',  'outsider@example.org',  '$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$aGFzaGhhc2g');

INSERT INTO problems (slug, title, statement_typst, kind, difficulty, param_schema, solver_key, is_public) VALUES
  ('modular-tower', 'Modular Tower', 'Compute $a^b mod p$.', 'numeric', 1200,
   '{"a":{"type":"int","min":2,"max":50},"b":{"type":"int","min":1,"max":1000},"p":{"type":"prime","min":1000,"max":100000}}',
   'modular_tower', true),
  ('triangular-sums', 'Triangular Sums', 'Find $sum_(k=1)^n k$.', 'expression', 900, '{}', NULL, true);

INSERT INTO problem_checkpoints (problem_id, ordinal, label, prompt_typst, master_expr, variables, points)
SELECT id, 1, 'Order of a', 'Give the order of $a$ modulo $p$.', 'p-1', '{}', 3
  FROM problems WHERE slug = 'modular-tower';
INSERT INTO problem_checkpoints (problem_id, ordinal, label, prompt_typst, master_expr, variables, points)
SELECT id, 1, 'Closed form', 'Give $sum_(k=1)^n k$ in closed form.', 'n*(n+1)/2', '{n}', 7
  FROM problems WHERE slug = 'triangular-sums';

INSERT INTO contests (slug, title, starts_at, ends_at, is_published) VALUES
  ('round-1', 'Round 1', now() - interval '1 hour', now() + interval '1 hour', true),
  ('round-0', 'Round 0', now() - interval '3 days', now() - interval '2 days', true);

INSERT INTO contest_problems (contest_id, problem_id, label, points)
SELECT c.id, p.id, 'A', 7 FROM contests c, problems p
 WHERE c.slug IN ('round-1', 'round-0') AND p.slug = 'modular-tower';

INSERT INTO contest_registrations (contest_id, user_id)
SELECT c.id, u.id FROM contests c, users u
 WHERE c.slug IN ('round-1', 'round-0') AND u.handle IN ('noether', 'ramanujan');

INSERT INTO problem_instances (problem_id, user_id, template_version, seed, params)
SELECT p.id, u.id, 1, sha256(convert_to(u.handle, 'UTF8')), '{"a":7,"b":12,"p":1009}'
  FROM problems p, users u WHERE p.slug = 'modular-tower';

INSERT INTO submissions (user_id, problem_id, contest_id, instance_id, kind, payload)
SELECT u.id, p.id, c.id, i.id, 'answer', CASE u.handle WHEN 'noether' THEN '343' ELSE '344' END
  FROM users u
  JOIN problems p ON p.slug = 'modular-tower'
  JOIN contests c ON c.slug = 'round-1'
  JOIN problem_instances i ON i.problem_id = p.id AND i.user_id = u.id
 WHERE u.handle IN ('noether', 'ramanujan');

DO $$
DECLARE
  s record;
BEGIN
  SELECT * INTO s FROM submissions WHERE payload = '343';
  ASSERT s.status = 'queued', 'new submission must be queued';
  ASSERT s.verdict IS NULL AND s.score IS NULL AND s.latest_attempt = 0, 'new submission must be unjudged';
  ASSERT s.payload_sha256 = sha256(convert_to('343', 'UTF8')), 'payload hash must be set by trigger';
END
$$;

-- ---------------------------------------------- API must be refused here

SELECT smoke_expect($q$
  INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
  SELECT id, 1, 'halmos', 7, 'api', 'none' FROM submissions WHERE payload = '343'
$q$, '42501');

SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, instance_id, kind, payload, status)
  SELECT user_id, problem_id, id, 'answer', '1', 'judged' FROM problem_instances LIMIT 1
$q$, '42501');

SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, instance_id, kind, payload, created_at)
  SELECT user_id, problem_id, id, 'answer', '1', now() - interval '1 day' FROM problem_instances LIMIT 1
$q$, '42501');

SELECT smoke_expect($q$ UPDATE users SET rating = 4000 WHERE handle = 'noether' $q$, '42501');

-- Checkpoint from a different problem.
SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, instance_id, checkpoint_id, kind, payload)
  SELECT i.user_id, i.problem_id, i.id, k.id, 'checkpoint', 'n^2'
    FROM problem_instances i
    JOIN users u ON u.id = i.user_id AND u.handle = 'noether'
    JOIN problem_checkpoints k ON k.problem_id = (SELECT id FROM problems WHERE slug = 'triangular-sums')
$q$, '23503');

-- Instance that belongs to another user.
SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, instance_id, kind, payload)
  SELECT (SELECT id FROM users WHERE handle = 'noether'), i.problem_id, i.id, 'answer', '343'
    FROM problem_instances i JOIN users u ON u.id = i.user_id AND u.handle = 'ramanujan'
$q$, '23503');

-- Unregistered user submitting into a live contest.
SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, contest_id, instance_id, kind, payload)
  SELECT i.user_id, i.problem_id, (SELECT id FROM contests WHERE slug = 'round-1'), i.id, 'answer', '343'
    FROM problem_instances i JOIN users u ON u.id = i.user_id AND u.handle = 'outsider'
$q$, '23503');

-- Contest that has already ended.
SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, contest_id, instance_id, kind, payload)
  SELECT i.user_id, i.problem_id, (SELECT id FROM contests WHERE slug = 'round-0'), i.id, 'answer', '343'
    FROM problem_instances i JOIN users u ON u.id = i.user_id AND u.handle = 'noether'
$q$, '23514');

-- Answer submission without a seeded instance.
SELECT smoke_expect($q$
  INSERT INTO submissions (user_id, problem_id, kind, payload)
  SELECT (SELECT id FROM users WHERE handle = 'noether'), id, 'answer', '343'
    FROM problems WHERE slug = 'modular-tower'
$q$, '23514');

-- ------------------------------------------------------------- judge flow

RESET ROLE;
SET LOCAL ROLE halmos_judge;

UPDATE submissions SET status = 'judging', ast_canonical = '(num 343)'
 WHERE payload IN ('343', '344');

INSERT INTO verdicts (submission_id, attempt, verdict, score, sz_trials, cpu_time_us, judge_host, engine_version)
SELECT id, 1, CASE payload WHEN '343' THEN 'halmos'::verdict_code ELSE 'wrong_answer' END,
       CASE payload WHEN '343' THEN 7 ELSE 0 END, 0, 85, 'smoke-host', 'halmosd-smoke'
  FROM submissions WHERE payload IN ('343', '344');

-- HALMOS is exactly 7/7.
SELECT smoke_expect($q$
  INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
  SELECT id, 2, 'halmos', 6, 'smoke-host', 'halmosd-smoke' FROM submissions WHERE payload = '343'
$q$, '23514');

-- Duplicate attempt.
SELECT smoke_expect($q$
  INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
  SELECT id, 1, 'wrong_answer', 0, 'smoke-host', 'halmosd-smoke' FROM submissions WHERE payload = '343'
$q$, '23505');

SELECT smoke_expect($q$ SELECT email FROM users LIMIT 1 $q$, '42501');
SELECT smoke_expect($q$ UPDATE users SET rating = 4000 $q$, '42501');
SELECT smoke_expect($q$ UPDATE submissions SET verdict = 'halmos', score = 7 WHERE payload = '344' $q$, '42501');

-- Exact copy flagged by Zhang-Shasha (distance 0).
INSERT INTO plagiarism_reports (problem_id, submission_a, submission_b, tree_edit_distance, similarity)
SELECT min(problem_id), min(id), max(id), 0, 1.0 FROM submissions WHERE payload IN ('343', '344');

SELECT smoke_expect($q$
  INSERT INTO plagiarism_reports (problem_id, submission_a, submission_b, tree_edit_distance, similarity)
  SELECT min(problem_id), max(id), min(id), 3, 0.5 FROM submissions WHERE payload IN ('343', '344')
$q$, '23514');

RESET ROLE;

DO $$
DECLARE
  s record;
BEGIN
  SELECT * INTO s FROM submissions WHERE payload = '343';
  ASSERT s.status = 'judged' AND s.verdict = 'halmos' AND s.score = 7 AND s.latest_attempt = 1,
    'verdict trigger must mirror the HALMOS verdict onto the submission';
  SELECT * INTO s FROM submissions WHERE payload = '344';
  ASSERT s.verdict = 'wrong_answer' AND s.score = 0, 'wrong answer must be mirrored';
END
$$;

-- ----------------------------------------------- rejudge + plagiarism review

SET LOCAL ROLE halmos_api;
UPDATE submissions SET status = 'queued' WHERE payload = '344';
UPDATE plagiarism_reports
   SET status = 'dismissed', reviewed_at = now(), reviewed_by = (SELECT id FROM users WHERE handle = 'noether');
RESET ROLE;

SET LOCAL ROLE halmos_judge;
INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
SELECT id, 2, 'partial', 4, 'smoke-host', 'halmosd-smoke' FROM submissions WHERE payload = '344';
RESET ROLE;

DO $$
DECLARE
  s record;
BEGIN
  SELECT * INTO s FROM submissions WHERE payload = '344';
  ASSERT s.status = 'judged' AND s.verdict = 'partial' AND s.score = 4 AND s.latest_attempt = 2,
    'rejudge must replace the mirrored verdict';
END
$$;

-- ------------------------------------------------- standings + Elo-MMR

SET LOCAL ROLE halmos_api;
INSERT INTO contest_results (contest_id, user_id, rank, score, penalty_seconds, solved)
SELECT c.id, u.id, CASE u.handle WHEN 'noether' THEN 1 ELSE 2 END,
       CASE u.handle WHEN 'noether' THEN 7 ELSE 4 END, 0,
       CASE u.handle WHEN 'noether' THEN 1 ELSE 0 END
  FROM contests c, users u
 WHERE c.slug = 'round-1' AND u.handle IN ('noether', 'ramanujan');
RESET ROLE;

SET LOCAL ROLE halmos_judge;

-- Computed from a stale pre-contest rating.
SELECT smoke_expect($q$
  INSERT INTO rating_changes (contest_id, user_id, rank, old_rating, new_rating, old_mu, old_sigma, new_mu, new_sigma, performance)
  SELECT c.id, u.id, 1, 1400, 1440, 1500, 350, 1560, 300, 1800
    FROM contests c, users u WHERE c.slug = 'round-1' AND u.handle = 'noether'
$q$, '23514');

INSERT INTO rating_changes (contest_id, user_id, rank, old_rating, new_rating, old_mu, old_sigma, new_mu, new_sigma, performance)
SELECT c.id, u.id,
       CASE u.handle WHEN 'noether' THEN 1 ELSE 2 END,
       1500,
       CASE u.handle WHEN 'noether' THEN 1540 ELSE 1460 END,
       1500, 350,
       CASE u.handle WHEN 'noether' THEN 1580 ELSE 1420 END, 310,
       CASE u.handle WHEN 'noether' THEN 1800 ELSE 1200 END
  FROM contests c, users u
 WHERE c.slug = 'round-1' AND u.handle IN ('noether', 'ramanujan');

UPDATE contests SET ratings_applied_at = now() WHERE slug = 'round-1';

SELECT smoke_expect($q$
  INSERT INTO rating_changes (contest_id, user_id, rank, old_rating, new_rating, old_mu, old_sigma, new_mu, new_sigma, performance)
  SELECT c.id, u.id, 1, 1540, 1600, 1580, 310, 1620, 290, 1900
    FROM contests c, users u WHERE c.slug = 'round-1' AND u.handle = 'noether'
$q$, '23505');

RESET ROLE;

DO $$
DECLARE
  u record;
  total integer;
BEGIN
  SELECT * INTO u FROM users WHERE handle = 'noether';
  ASSERT u.rating = 1540 AND u.max_rating = 1540 AND u.rated_contests = 1 AND u.rating_sigma = 310,
    'winner rating must be applied';
  SELECT * INTO u FROM users WHERE handle = 'ramanujan';
  ASSERT u.rating = 1460 AND u.max_rating = 1500 AND u.rated_contests = 1,
    'loser rating must drop while max_rating keeps the peak';
  SELECT sum(delta) INTO total FROM rating_changes rc JOIN contests c ON c.id = rc.contest_id WHERE c.slug = 'round-1';
  ASSERT total = 0, 'two-player deltas must be zero-sum';
END
$$;

-- ------------------------------------------------------- proof photos

SET LOCAL ROLE halmos_api;
INSERT INTO submissions (user_id, problem_id, kind, payload)
SELECT u.id, p.id, 'proof', '[1 photo attached]'
  FROM users u, problems p WHERE u.handle = 'noether' AND p.slug = 'modular-tower';
INSERT INTO submission_attachments (submission_id, ordinal, content_type, byte_size,
                                    width, height, sha256, storage_key)
SELECT s.id, 1, 'image/jpeg', 1234, 1200, 1600, sha256('page'::bytea), 'sub/' || s.id || '/1-abc.jpg'
  FROM submissions s JOIN users u ON u.id = s.user_id
 WHERE s.kind = 'proof' AND u.handle = 'noether';

-- Only sanitised JPEG/PNG may be recorded.
SELECT smoke_expect($q$
  INSERT INTO submission_attachments (submission_id, ordinal, content_type, byte_size,
                                      width, height, sha256, storage_key)
  SELECT s.id, 2, 'image/svg+xml', 10, 1, 1, sha256('x'::bytea), 'sub/x/2.svg'
    FROM submissions s JOIN users u ON u.id = s.user_id
   WHERE s.kind = 'proof' AND u.handle = 'noether'
$q$, '23514');

-- The API stores photos but never edits them.
SELECT smoke_expect($q$ UPDATE submission_attachments SET byte_size = 1 $q$, '42501');
RESET ROLE;

SET LOCAL ROLE halmos_judge;
DO $$
BEGIN
  ASSERT (SELECT count(*) FROM submission_attachments a
            JOIN submissions s ON s.id = a.submission_id
            JOIN users u ON u.id = s.user_id
           WHERE u.handle = 'noether') = 1,
    'the judge can read proof photos for future grading';
END
$$;
RESET ROLE;

-- ------------------------------------------------------- proof engine

SET LOCAL ROLE halmos_api;
-- A proof spec belongs on proof problems only, and it needs a goal.
SELECT smoke_expect($q$
  UPDATE problems SET proof_spec = '{"goal":"x = 1"}' WHERE slug = 'modular-tower'
$q$, '23514');
INSERT INTO problems (slug, title, statement_typst, kind, proof_spec)
VALUES ('smoke-proof', 'Roots', 'Solve $x^2 - 5x + 6 = 0$.', 'proof',
        '{"hypotheses":["x^2 - 5x + 6 = 0"],"goal":"x = 2 or x = 3"}');
SELECT smoke_expect($q$
  UPDATE problems SET proof_spec = '{"hypotheses":[]}' WHERE slug = 'smoke-proof'
$q$, '23514');
DO $$
BEGIN
  ASSERT (SELECT proof_scoring::text || '/' || proof_max_step FROM problems
           WHERE slug = 'smoke-proof') = 'milestones/40',
    'proof problems default to milestone scoring and a step limit of 40';
END
$$;
INSERT INTO submissions (user_id, problem_id, kind, payload)
SELECT u.id, p.id, 'proof', 'Then $x = 2$.'
  FROM users u, problems p WHERE u.handle = 'noether' AND p.slug = 'smoke-proof';
-- Reports come from the judge only.
SELECT smoke_expect($q$
  INSERT INTO proof_reports (submission_id, report, engine_version)
  SELECT id, '{}', 'x' FROM submissions LIMIT 1
$q$, '42501');
RESET ROLE;

SET LOCAL ROLE halmos_judge;
UPDATE submissions s SET status = 'review'
  FROM problems p WHERE p.id = s.problem_id AND p.slug = 'smoke-proof';
INSERT INTO proof_reports (submission_id, report, engine_version)
SELECT s.id, '{"engine":"proof/1"}', 'halmosd/test'
  FROM submissions s JOIN problems p ON p.id = s.problem_id WHERE p.slug = 'smoke-proof';
RESET ROLE;

SET LOCAL ROLE halmos_api;
DO $$
BEGIN
  ASSERT (SELECT count(*) FROM proof_reports r
            JOIN submissions s ON s.id = r.submission_id
            JOIN problems p ON p.id = s.problem_id
           WHERE s.status = 'review' AND p.slug = 'smoke-proof') = 1,
    'the API reads the report of a proof in review';
END
$$;
RESET ROLE;

SET LOCAL ROLE halmos_judge;
-- The new proof verdicts score zero, like every verdict but halmos/partial.
SELECT smoke_expect($q$
  INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
  SELECT s.id, 1, 'domain_error', 2, 'h', 'v'
    FROM submissions s JOIN problems p ON p.id = s.problem_id WHERE p.slug = 'smoke-proof'
$q$, '23514');
INSERT INTO verdicts (submission_id, attempt, verdict, score, judge_host, engine_version)
SELECT s.id, 1, 'unproven_goal', 0, 'h', 'v'
  FROM submissions s JOIN problems p ON p.id = s.problem_id WHERE p.slug = 'smoke-proof';
DO $$
BEGIN
  ASSERT (SELECT s.status::text || '/' || s.verdict FROM submissions s
            JOIN problems p ON p.id = s.problem_id WHERE p.slug = 'smoke-proof')
         = 'judged/unproven_goal',
    'a proof verdict moves the submission from review to judged';
END
$$;
RESET ROLE;

-- Reviewer decisions: written by the API, read by the judge.
SET LOCAL ROLE halmos_api;
SELECT smoke_expect($q$
  INSERT INTO proof_reviews (submission_id, verdict, score)
  SELECT s.id, 'partial', 7
    FROM submissions s JOIN problems p ON p.id = s.problem_id WHERE p.slug = 'smoke-proof'
$q$, '23514');
INSERT INTO proof_reviews (submission_id, reviewer_id, accepted_lines, note)
SELECT s.id, u.id, '{1}', 'step 1 is fine'
  FROM submissions s JOIN problems p ON p.id = s.problem_id, users u
 WHERE p.slug = 'smoke-proof' AND u.handle = 'noether';
RESET ROLE;
SET LOCAL ROLE halmos_judge;
SELECT smoke_expect($q$
  INSERT INTO proof_reviews (submission_id, verdict, score)
  SELECT id, 'halmos', 7 FROM submissions LIMIT 1
$q$, '42501');
DO $$
BEGIN
  ASSERT (SELECT accepted_lines FROM proof_reviews ORDER BY id DESC LIMIT 1) = '{1}',
    'the judge reads reviewer decisions';
END
$$;
RESET ROLE;

\echo 'halmos smoke: all assertions passed'
ROLLBACK;
