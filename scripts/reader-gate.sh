#!/usr/bin/env bash
# The soundness gate of the optional proof reader (docs/proof-reader.md):
# every solution of engine-cpp/tests/corpus.txt is checked with the reader
# on, and the run fails if one gets a different verdict than without it or
# a solution expected to fail becomes HALMOS.
#
#   bash scripts/reader-gate.sh
#
# Needs the judge-reader service up (`--profile reader`, after
# docker/scripts/fetch-reader-model.sh) and the halmosd build image.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
native(){ (cd "$1" && (pwd -W 2>/dev/null || pwd)); }
PROJECT="${HALMOS_PROJECT:-halmos}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# One spec, expectation and proof file per corpus entry.
awk -v dir="$WORK" '
/^=== / { name = substr($0, 5); body = 0; next }
name != "" && /^spec: / { sub(/^spec: /, ""); print > (dir "/" name ".spec"); close(dir "/" name ".spec"); next }
name != "" && /^expect: / { sub(/^expect: /, ""); print > (dir "/" name ".exp"); close(dir "/" name ".exp"); body = 1; next }
body && /^#/ { next }
body { print >> (dir "/" name ".txt"); close(dir "/" name ".txt") }
' "$ROOT/engine-cpp/tests/corpus.txt"

cat > "$WORK/run.sh" <<'EOF'
#!/bin/sh
cd /w
for s in *.spec; do
  n=${s%.spec}
  out=$(/usr/local/bin/halmosd check-proof "$(cat "$s")" < "$n.txt")
  v=$(echo "$out" | grep -o '"verdict":"[a-z_]*"' | head -1 | cut -d'"' -f4)
  if echo "$out" | grep -q '"review":true'; then v=review; fi
  read=$(echo "$out" | grep -o '"read":[0-9]*' | cut -d: -f2)
  echo "$n|$(cat "$n.exp")|$v|${read:-0}"
done
EOF

docker build -q -t halmos/halmosd:gate "$ROOT/engine-cpp" >/dev/null
MSYS_NO_PATHCONV=1 docker run --rm --network "${PROJECT}_backend" \
  -e READER_URL=http://judge-reader:8080 -v "$(native "$WORK"):/w" \
  --entrypoint sh halmos/halmosd:gate /w/run.sh >"$WORK/result.txt"

awk -F'|' '
{ n++; read += $4 }
$2 != $3 { diff++; print "differs: " $1 " expected " $2 ", got " $3 }
$3 == "halmos" && $2 != "halmos" { bad++; print "FALSE HALMOS: " $1 }
END {
  printf "reader gate: %d solutions, %d lines read, %d differ, %d false HALMOS\n", n, read, diff, bad
  exit (diff > 0 || bad > 0)
}' "$WORK/result.txt"
