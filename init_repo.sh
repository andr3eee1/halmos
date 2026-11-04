#!/usr/bin/env bash
# Initializes the halmos.gg monorepo: git repo on `main` with an empty root
# commit, LF-safe local config, and the Phase 1 working branch.
# Idempotent: safe to re-run on an existing checkout.
set -euo pipefail

BRANCH="${1:-feat/phase-1-infrastructure}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

required=(
  .gitattributes
  .gitignore
  .editorconfig
  README.md
  docker/docker-compose.yml
  docker/.env.example
  docker/nginx/nginx.conf
  docker/nginx/templates/halmos.conf.template
  docker/nginx/snippets/proxy.conf
  docker/nginx/snippets/security-headers.conf
  docker/postgres/schema.sql
  docker/postgres/roles.sh
  docker/postgres/tests/smoke.sql
  docker/redis/redis.conf
  docker/scripts/gen-secrets.sh
  docker/scripts/gen-dev-certs.sh
  .github/workflows/ci.yml
)
missing=0
for f in "${required[@]}"; do
  if [[ ! -f "$f" ]]; then
    echo "missing: $f" >&2
    missing=1
  fi
done
if (( missing )); then
  echo "init_repo.sh: Phase 1 files are incomplete, aborting" >&2
  exit 1
fi

# Module roots for later phases (populated in Phases 2-4).
mkdir -p engine-cpp backend frontend

if [[ ! -d .git ]]; then
  git init --initial-branch=main
fi

# Never let Windows checkouts rewrite LF -> CRLF; .gitattributes owns EOLs.
git config core.autocrlf false
git config core.eol lf

if ! git rev-parse --verify --quiet HEAD >/dev/null; then
  git commit --allow-empty -m "chore: initialize halmos.gg monorepo"
fi

if git rev-parse --verify --quiet "refs/heads/$BRANCH" >/dev/null; then
  git checkout "$BRANCH"
else
  git checkout -b "$BRANCH"
fi

echo "halmos.gg repo ready on branch $(git branch --show-current)"
