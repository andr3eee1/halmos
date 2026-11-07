-- The API's list queries, as the handlers send them with typical
-- parameters (backend/internal/api). run.sh prints each execution time.

\echo == problems list
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT p.slug, p.title, p.kind::text, p.difficulty, p.tags,
       (SELECT count(DISTINCT user_id) FROM submissions s
         WHERE s.problem_id = p.id AND s.verdict = 'halmos' AND s.kind = 'answer')
  FROM problems p
 WHERE p.is_public AND ('' = '' OR '' = ANY (p.tags))
 ORDER BY p.difficulty NULLS LAST, p.id LIMIT 100 OFFSET 0;

\echo == my submissions
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT s.id
  FROM submissions s
  JOIN users u ON u.id = s.user_id
  JOIN problems p ON p.id = s.problem_id
  LEFT JOIN contests c ON c.id = s.contest_id
 WHERE s.user_id = 4242 AND ('' = '' OR p.slug = '') AND ('' = '' OR c.slug = '')
 ORDER BY s.id DESC LIMIT 50;

\echo == leaderboard
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT handle, country_code, rating, max_rating, rated_contests
  FROM users WHERE banned_at IS NULL AND rated_contests > 0
 ORDER BY rating DESC, id LIMIT 50 OFFSET 0;

\echo == profile
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT id, (SELECT count(DISTINCT problem_id) FROM submissions
             WHERE user_id = u.id AND verdict = 'halmos' AND kind = 'answer')
  FROM users u WHERE handle = 'user4242' AND banned_at IS NULL;

\echo == admin problems
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT p.slug,
       (SELECT count(*) FROM problem_checkpoints k WHERE k.problem_id = p.id),
       (SELECT count(*) FROM submissions s WHERE s.problem_id = p.id),
       (SELECT count(DISTINCT s.user_id) FROM submissions s
         WHERE s.problem_id = p.id AND s.verdict = 'halmos')
  FROM problems p
 WHERE true
 ORDER BY p.updated_at DESC LIMIT 200;

\echo == admin submissions, no filter
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT s.id
  FROM submissions s
  JOIN users u ON u.id = s.user_id
  JOIN problems p ON p.id = s.problem_id
  LEFT JOIN contests c ON c.id = s.contest_id
 WHERE true
 ORDER BY s.id DESC LIMIT 50;

\echo == admin submissions, status review
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT s.id
  FROM submissions s
  JOIN users u ON u.id = s.user_id
  JOIN problems p ON p.id = s.problem_id
  LEFT JOIN contests c ON c.id = s.contest_id
 WHERE s.status = 'review'
 ORDER BY s.id DESC LIMIT 50;

\echo == admin submissions, one user
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT s.id
  FROM submissions s
  JOIN users u ON u.id = s.user_id
  JOIN problems p ON p.id = s.problem_id
 WHERE u.handle = 'user4242'
 ORDER BY s.id DESC LIMIT 50;

\echo == admin users
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT u.handle, (SELECT count(*) FROM submissions s WHERE s.user_id = u.id)
  FROM users u
 WHERE true
 ORDER BY (u.role <> 'member') DESC, u.created_at DESC LIMIT 50 OFFSET 0;

\echo == admin users, search
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT u.handle, (SELECT count(*) FROM submissions s WHERE s.user_id = u.id)
  FROM users u
 WHERE u.handle::text ILIKE '%user424%' OR u.email::text ILIKE '%user424%'
 ORDER BY (u.role <> 'member') DESC, u.created_at DESC LIMIT 50 OFFSET 0;

\echo == admin overview
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT (SELECT count(*) FROM submissions WHERE status = 'queued'),
       (SELECT count(*) FROM submissions WHERE status = 'review'),
       (SELECT count(*) FROM submissions WHERE created_at > now() - interval '24 hours'),
       (SELECT count(*) FROM submissions
         WHERE created_at > now() - interval '24 hours' AND verdict = 'halmos'),
       (SELECT count(*) FROM users),
       (SELECT count(*) FROM users WHERE created_at > now() - interval '7 days');

\echo == admin submissions, verdict halmos
EXPLAIN (ANALYZE, COSTS OFF, TIMING OFF)
SELECT s.id
  FROM submissions s
  JOIN users u ON u.id = s.user_id
  JOIN problems p ON p.id = s.problem_id
 WHERE s.verdict = 'wrong_answer' AND s.kind = 'proof'
 ORDER BY s.id DESC LIMIT 50;
