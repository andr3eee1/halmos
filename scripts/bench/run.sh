#!/usr/bin/env bash
# Times the API's list queries on production-scale data (100k users, 3k
# problems, 2M submissions) in a throwaway Postgres: schema.sql and the
# migrations, then seed.sql, then queries.sql. Prints each query's execution
# time. The container is removed afterwards.
#
#   bash scripts/bench/run.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
native(){ (cd "$1" && (pwd -W 2>/dev/null || pwd)); }
NAME=halmos-bench
docker rm -f "$NAME" >/dev/null 2>&1 || true
MSYS_NO_PATHCONV=1 docker run -d --name "$NAME" -e POSTGRES_PASSWORD=bench \
  -e POSTGRES_DB=halmos \
  -v "$(native "$ROOT/docker/postgres"):/schema:ro" \
  -v "$(native "$ROOT/scripts/bench"):/bench:ro" \
  postgres:16-alpine >/dev/null
[[ -n "${BENCH_KEEP:-}" ]] || trap 'docker rm -f "$NAME" >/dev/null' EXIT
until docker exec "$NAME" pg_isready -U postgres -d halmos >/dev/null 2>&1; do
  sleep 1
done
sleep 2
psql(){ MSYS_NO_PATHCONV=1 docker exec -i "$NAME" psql -X -q -U postgres -d halmos "$@"; }
psql -c "CREATE ROLE halmos_api; CREATE ROLE halmos_judge;" >/dev/null 2>&1 || true
psql -f /schema/schema.sql >/dev/null 2>&1
for m in "$ROOT"/docker/postgres/migrations/*.sql; do
  psql -f "/schema/migrations/$(basename "$m")" >/dev/null 2>&1 || true
done
echo "== seeding (about a minute)"
psql -v ON_ERROR_STOP=1 -f /bench/seed.sql >/dev/null
psql -f /bench/queries.sql 2>&1 | grep -E "^==|Execution Time"
