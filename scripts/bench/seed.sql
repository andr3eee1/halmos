-- Production-scale data for timing the list queries (scripts/bench/run.sh):
-- 100k users, 3k problems, 2M submissions. Foreign keys and triggers are off
-- while seeding; checks still apply.
SET session_replication_role = replica;

INSERT INTO users (handle, email, password_hash, role, rating, max_rating,
                   rated_contests, created_at)
SELECT 'user' || g, 'user' || g || '@bench.test', '$argon2id$bench',
       CASE WHEN g % 1000 = 0 THEN 'setter' ELSE 'member' END::user_role,
       1000 + (g * 7919) % 2000, 3000, g % 5, now() - (g || ' minutes')::interval
  FROM generate_series(1, 100000) g;

INSERT INTO problems (slug, title, statement_typst, kind, difficulty, tags,
                      is_public, solver_key)
SELECT 'p' || g, 'Problem ' || g, 'x', 'numeric', 800 + (g * 37) % 3200,
       ARRAY['t' || (g % 20)], g % 10 <> 0, 'modular_tower'
  FROM generate_series(1, 3000) g;

INSERT INTO submissions (user_id, problem_id, kind, payload, payload_sha256,
                         status, verdict, score, latest_attempt, created_at,
                         judged_at, instance_id)
SELECT 1 + (g * 7919) % 100000, 1 + (g * 104729) % 3000,
       CASE WHEN g % 3 = 0 THEN 'proof' ELSE 'answer' END::submission_kind,
       'x' || g, sha256(convert_to('x' || g, 'UTF8')), 'judged',
       CASE WHEN g % 4 = 0 THEN 'halmos' ELSE 'wrong_answer' END::verdict_code,
       CASE WHEN g % 4 = 0 THEN 7 ELSE 0 END, 1,
       now() - (g || ' seconds')::interval, now() - (g || ' seconds')::interval,
       CASE WHEN g % 3 = 0 THEN NULL ELSE g END
  FROM generate_series(1::bigint, 2000000) g;

UPDATE submissions
   SET status = 'review', verdict = NULL, score = NULL, judged_at = NULL,
       latest_attempt = 0
 WHERE id % 5000 = 0;

SET session_replication_role = DEFAULT;
VACUUM ANALYZE;
