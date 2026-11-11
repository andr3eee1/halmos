#!/usr/bin/env bash
# Downloads the optional proof reader's model (issue #35) into the Docker
# volume the judge-reader service reads, and checks it against its pinned
# SHA-256. The judge works without it; see docs/proof-reader.md.
#
#   bash docker/scripts/fetch-reader-model.sh
#
# Qwen2.5-1.5B-Instruct, GGUF Q4_K_M, Apache-2.0, about 1.1 GB.
set -euo pipefail

PROJECT="${HALMOS_PROJECT:-halmos}"
VOLUME="${PROJECT}_readermodels"
FILE="qwen2.5-1.5b-instruct-q4_k_m.gguf"
URL="https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/$FILE"
SHA256="6a1a2eb6d15622bf3c96857206351ba97e1af16c30d7a74ee38970e434e9407e"

docker volume create "$VOLUME" >/dev/null
# The download goes to a temporary name and is moved into place only once
# its checksum matches, so a half-finished or altered file is never served.
MSYS_NO_PATHCONV=1 docker run --rm --user 0 -v "$VOLUME:/models" curlimages/curl:8.10.1 sh -c "
  set -e
  if [ -f /models/$FILE ] && echo '$SHA256  /models/$FILE' | sha256sum -c - >/dev/null 2>&1; then
    echo 'model already present: $FILE'
    exit 0
  fi
  curl -fL --retry 3 -o /models/$FILE.part '$URL'
  echo '$SHA256  /models/$FILE.part' | sha256sum -c -
  mv /models/$FILE.part /models/$FILE
  echo 'model ready: $FILE'
"
