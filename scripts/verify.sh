#!/usr/bin/env bash
# Every local check, in parallel: what CI runs plus the full-stack suites.
#
#   bash scripts/verify.sh             # everything
#   bash scripts/verify.sh --no-stack  # skip the stack and its suites
#
# Phase 1 runs at once: engine unit tests (ASan/UBSan, -Werror), clang-format,
# backend gofmt/vet/tests, frontend types/format/tests, shellcheck, and the
# stack build (which compiles the release engine and runs its unit tests).
# Phase 2 starts when the stack is up: engine integration, API end-to-end and
# browser tests, at once against the same stack (each uses its own run
# suffix). Logs go to .verify/<job>.log; a summary ends the run.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOGS="$ROOT/.verify"
STACK=1
[[ "${1:-}" == "--no-stack" ]] && STACK=0
mkdir -p "$LOGS"
rm -f "$LOGS"/*.log "$LOGS"/*.end

# Docker on Windows (Git Bash) needs native paths; elsewhere this is plain pwd.
native(){ (cd "$1" && (pwd -W 2>/dev/null || pwd)); }
ENGINE="$(native "$ROOT/engine-cpp")"
BACKEND="$(native "$ROOT/backend")"
COMPOSE=(docker compose -f "$(native "$ROOT/docker")/docker-compose.yml")
# Keep the dev overlay (nginx on 127.0.0.1:8443) when the running stack uses it.
if docker port halmos-nginx-1 443/tcp 2>/dev/null | grep -q ':8443$'; then
  COMPOSE+=(-f "$(native "$ROOT/docker")/docker-compose.dev.yml")
fi

declare -A PID START
ORDER=()
job(){
  local name="$1"
  shift
  ORDER+=("$name")
  START[$name]=$SECONDS
  (
    "$@"
    rc=$?
    echo "$SECONDS" >"$LOGS/$name.end"
    exit $rc
  ) >"$LOGS/$name.log" 2>&1 &
  PID[$name]=$!
}
declare -A RESULT TIME
finish(){
  local name="$1"
  wait "${PID[$name]}"
  RESULT[$name]=$?
  TIME[$name]=$(($(cat "$LOGS/$name.end" 2>/dev/null || echo "$SECONDS") - START[$name]))
}

engine_unit(){
  docker build -q --target build -t halmos/halmosd-build "$ENGINE" >/dev/null
  # The build directory lives in a volume, so reruns compile only what changed.
  MSYS_NO_PATHCONV=1 docker run --rm -v "$ENGINE:/work" -v halmos-asan-build:/tmp/asan halmos/halmosd-build sh -c '
    cmake -S /work -B /tmp/asan -DCMAKE_BUILD_TYPE=Debug -DHALMOS_SANITIZE=ON \
      -DHALMOS_WERROR=ON -DHALMOS_BUILD_DAEMON=OFF >/dev/null &&
    cmake --build /tmp/asan -j8 && /tmp/asan/halmos_tests'
}

engine_format(){
  if ! docker image inspect halmos/clang-format >/dev/null 2>&1; then
    docker build -q -t halmos/clang-format - >/dev/null <<'EOF'
FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends clang-format && rm -rf /var/lib/apt/lists/*
EOF
  fi
  MSYS_NO_PATHCONV=1 docker run --rm -v "$ENGINE:/work" -w /work halmos/clang-format sh -c \
    'clang-format --dry-run --Werror src/*.cpp src/*.h tests/*.cpp tests/*.h'
}

backend(){
  MSYS_NO_PATHCONV=1 docker run --rm -v "$BACKEND:/src" -v halmos-gomod:/go/pkg/mod -w /src golang:1.23 sh -c '
    out="$(gofmt -l .)"; if [ -n "$out" ]; then echo "gofmt: $out"; exit 1; fi
    go vet ./... && go test ./...'
}

frontend(){
  cd "$ROOT/frontend" &&
    npx tsc --noEmit &&
    npx prettier --check . &&
    npx vitest run
}

shellcheck_all(){
  MSYS_NO_PATHCONV=1 docker run --rm -v "$(native "$ROOT"):/mnt" -w /mnt koalaman/shellcheck:stable \
    --severity=warning init_repo.sh docker/scripts/*.sh docker/postgres/roles.sh \
    engine-cpp/tests/integration.sh backend/tests/*.sh frontend/tests/*.sh scripts/*.sh
}

stack_up(){
  [[ -f "$ROOT/docker/.env" ]] || bash "$ROOT/docker/scripts/gen-secrets.sh" halmos.test
  "${COMPOSE[@]}" up -d --build --wait
}

echo "== phase 1: unit tests, formatting, stack build (logs in .verify/)"
job engine-unit engine_unit
job engine-format engine_format
job backend backend
job frontend frontend
job shellcheck shellcheck_all
[[ $STACK == 1 ]] && job stack stack_up

if [[ $STACK == 1 ]]; then
  finish stack
  if [[ ${RESULT[stack]} == 0 ]]; then
    echo "== phase 2: integration, end-to-end, browser"
    export HALMOS_STACK_UP=1
    job integration bash "$ROOT/engine-cpp/tests/integration.sh"
    job e2e bash "$ROOT/backend/tests/e2e.sh"
    sleep 2  # e2e and ui name their users after the current second
    job ui bash "$ROOT/frontend/tests/ui.sh"
  fi
fi

fails=0
echo
printf '%-14s %-6s %s\n' JOB RESULT SECONDS
for name in "${ORDER[@]}"; do
  [[ -n "${RESULT[$name]+x}" ]] || finish "$name"
  if [[ ${RESULT[$name]} == 0 ]]; then
    status=ok
  else
    status=FAIL
    fails=$((fails + 1))
  fi
  printf '%-14s %-6s %s\n' "$name" "$status" "${TIME[$name]}"
done
for name in "${ORDER[@]}"; do
  if [[ ${RESULT[$name]} != 0 ]]; then
    echo
    echo "---- $name (last 30 lines of .verify/$name.log)"
    tail -n 30 "$LOGS/$name.log"
  fi
done
echo
echo "total: ${SECONDS}s, $fails failed"
exit $((fails > 0))
