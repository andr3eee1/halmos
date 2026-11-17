#!/usr/bin/env bash
# The coverage report of the judge (issue #35, step 4): every solution of
# engine-cpp/tests/corpus.txt through a release build of the checker, then
# a summary in the terminal and a full PDF report compiled with Typst.
#
#   bash scripts/coverage.sh            # the rules alone (the model is off)
#   bash scripts/coverage.sh --reader   # with the judge-reader model too
#
# Writes .verify/coverage/: coverage.json (one record per solution),
# coverage.txt (the terminal summary), coverage.pdf (the report) and
# history.jsonl (the headline numbers of every run, for the trend chart).
# Fails when a solution gets another verdict than its label, above all a
# false HALMOS. --reader needs the judge-reader service up (`--profile
# reader`, after docker/scripts/fetch-reader-model.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/.verify/coverage"
PROJECT="${HALMOS_PROJECT:-halmos}"
TYPST_IMAGE="ghcr.io/typst/typst:v0.12.0"
READER=0
for arg in "$@"; do
  [[ "$arg" == "--reader" ]] && READER=1
done
mkdir -p "$OUT"
rm -f "$OUT/coverage.json" "$OUT/coverage.txt" "$OUT/summary.json" "$OUT/coverage.pdf"

# Docker on Windows (Git Bash) needs native paths; elsewhere this is plain pwd.
native(){ (cd "$1" && (pwd -W 2>/dev/null || pwd)); }
ENGINE="$(native "$ROOT/engine-cpp")"

# A release build (real timings), its build directory kept in a volume so
# reruns compile only what changed.
docker build -q --target build -t halmos/halmosd-build "$ENGINE" >/dev/null
net=() env=()
if [[ $READER == 1 ]]; then
  net=(--network "${PROJECT}_backend")
  env=(-e READER_URL=http://judge-reader:8080)
fi
rc=0
MSYS_NO_PATHCONV=1 docker run --rm "${net[@]}" "${env[@]}" -e HALMOS_COVERAGE=/out \
  -v "$ENGINE:/work" -v "$(native "$OUT"):/out" -v halmos-release-build:/tmp/rel \
  halmos/halmosd-build sh -c '
    cmake -S /work -B /tmp/rel -DCMAKE_BUILD_TYPE=Release -DHALMOS_BUILD_DAEMON=OFF >/dev/null &&
    cmake --build /tmp/rel -j8 --target halmos_tests >/dev/null && /tmp/rel/halmos_tests corpus' || rc=$?
[[ -f "$OUT/coverage.json" ]] || { echo "coverage: the corpus run wrote no report" >&2; exit 1; }

# The run's headline numbers, with when and where it ran, for the trend.
sha="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
branch="$(git -C "$ROOT" rev-parse --abbrev-ref HEAD 2>/dev/null || echo unknown)"
dirty=false
[[ -n "$(git -C "$ROOT" status --porcelain 2>/dev/null)" ]] && dirty=true
date="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
meta="{\"date\":\"$date\",\"commit\":\"$sha\",\"branch\":\"$branch\",\"dirty\":$dirty}"
summary="$(tr -d '\n' <"$OUT/summary.json")"
echo "{\"run\":$meta,\"summary\":$summary}" >>"$OUT/history.jsonl"

# Everything the report shows, in one file for Typst: this run, and the
# last 30 runs of the history.
{
  printf '{"run":%s,"coverage":' "$meta"
  cat "$OUT/coverage.json"
  printf ',"history":['
  tail -n 30 "$OUT/history.jsonl" | paste -sd, -
  printf ']}\n'
} >"$OUT/report-data.json"

cat "$OUT/coverage.txt"

if MSYS_NO_PATHCONV=1 docker run --rm -v "$(native "$ROOT"):/repo" "$TYPST_IMAGE" \
  compile --root /repo --input data=/.verify/coverage/report-data.json \
  /repo/scripts/coverage/report.typ /repo/.verify/coverage/coverage.pdf; then
  echo "  report          .verify/coverage/coverage.pdf"
else
  echo "coverage: the PDF report did not compile" >&2
  rc=1
fi
exit $rc
