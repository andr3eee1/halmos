-- 004: reviewer decisions on proofs (docs/proof-engine.md, section 6).
-- Idempotent; apply it to databases created before it:
--
--   docker compose -f docker/docker-compose.yml exec -T postgres \
--     sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
--     < docker/postgres/migrations/004_proof_reviews.sql
BEGIN;

CREATE TABLE IF NOT EXISTS proof_reviews (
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

CREATE INDEX IF NOT EXISTS proof_reviews_submission_idx ON proof_reviews (submission_id, id DESC);

GRANT SELECT, INSERT ON proof_reviews TO halmos_api;
GRANT SELECT ON proof_reviews TO halmos_judge;
GRANT USAGE ON SEQUENCE proof_reviews_id_seq TO halmos_api;

COMMIT;
