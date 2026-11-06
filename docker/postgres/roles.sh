#!/usr/bin/env bash
# Creates the least-privilege login roles used by the application containers.
# Runs from /docker-entrypoint-initdb.d after schema.sql. The postgres image
# sources (not executes) non-executable *.sh files, so this script avoids
# `exit` and `set -u`, both of which would leak into the entrypoint shell.
#
#   halmos_api   : web API. Writes users, problems, contests, registrations,
#                  instances, submissions (input columns only) and final
#                  standings. Cannot write verdicts or ratings.
#   halmos_judge : halmosd. Reads judge inputs, records verdicts, plagiarism
#                  reports and rating changes. Cannot see emails or password
#                  hashes and cannot touch user accounts directly.

: "${HALMOS_API_DB_PASSWORD:?HALMOS_API_DB_PASSWORD must be set}"
: "${HALMOS_JUDGE_DB_PASSWORD:?HALMOS_JUDGE_DB_PASSWORD must be set}"

psql -v ON_ERROR_STOP=1 \
  --username "$POSTGRES_USER" \
  --dbname "$POSTGRES_DB" \
  -v db="$POSTGRES_DB" \
  -v api_pw="$HALMOS_API_DB_PASSWORD" \
  -v judge_pw="$HALMOS_JUDGE_DB_PASSWORD" <<'SQL'
BEGIN;

CREATE ROLE halmos_api   LOGIN PASSWORD :'api_pw'   CONNECTION LIMIT 60;
CREATE ROLE halmos_judge LOGIN PASSWORD :'judge_pw' CONNECTION LIMIT 20;

ALTER ROLE halmos_api   SET statement_timeout = '5s';
ALTER ROLE halmos_api   SET idle_in_transaction_session_timeout = '15s';
ALTER ROLE halmos_judge SET statement_timeout = '60s';
ALTER ROLE halmos_judge SET idle_in_transaction_session_timeout = '60s';

REVOKE ALL ON DATABASE :"db" FROM PUBLIC;
GRANT CONNECT, TEMPORARY ON DATABASE :"db" TO halmos_api, halmos_judge;

REVOKE ALL ON SCHEMA public FROM PUBLIC;
GRANT USAGE ON SCHEMA public TO halmos_api, halmos_judge;

-- ---------------------------------------------------------------- halmos_api

GRANT SELECT ON
  users, problems, problem_checkpoints, problem_instances,
  contests, contest_problems, contest_registrations,
  submissions, verdicts, plagiarism_reports,
  contest_results, rating_changes
TO halmos_api;

GRANT INSERT (handle, email, password_hash, display_name, country_code)
  ON users TO halmos_api;
GRANT UPDATE (handle, email, password_hash, display_name, country_code,
              role, tier, email_verified_at, banned_at)
  ON users TO halmos_api;

GRANT INSERT, UPDATE, DELETE ON problems, problem_checkpoints TO halmos_api;
GRANT INSERT, UPDATE, DELETE ON contests, contest_problems TO halmos_api;
GRANT INSERT, DELETE ON contest_registrations TO halmos_api;

GRANT INSERT (problem_id, user_id, template_version, seed, params)
  ON problem_instances TO halmos_api;

-- Submission input columns only: status, verdict, timestamps and hashes are
-- owned by defaults and triggers, so the API cannot backdate or self-judge.
GRANT INSERT (user_id, problem_id, contest_id, instance_id, checkpoint_id, kind, payload)
  ON submissions TO halmos_api;
-- Rejudge: move a submission back to 'queued'.
GRANT UPDATE (status) ON submissions TO halmos_api;

GRANT UPDATE (status, reviewed_by, reviewed_at) ON plagiarism_reports TO halmos_api;

GRANT INSERT, UPDATE, DELETE ON contest_results TO halmos_api;

-- Proof photos: the API stores and serves them; it never edits or deletes rows.
GRANT SELECT, INSERT ON submission_attachments TO halmos_api;
-- Proof reports are written by the judge; the API shows them.
GRANT SELECT ON proof_reports TO halmos_api;
-- Reviewer decisions: staff accept steps or grade proofs through the API.
GRANT SELECT, INSERT ON proof_reviews TO halmos_api;

-- ------------------------------------------------------------- halmos_judge

GRANT SELECT (id, handle, rating, rating_mu, rating_sigma, max_rating, rated_contests, banned_at)
  ON users TO halmos_judge;

GRANT SELECT ON
  problems, problem_checkpoints, problem_instances,
  contests, contest_problems, contest_registrations,
  submissions, verdicts, plagiarism_reports,
  contest_results, rating_changes
TO halmos_judge;

GRANT UPDATE (status, ast_canonical) ON submissions TO halmos_judge;
GRANT INSERT ON verdicts, plagiarism_reports, rating_changes TO halmos_judge;
GRANT UPDATE (ratings_applied_at) ON contests TO halmos_judge;
GRANT SELECT ON submission_attachments TO halmos_judge;
GRANT INSERT ON proof_reports TO halmos_judge;
GRANT SELECT ON proof_reviews TO halmos_judge;

-- ---------------------------------------------------------------- sequences

GRANT USAGE ON ALL SEQUENCES IN SCHEMA public TO halmos_api;
GRANT USAGE ON SEQUENCE verdicts_id_seq, plagiarism_reports_id_seq, proof_reports_id_seq
  TO halmos_judge;

COMMIT;
SQL
