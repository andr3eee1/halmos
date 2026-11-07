-- 005: indexes for the list pages at scale. scripts/bench/run.sh times the
-- list queries on 100k users and 2M submissions, before and after.
-- Idempotent; apply it to databases created before it (indexes are built
-- CONCURRENTLY, so it runs outside a transaction and does not block writes):
--
--   docker compose -f docker/docker-compose.yml exec -T postgres \
--     sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
--     < docker/postgres/migrations/005_list_indexes.sql

CREATE EXTENSION IF NOT EXISTS pg_trgm;

-- Solvers of a problem (problems list, admin problems): counted from the
-- index alone.
CREATE INDEX CONCURRENTLY IF NOT EXISTS submissions_solved_idx
  ON submissions (problem_id, kind, user_id) WHERE verdict = 'halmos';

-- Problems a user solved (profile).
CREATE INDEX CONCURRENTLY IF NOT EXISTS submissions_user_solved_idx
  ON submissions (user_id, problem_id) WHERE verdict = 'halmos' AND kind = 'answer';

-- Submissions in the last day (admin overview).
CREATE INDEX CONCURRENTLY IF NOT EXISTS submissions_created_idx
  ON submissions (created_at) INCLUDE (verdict);

-- Admin submissions filtered by verdict or kind, newest first.
CREATE INDEX CONCURRENTLY IF NOT EXISTS submissions_verdict_id_idx
  ON submissions (verdict, id);
CREATE INDEX CONCURRENTLY IF NOT EXISTS submissions_kind_id_idx
  ON submissions (kind, id);

-- Admin users: staff first, then newest; search by handle or email.
CREATE INDEX CONCURRENTLY IF NOT EXISTS users_admin_order_idx
  ON users ((role <> 'member') DESC, created_at DESC);
CREATE INDEX CONCURRENTLY IF NOT EXISTS users_handle_trgm_idx
  ON users USING gin ((handle::text) gin_trgm_ops);
CREATE INDEX CONCURRENTLY IF NOT EXISTS users_email_trgm_idx
  ON users USING gin ((email::text) gin_trgm_ops);
CREATE INDEX CONCURRENTLY IF NOT EXISTS users_created_idx
  ON users (created_at);

-- Admin problems: newest first, search by slug or title.
CREATE INDEX CONCURRENTLY IF NOT EXISTS problems_updated_idx
  ON problems (updated_at DESC);
