#!/usr/bin/env bash
# End-to-end test of the whole stack (nginx -> api -> postgres/redis -> halmosd).
# HTTP calls run from a throwaway container on the compose edge network and go
# through nginx over TLS, exactly like a browser would.
#
#   bash backend/tests/e2e.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TESTS="$ROOT/backend/tests"
# Docker on Windows (Git Bash) needs native paths; elsewhere this is plain pwd.
native(){ (cd "$1" && (pwd -W 2>/dev/null || pwd)); }
COMPOSE=(docker compose -f "$(native "$ROOT/docker")/docker-compose.yml")
# Keep the local dev overlay (nginx on 127.0.0.1:8443 for `npm run dev`) when
# the running stack uses it, so a test run does not take the dev server's API
# away. The tests reach nginx over the Docker network either way.
if docker port halmos-nginx-1 443/tcp 2>/dev/null | grep -q ':8443$'; then
  COMPOSE+=(-f "$(native "$ROOT/docker")/docker-compose.dev.yml")
fi

[[ -f "$ROOT/docker/.env" ]] || bash "$ROOT/docker/scripts/gen-secrets.sh" halmos.test
DOMAIN="$(sed -n 's/^HALMOS_DOMAIN=//p' "$ROOT/docker/.env" | tail -n 1)"
bash "$ROOT/docker/scripts/gen-dev-certs.sh" "$DOMAIN" >/dev/null

echo "== starting the full stack"
# scripts/verify.sh starts the stack once for every suite (HALMOS_STACK_UP=1).
[[ -n "${HALMOS_STACK_UP:-}" ]] || "${COMPOSE[@]}" up -d --build --wait

docker build -q -t halmos/e2e-client - >/dev/null <<'EOF'
FROM alpine:3.20
RUN apk add --no-cache bash curl jq
EOF

HOSTDIR="$(native "$TESTS")"
RUN="$(date +%s)$RANDOM"  # unique even when suites start in the same second
client(){
  MSYS_NO_PATHCONV=1 docker run --rm --network halmos_edge -e DOMAIN="$DOMAIN" -e RUN="$RUN" \
    -v "$HOSTDIR:/t:ro" halmos/e2e-client bash /t/e2e_http.sh "$1"
}

client bootstrap
MSYS_NO_PATHCONV=1 "${COMPOSE[@]}" exec -T api /app/api promote "alice_$RUN" admin
if client main; then
  echo "e2e: all checks passed"
else
  "${COMPOSE[@]}" logs --tail 60 api judge-worker
  exit 1
fi
