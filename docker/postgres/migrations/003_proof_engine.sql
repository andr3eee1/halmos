-- 003: automatic proof checking, v1 (docs/proof-engine.md). Idempotent; apply
-- it to databases created before it:
--
--   docker compose -f docker/docker-compose.yml exec -T postgres \
--     sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
--     < docker/postgres/migrations/003_proof_engine.sql
--
-- New enum values are committed on their own first: a value added inside a
-- transaction cannot be used until that transaction commits.
ALTER TYPE submission_status ADD VALUE IF NOT EXISTS 'review';
ALTER TYPE verdict_code ADD VALUE IF NOT EXISTS 'unproven_goal';
ALTER TYPE verdict_code ADD VALUE IF NOT EXISTS 'domain_error';

BEGIN;

DO $$
BEGIN
  IF NOT EXISTS (SELECT 1 FROM pg_type WHERE typname = 'proof_scoring') THEN
    CREATE TYPE proof_scoring AS ENUM ('milestones', 'strict');
  END IF;
END
$$;

ALTER TABLE problems
  ADD COLUMN IF NOT EXISTS proof_spec jsonb
    CHECK (proof_spec IS NULL OR (jsonb_typeof(proof_spec) = 'object'
                                  AND coalesce(jsonb_typeof(proof_spec -> 'goal'), '') = 'string')),
  ADD COLUMN IF NOT EXISTS proof_scoring proof_scoring NOT NULL DEFAULT 'milestones',
  ADD COLUMN IF NOT EXISTS proof_max_step integer NOT NULL DEFAULT 40
    CHECK (proof_max_step BETWEEN 0 AND 1000);

DO $$
BEGIN
  IF NOT EXISTS (SELECT 1 FROM pg_constraint WHERE conname = 'problems_proof_spec_kind_check') THEN
    ALTER TABLE problems ADD CONSTRAINT problems_proof_spec_kind_check
      CHECK (proof_spec IS NULL OR kind = 'proof');
  END IF;
END
$$;

CREATE TABLE IF NOT EXISTS proof_reports (
  id             bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
  submission_id  bigint NOT NULL REFERENCES submissions (id) ON DELETE CASCADE,
  report         jsonb NOT NULL CHECK (jsonb_typeof(report) = 'object'),
  engine_version text NOT NULL CHECK (char_length(engine_version) BETWEEN 1 AND 64),
  created_at     timestamptz NOT NULL DEFAULT now()
);

CREATE INDEX IF NOT EXISTS proof_reports_submission_idx ON proof_reports (submission_id, id DESC);

GRANT SELECT ON proof_reports TO halmos_api;
GRANT INSERT ON proof_reports TO halmos_judge;
GRANT USAGE ON SEQUENCE proof_reports_id_seq TO halmos_api, halmos_judge;

-- Proofs used to wait in 'queued' for a person; that is now 'review'.
UPDATE submissions SET status = 'review' WHERE kind = 'proof' AND status = 'queued';

COMMIT;
