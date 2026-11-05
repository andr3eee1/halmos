-- 002: photo attachments for proof submissions. Idempotent; apply it to
-- databases created before this table existed:
--
--   docker compose -f docker/docker-compose.yml exec -T postgres \
--     sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
--     < docker/postgres/migrations/002_submission_attachments.sql
BEGIN;

-- Photos attached to proof submissions (handwritten work from a phone). The
-- image bytes live on the API's upload volume under storage_key; the API
-- re-encodes every upload (orientation applied, metadata stripped).
CREATE TABLE IF NOT EXISTS submission_attachments (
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

GRANT SELECT, INSERT ON submission_attachments TO halmos_api;
GRANT USAGE ON SEQUENCE submission_attachments_id_seq TO halmos_api;
GRANT SELECT ON submission_attachments TO halmos_judge;

COMMIT;
