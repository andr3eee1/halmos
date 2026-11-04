#!/usr/bin/env bash
# Issues a self-signed certificate in the Let's Encrypt directory layout so
# nginx can start before real certificates exist (local development, CI, and
# the first boot of a fresh VPS before certbot runs).
#
#   bash docker/scripts/gen-dev-certs.sh [domain] [out_dir]
#
# Writes <out_dir>/live/<domain>/{fullchain,privkey}.pem
# (defaults: domain from docker/.env or "localhost", out_dir docker/certs).
set -euo pipefail

# Git Bash on Windows would otherwise rewrite "/CN=..." into a filesystem path
# (only that argument is excluded; file paths must still be converted).
export MSYS2_ARG_CONV_EXCL="/CN="

DOCKER_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

domain="${1:-}"
if [[ -z "$domain" && -f "$DOCKER_DIR/.env" ]]; then
  domain="$(sed -n 's/^HALMOS_DOMAIN=//p' "$DOCKER_DIR/.env" | tail -n 1)"
fi
domain="${domain:-localhost}"
out_dir="${2:-$DOCKER_DIR/certs}"
live="$out_dir/live/$domain"

if [[ -f "$live/fullchain.pem" && -f "$live/privkey.pem" ]]; then
  echo "certificate already present in $live"
  exit 0
fi

mkdir -p "$live"
openssl req -x509 -nodes -newkey rsa:2048 -sha256 -days 30 \
  -subj "/CN=$domain" \
  -addext "subjectAltName=DNS:$domain,DNS:www.$domain" \
  -keyout "$live/privkey.pem" \
  -out "$live/fullchain.pem"
chmod 600 "$live/privkey.pem"
echo "self-signed certificate for $domain written to $live (valid 30 days)"
