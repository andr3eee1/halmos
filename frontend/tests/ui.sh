#!/usr/bin/env bash
# Browser end-to-end test: real Chromium (Playwright) against the full stack
# through nginx over TLS.
#
#   bash frontend/tests/ui.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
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

RUN="$(date +%s)$RANDOM"  # unique even when suites start in the same second
ADMIN="alice_$RUN"

echo "== bootstrapping admin $ADMIN"
# nginx allows 10 auth requests a minute; the API end-to-end suite, run at
# the same time by scripts/verify.sh, may have used them up: wait and retry.
for attempt in 1 2 3 4 5 6; do
  REG="$(MSYS_NO_PATHCONV=1 docker run --rm --network halmos_edge curlimages/curl:8.10.1 \
    -sk -w '\n%{http_code}' --connect-to "$DOMAIN:443:nginx:443" \
    -H 'Content-Type: application/json' \
    --data "{\"handle\":\"$ADMIN\",\"email\":\"$ADMIN@halmos.test\",\"password\":\"correct-horse-battery\"}" \
    "https://$DOMAIN/api/v1/auth/register")"
  CODE="${REG##*$'\n'}"
  [[ "$CODE" == 2* ]] && break
  if [[ "$CODE" != 429 || "$attempt" == 6 ]]; then
    echo "registering $ADMIN failed: $REG" >&2
    exit 1
  fi
  sleep 10
done
MSYS_NO_PATHCONV=1 "${COMPOSE[@]}" exec -T api /app/api promote "$ADMIN" admin

echo "== running Playwright"
MSYS_NO_PATHCONV=1 docker run --rm --network halmos_edge --ipc=host \
  -e DOMAIN="$DOMAIN" -e RUN="$RUN" -e CI=1 -e NPM_CONFIG_UPDATE_NOTIFIER=false \
  -v "$(native "$ROOT/frontend"):/work" \
  -v halmos-playwright-modules:/work/node_modules \
  -w /work mcr.microsoft.com/playwright:v1.48.2-noble \
  sh -c 'npm ci --no-audit --no-fund --loglevel=error && npx playwright test -c tests/playwright.config.ts'
echo "ui: all checks passed"
