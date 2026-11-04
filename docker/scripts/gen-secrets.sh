#!/usr/bin/env bash
# Creates docker/.env from docker/.env.example, filling every empty secret with
# 32 random bytes of hex. Refuses to overwrite an existing .env unless --force.
#
#   bash docker/scripts/gen-secrets.sh [--force] [domain]
set -euo pipefail

DOCKER_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXAMPLE="$DOCKER_DIR/.env.example"
TARGET="$DOCKER_DIR/.env"

force=0
domain=""
for arg in "$@"; do
  case "$arg" in
    --force) force=1 ;;
    -*) echo "unknown option: $arg" >&2; exit 2 ;;
    *) domain="$arg" ;;
  esac
done

if [[ -f "$TARGET" && $force -eq 0 ]]; then
  echo "$TARGET already exists (use --force to regenerate all secrets)" >&2
  exit 1
fi

secrets=(POSTGRES_PASSWORD HALMOS_API_DB_PASSWORD HALMOS_JUDGE_DB_PASSWORD REDIS_PASSWORD SEED_HMAC_KEY SESSION_SECRET)

tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

while IFS= read -r line || [[ -n "$line" ]]; do
  key="${line%%=*}"
  if [[ "$line" == *=* && "$line" != \#* ]]; then
    for s in "${secrets[@]}"; do
      if [[ "$key" == "$s" && "$line" == "$key=" ]]; then
        line="$key=$(openssl rand -hex 32)"
      fi
    done
    if [[ -n "$domain" && "$key" == "HALMOS_DOMAIN" ]]; then
      line="HALMOS_DOMAIN=$domain"
    fi
  fi
  printf '%s\n' "$line" >> "$tmp"
done < "$EXAMPLE"

mv "$tmp" "$TARGET"
trap - EXIT
chmod 600 "$TARGET"
echo "wrote $TARGET"
