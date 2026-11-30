#!/usr/bin/env bash
# HTTP half of the end-to-end test; runs inside halmos/e2e-client (see e2e.sh).
#   bootstrap  register the admin-to-be
#   main       everything else (after the admin has been promoted)
set -euo pipefail

BASE="https://$DOMAIN"
fails=0
CODE=""
BODY=""

# req USER METHOD PATH [JSON] [extra curl args...]
req(){
  local who=$1 method=$2 path=$3 data=${4:-}
  shift $(( $# < 4 ? $# : 4 ))
  local args=(-sk --connect-to "$DOMAIN:443:nginx:443" -X "$method" -o /tmp/body -w '%{http_code}'
              -c "/tmp/$who.jar" -b "/tmp/$who.jar" -H 'Content-Type: application/json')
  [[ -n "$data" ]] && args+=(--data "$data")
  CODE="$(curl "${args[@]}" "$@" "$BASE$path")"
  BODY="$(cat /tmp/body)"
}

pass(){ echo "ok   $1"; }
fail(){ echo "FAIL $1 -> $CODE $BODY"; fails=$((fails+1)); }
code(){ if [[ "$CODE" == "$1" ]]; then pass "$2"; else fail "$2 (want HTTP $1)"; fi; }
field(){ jq -r "$1" <<<"$BODY"; }
has(){
  local got
  got="$(field "$1")"
  if [[ "$got" == "$2" ]]; then pass "$3"; else echo "FAIL $3: $1 = [$got], want [$2]"; fails=$((fails+1)); fi
}

modpow(){
  local b=$1 e=$2 m=$3 r=1
  b=$(( b % m ))
  while (( e > 0 )); do
    (( e & 1 )) && r=$(( r * b % m ))
    b=$(( b * b % m ))
    e=$(( e >> 1 ))
  done
  echo "$r"
}

# nginx admits one submission POST per second (burst 5); pace like a human.
submit(){
  sleep 1.1
  req "$1" POST /api/v1/submissions "$2"
}

wait_judged(){
  local who=$1 id=$2 attempt=${3:-1}
  for _ in $(seq 1 40); do
    req "$who" GET "/api/v1/submissions/$id"
    if [[ "$(field .submission.status)" == judged && "$(field .submission.attempt)" -ge "$attempt" ]]; then return 0; fi
    sleep 1
  done
  echo "FAIL submission $id never judged: $BODY"
  fails=$((fails+1))
}

iso(){ date -u -d "@$1" +%Y-%m-%dT%H:%M:%SZ; }

A="alice_$RUN"; B="bob_$RUN"; C="carol_$RUN"; D="dave_$RUN"
PW="correct-horse-battery"

if [[ "${1:-}" == bootstrap ]]; then
  req alice POST /api/v1/auth/register "{\"handle\":\"$A\",\"email\":\"$A@halmos.test\",\"password\":\"$PW\"}"
  code 201 "register the admin-to-be"
  exit $(( fails > 0 ))
fi

echo "== auth"
req alice POST /api/v1/auth/login "{\"login\":\"$A\",\"password\":\"$PW\"}"
code 200 "admin logs in"
has .user.role admin "role was promoted"
for u in "$B" "$C" "$D"; do
  who="${u%%_*}"
  req "$who" POST /api/v1/auth/register "{\"handle\":\"$u\",\"email\":\"$u@halmos.test\",\"password\":\"$PW\"}"
  code 201 "register $who"
done
req eve POST /api/v1/auth/register "{\"handle\":\"$B\",\"email\":\"other_$RUN@halmos.test\",\"password\":\"$PW\"}"
code 409 "duplicate handle is rejected"
req eve POST /api/v1/auth/register "{\"handle\":\"x\",\"email\":\"bad\",\"password\":\"short\"}"
code 400 "invalid registration is rejected"
req eve POST /api/v1/auth/login "{\"login\":\"$B\",\"password\":\"wrong-password\"}"
code 401 "wrong password is rejected"
req bob GET /api/v1/me
has .user.handle "$B" "session cookie identifies the user"

echo "== authoring"
P="e2e-$RUN-tower"
SLUG="e2e-$RUN"
req bob POST /api/v1/admin/problems "{\"slug\":\"$P\",\"title\":\"x\",\"statement_typst\":\"x\",\"kind\":\"numeric\"}"
code 403 "members cannot author problems"
req alice POST /api/v1/admin/problems "{\"slug\":\"$P\",\"title\":\"Modular Tower\",\"statement_typst\":\"Compute \$a^b mod p\$.\",\"kind\":\"numeric\",\"param_schema\":{\"a\":{\"type\":\"prime\",\"min\":24,\"max\":28}},\"solver_key\":\"modular_tower\"}"
code 400 "unsatisfiable param_schema is rejected"
req alice POST /api/v1/admin/problems "{\"slug\":\"$P\",\"title\":\"Modular Tower\",\"statement_typst\":\"Compute \$a^b mod p\$.\",\"kind\":\"numeric\",\"difficulty\":1200,\"tags\":[\"number-theory\"],\"param_schema\":{\"a\":{\"type\":\"int\",\"min\":2,\"max\":50},\"b\":{\"type\":\"int\",\"min\":1,\"max\":1000},\"p\":{\"type\":\"prime\",\"min\":1000,\"max\":100000}},\"solver_key\":\"modular_tower\"}"
code 201 "admin creates a numeric problem"
req alice PUT "/api/v1/admin/problems/$P/checkpoints/1" '{"label":"Sum","prompt_typst":"Closed form","master_expr":"n(n+1)/2 + a*n","variables":["n"],"points":3}'
code 200 "admin adds a checkpoint"
NOW="$(date +%s)"
END=$(( NOW + 45 ))
req alice POST /api/v1/admin/contests "{\"slug\":\"$SLUG\",\"title\":\"E2E Round\",\"starts_at\":\"$(iso $(( NOW - 60 )))\",\"ends_at\":\"$(iso $END)\",\"is_rated\":true,\"is_published\":true}"
code 201 "admin creates a running contest"
req alice PUT "/api/v1/admin/contests/$SLUG/problems/A" "{\"problem\":\"$P\",\"points\":100}"
code 200 "problem A is added to the contest"

echo "== contest"
req bob POST "/api/v1/contests/$SLUG/register"
code 200 "bob registers"
req carol POST "/api/v1/contests/$SLUG/register"
code 200 "carol registers"
req bob POST "/api/v1/contests/$SLUG/register" "" -H "Origin: https://evil.example"
code 403 "cross-origin POST is refused"
req anon GET "/api/v1/contests/$SLUG"
has '.contest.problems[0].slug' "$P" "started contest shows its problems"
has .contest.status running "contest is running"
req anon GET "/api/v1/problems/$P"
has '.problem.instance' null "anonymous viewers get no instance"
has '.problem.checkpoints[0].master_expr' null "reference expression is hidden"
req bob GET "/api/v1/problems/$P"
code 200 "bob opens the problem"
BA="$(field .problem.instance.params.a)"; BB="$(field .problem.instance.params.b)"; BP="$(field .problem.instance.params.p)"
req bob GET "/api/v1/problems/$P"
has .problem.instance.params.a "$BA" "instance parameters are stable"
req carol GET "/api/v1/problems/$P"
CA="$(field .problem.instance.params.a)"; CB="$(field .problem.instance.params.b)"; CP="$(field .problem.instance.params.p)"

submit bob "{\"problem\":\"$P\",\"payload\":\"1\"}"
code 403 "practice submissions are closed while the contest runs"
submit dave "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"payload\":\"1\"}"
code 403 "unregistered users cannot submit"
submit bob "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"kind\":\"proof\",\"payload\":\"x\"}"
code 400 "numeric problems do not take proofs"

submit bob "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"payload\":\"$(modpow "$BA" "$BB" "$BP")\"}"
code 201 "bob submits the correct answer"
S1="$(field .submission.id)"
submit carol "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"payload\":\"$(( $(modpow "$CA" "$CB" "$CP") + 1 ))\"}"
S2="$(field .submission.id)"
submit carol "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"checkpoint\":1,\"payload\":\"(n^2+n)/2 + ${CA}n\"}"
code 201 "carol submits a checkpoint"
S3="$(field .submission.id)"
submit bob "{\"problem\":\"$P\",\"contest\":\"$SLUG\",\"checkpoint\":1,\"payload\":\"n^2\"}"
S4="$(field .submission.id)"

wait_judged bob "$S1";   has .submission.verdict halmos "correct answer is a HALMOS"
wait_judged carol "$S2"; has .submission.verdict wrong_answer "off-by-one answer is wrong"
wait_judged carol "$S3"; has .submission.verdict halmos "equivalent closed form with carol's a is a HALMOS"
wait_judged bob "$S4";   has '.submission.details.witness | has("n")' true "wrong closed form reports a witness"
req carol GET "/api/v1/submissions/$S1"
code 404 "users cannot read each other's submissions"
req bob GET "/api/v1/submissions?contest=$SLUG"
has '.submissions | length' 2 "bob lists his contest submissions"

req anon GET "/api/v1/contests/$SLUG/standings"
has '.rows[0].handle' "$B" "bob leads the live standings"
has '.rows[0].score' 100 "a solved problem is worth its 100 points"
has '.rows[1].handle' "$C" "carol is second"
has '.rows[1].score' 42 "a 3/7 checkpoint earns 42 of 100 points"
has '.rows[1].cells.A.wrong' 1 "carol's wrong final answer is counted"
has '.rows[1].penalty' 0 "an unsolved problem adds no time penalty"

WS="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" --http1.1 --max-time 3 -o /dev/null -w '%{http_code}' \
  -H 'Connection: Upgrade' -H 'Upgrade: websocket' -H 'Sec-WebSocket-Version: 13' \
  -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' -H "Origin: $BASE" "$BASE/ws/events" || true)"
if [[ "$WS" == 101 ]]; then pass "WebSocket upgrade through nginx"; else CODE=$WS; fail "WebSocket upgrade through nginx"; fi
HSTS="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -D - -o /dev/null "$BASE/api/v1/contests" | tr -d '\r' | grep -ci '^strict-transport-security:' || true)"
if [[ "$HSTS" == 1 ]]; then pass "security headers on API responses"; else CODE=""; fail "security headers on API responses"; fi

echo "== finalize and ratings"
req bob GET /api/v1/admin/plagiarism
code 403 "members cannot moderate"
req alice GET /api/v1/admin/plagiarism
code 200 "admin lists plagiarism reports"
while (( $(date +%s) <= END + 1 )); do sleep 1; done
req alice POST "/api/v1/admin/contests/$SLUG/finalize"
if [[ "$CODE" == 200 || ( "$CODE" == 409 && "$BODY" == *already* ) ]]; then pass "contest finalized"; else fail "contest finalized"; fi
for _ in $(seq 1 40); do
  req anon GET "/api/v1/users/$B"
  [[ "$(field '.rating_history | length')" == 1 ]] && break
  sleep 1
done
has '.rating_history | length' 1 "halmosd applied Elo-MMR"
BR="$(field .user.rating)"
req anon GET "/api/v1/users/$C"
CR="$(field .user.rating)"
if (( BR > 1500 && CR < 1500 && BR - 1500 == 1500 - CR )); then pass "zero-sum ratings: bob $BR, carol $CR"; else CODE=""; fail "zero-sum ratings: bob $BR, carol $CR"; fi
# Every page of the board: a long-lived local stack has many earlier runs.
BOARD="[]"
for OFF in 0 100 200 300 400 500 600 700 800 900; do
  req anon GET "/api/v1/leaderboard?limit=100&offset=$OFF"
  PAGE="$(jq -c '[.users[].handle]' <<<"$BODY")"
  [[ "$PAGE" == "[]" ]] && break
  BOARD="$(jq -c --argjson p "$PAGE" '. + $p' <<<"$BOARD")"
done
if jq -e --arg b "$B" --arg c "$C" 'index($b) as $i | index($c) as $j | $i != null and ($j == null or $i < $j)' <<<"$BOARD" >/dev/null; then pass "leaderboard orders by rating"; else fail "leaderboard orders by rating"; fi
req anon GET "/api/v1/contests/$SLUG/standings"
has .final true "standings are marked final"

echo "== proof photos"
# upload USER FIELD... : multipart POST /api/v1/submissions (paced like submit).
upload(){
  local who=$1
  shift
  sleep 1.1
  local args=(-sk --connect-to "$DOMAIN:443:nginx:443" -X POST -o /tmp/body -w '%{http_code}'
              -c "/tmp/$who.jar" -b "/tmp/$who.jar")
  for f in "$@"; do args+=(-F "$f"); done
  CODE="$(curl "${args[@]}" "$BASE/api/v1/submissions")"
  BODY="$(cat /tmp/body)"
}
# A real 1x1 PNG, and a file that only pretends to be an image.
base64 -d > /tmp/page.png <<<'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=='
printf '%%PDF-1.7 not an image' > /tmp/fake.png
PP="e2e-$RUN-proof"
req alice POST /api/v1/admin/problems "{\"slug\":\"$PP\",\"title\":\"Prove it\",\"statement_typst\":\"Prove that \$sqrt(2)\$ is irrational.\",\"kind\":\"proof\",\"is_public\":true}"
code 201 "admin creates a proof problem"
upload bob "problem=$PP" "kind=proof" "photos=@/tmp/page.png;type=image/png" "photos=@/tmp/page.png;type=image/png"
code 201 "a proof is submitted as two photos"
has .submission.photos 2 "both photos are stored"
SP="$(field .submission.id)"
req bob GET "/api/v1/submissions/$SP"
has '.submission.photos | length' 2 "the submission lists its photos"
has '.submission.payload' "[2 photos attached]" "photo-only proofs get a placeholder payload"
PHOTO="$(field '.submission.photos[0].url')"
PCODE="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -b /tmp/bob.jar -o /tmp/photo -w '%{http_code} %{content_type}' "$BASE$PHOTO")"
if [[ "$PCODE" == "200 image/png" ]] && cmp -s <(head -c 8 /tmp/photo) <(head -c 8 /tmp/page.png); then pass "the author can view the photo"; else CODE=$PCODE; fail "the author can view the photo"; fi
PCODE="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -b /tmp/carol.jar -o /dev/null -w '%{http_code}' "$BASE$PHOTO")"
if [[ "$PCODE" == 404 ]]; then pass "other users cannot view the photo"; else CODE=$PCODE; fail "other users cannot view the photo"; fi
PCODE="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -b /tmp/alice.jar -o /dev/null -w '%{http_code}' "$BASE$PHOTO")"
if [[ "$PCODE" == 200 ]]; then pass "staff can view the photo"; else CODE=$PCODE; fail "staff can view the photo"; fi
upload bob "problem=$PP" "kind=proof" "photos=@/tmp/fake.png;type=image/png"
code 400 "a file that is not an image is rejected"
upload bob "problem=$PP" "kind=proof" "payload=see attached" "photos=@/tmp/page.png" "photos=@/tmp/page.png" "photos=@/tmp/page.png" "photos=@/tmp/page.png" "photos=@/tmp/page.png" "photos=@/tmp/page.png" "photos=@/tmp/page.png"
code 400 "more than six photos are rejected"
upload bob "problem=$P" "photos=@/tmp/page.png"
code 400 "photos are only accepted on proof problems"
req bob GET "/api/v1/submissions/$SP"
has .submission.status review "a proof on a problem without automatic checking waits for review"

echo "== phone photo handoff (docs/phone-handoff.md)"
# phone METHOD PATH [curl args...]: a phone request, with no cookie jar.
phone(){
  local method=$1 path=$2
  shift 2
  sleep 0.3  # nginx admits phone uploads at 30/min per address (burst 20)
  CODE="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -X "$method" -o /tmp/body -w '%{http_code}' "$@" "$BASE/api/v1/phone-upload$path")"
  BODY="$(cat /tmp/body)"
}
pcfetch(){  # pcfetch USER URL -> "status content-type"
  curl -sk --connect-to "$DOMAIN:443:nginx:443" -b "/tmp/$1.jar" -o /tmp/photo -w '%{http_code} %{content_type}' "$BASE$2"
}
req bob POST /api/v1/photo-handoffs "{\"problem\":\"$P\"}"
code 400 "phone links are only for proof problems"
req anon POST /api/v1/photo-handoffs "{\"problem\":\"$PP\"}"
code 401 "opening a phone link needs a signed-in user"
req bob POST /api/v1/photo-handoffs "{\"problem\":\"$PP\"}"
code 201 "the PC opens a phone upload link"
HID="$(field .handoff.id)"; TOK="$(field .handoff.token)"; HCODE="$(field .handoff.code)"
echo "log-check-token $TOK"  # e2e.sh greps the stack logs for it; revoked below
if [[ ${#TOK} -ge 40 && ${#HCODE} == 8 ]]; then pass "the link carries a long token and a short code"; else fail "token/code shape"; fi
has .handoff.max_photos 6 "the phone link has the usual photo limit"
phone GET "" -H "Authorization: Bearer $TOK"
code 200 "the phone opens the link with the token alone"
has .upload.photos 0 "no photos yet"
if [[ "$(field '.upload | keys | join(",")')" == "expires_at,max_photos,photos" ]]; then pass "the phone learns nothing beyond its upload status"; else fail "phone status exposes extra fields"; fi
phone GET ""
code 410 "no token, no access"
phone GET "" -H "Authorization: Bearer ${TOK}x"
code 410 "a wrong token is refused"
phone GET "" -b /tmp/bob.jar
code 410 "a session cookie does not open the phone page"
CODE="$(curl -sk --connect-to "$DOMAIN:443:nginx:443" -o /tmp/body -w '%{http_code}' -H "Authorization: Bearer $TOK" "$BASE/api/v1/submissions")"
BODY="$(cat /tmp/body)"
code 401 "the token is not a login: account data stays closed"
phone POST /photos -H "Authorization: Bearer $TOK" -H 'Content-Type: image/png' --data-binary @/tmp/page.png
code 201 "the phone uploads a photo"
has .photo.ordinal 1 "it is the first photo"
phone POST /photos -H "Authorization: Bearer $TOK" -H 'Content-Type: image/png' --data-binary @/tmp/fake.png
code 400 "a file that is not an image is refused, as on the PC"
head -c $((12 << 20)) /dev/zero > /tmp/huge.bin
phone POST /photos -H "Authorization: Bearer $TOK" -H 'Content-Type: image/jpeg' --data-binary @/tmp/huge.bin
if [[ "$CODE" == 413 ]]; then pass "an oversized photo is refused"; else fail "an oversized photo is refused (want 413)"; fi
req bob GET "/api/v1/photo-handoffs/$HID"
code 200 "the PC sees its session"
has '.handoff.photos | length' 1 "the photo is waiting for the PC"
has '.handoff | has("token")' false "the token is shown only once"
PCODE="$(pcfetch bob "/api/v1/photo-handoffs/$HID/photos/1")"
if [[ "$PCODE" == "200 image/png" ]] && cmp -s <(head -c 8 /tmp/photo) <(head -c 8 /tmp/page.png); then pass "the PC fetches the photo"; else CODE=$PCODE; fail "the PC fetches the photo"; fi
req carol GET "/api/v1/photo-handoffs/$HID"
code 410 "another user cannot see the session"
PCODE="$(pcfetch carol "/api/v1/photo-handoffs/$HID/photos/1")"
if [[ "$PCODE" == 410* ]]; then pass "another user cannot fetch its photos"; else CODE=$PCODE; fail "another user cannot fetch its photos"; fi
req carol DELETE "/api/v1/photo-handoffs/$HID"
req bob GET "/api/v1/photo-handoffs/$HID"
code 200 "another user cannot revoke it"
phone POST /redeem -H 'Content-Type: application/json' --data "{\"code\":\"${HCODE:0:4}-${HCODE:4}\"}"
code 200 "the short code is traded for a token"
TOK2="$(field .token)"
phone POST /redeem -H 'Content-Type: application/json' --data "{\"code\":\"$HCODE\"}"
code 404 "a code works once"
for n in 2 3 4 5 6; do
  phone POST /photos -H "Authorization: Bearer $TOK2" -H 'Content-Type: image/png' --data-binary @/tmp/page.png
  code 201 "photo $n is uploaded"
done
phone POST /photos -H "Authorization: Bearer $TOK" -H 'Content-Type: image/png' --data-binary @/tmp/page.png
code 409 "a seventh photo is refused"
pcfetch bob "/api/v1/photo-handoffs/$HID/photos/6" >/dev/null
cp /tmp/photo /tmp/fromphone.png
upload bob "problem=$PP" "kind=proof" "photos=@/tmp/fromphone.png;type=image/png"
code 201 "photos from the phone are submitted like any other"
req bob DELETE "/api/v1/photo-handoffs/$HID"
code 204 "sending the proof revokes the link"
phone GET "" -H "Authorization: Bearer $TOK"
code 410 "the token is dead after revoke"
phone GET "" -H "Authorization: Bearer $TOK2"
code 410 "so is the token traded for the code"
req bob GET "/api/v1/photo-handoffs/$HID"
code 410 "the waiting photos are gone"
req bob POST /api/v1/photo-handoffs "{\"problem\":\"$PP\"}"
OLD="$(field .handoff.token)"
req bob POST /api/v1/photo-handoffs "{\"problem\":\"$PP\"}"
phone GET "" -H "Authorization: Bearer $OLD"
code 410 "a new link replaces the user's previous one"
req bob DELETE "/api/v1/photo-handoffs/$(field .handoff.id)"

echo "== proof checking (docs/proof-engine.md)"
PA="e2e-$RUN-roots"
SPEC='{"variables":["x"],"hypotheses":["x^2 - 5x + 6 = 0"],"goal":"x = 2 or x = 3"}'
req alice POST /api/v1/admin/problems "{\"slug\":\"$PA\",\"title\":\"Roots\",\"statement_typst\":\"Solve \$x^2 - 5x + 6 = 0\$.\",\"kind\":\"proof\",\"is_public\":true,\"proof_spec\":$SPEC}"
code 201 "admin creates a proof problem with automatic checking"
req alice PUT "/api/v1/admin/problems/$PA/checkpoints/1" '{"label":"One root","prompt_typst":"Find one root.","master_expr":"x = 2","points":3}'
code 200 "admin adds a milestone"
req alice POST /api/v1/admin/problems "{\"slug\":\"e2e-$RUN-nospec\",\"title\":\"x\",\"statement_typst\":\"x\",\"kind\":\"numeric\",\"solver_key\":\"modular_tower\",\"proof_spec\":$SPEC}"
code 400 "a proof spec on a non-proof problem is rejected"
req alice POST /api/v1/admin/problems "{\"slug\":\"e2e-$RUN-nogoal\",\"title\":\"x\",\"statement_typst\":\"x\",\"kind\":\"proof\",\"proof_spec\":{\"hypotheses\":[]}}"
code 400 "a proof spec without a goal is rejected"
# Editing without the proof fields keeps them.
req alice PUT "/api/v1/admin/problems/$PA" "{\"title\":\"Roots of a quadratic\",\"statement_typst\":\"Solve \$x^2 - 5x + 6 = 0\$.\",\"kind\":\"proof\",\"is_public\":true}"
code 200 "admin edits the proof problem"
req alice GET "/api/v1/problems/$PA"
has .problem.proof_spec.goal "x = 2 or x = 3" "the proof spec survives an edit that leaves it out"
has .problem.proof_scoring milestones "milestone scoring by default"
req bob GET "/api/v1/problems/$PA"
has '.problem.checkpoints | length' 0 "contestants do not see the milestones"
has .problem.auto_checked true "contestants see that proofs are checked automatically"
submit bob "{\"problem\":\"$PA\",\"checkpoint\":1,\"payload\":\"x\"}"
code 400 "milestones cannot be submitted as checkpoints"

GOOD=$'Fie $x$ cu $x^2 - 5x + 6 = 0$.\nAtunci $(x - 2)(x - 3) = 0$.\nCazul 1: $x - 2 = 0$, deci $x = 2$.\nCazul 2: $x - 3 = 0$, deci $x = 3$.\nÎn ambele cazuri $x = 2$ sau $x = 3$.'
submit bob "$(jq -nc --arg p "$PA" --arg t "$GOOD" '{problem: $p, kind: "proof", payload: $t}')"
code 201 "a typed proof is queued for the judge"
has .submission.status queued "typed proofs go to the judge"
SG="$(field .submission.id)"
wait_judged bob "$SG"
has .submission.verdict halmos "a correct typed proof is a HALMOS"
has .submission.score 7 "it scores 7"
has '.submission.details.goal.reached' true "the report shows the goal reached"

BAD=$'Atunci $(x - 2)(x - 3) = 0$.\nCazul 1: $x - 2 = 0$, deci $x = 2$.\nCazul 2: $x - 3 = 0$, deci $x = 4$.'
submit carol "$(jq -nc --arg p "$PA" --arg t "$BAD" '{problem: $p, kind: "proof", payload: $t}')"
code 201 "a flawed typed proof is accepted for judging"
SB="$(field .submission.id)"
wait_judged carol "$SB"
has .submission.verdict partial "a proof that breaks after a milestone is partial"
has .submission.score 3 "it keeps the milestone's 3 points"
has '.submission.details.first_issue.line' 3 "the first wrong line is reported"
has '.submission.details.steps[4].witness.x' 3 "with x = 3 as the counterexample"

INEQ=$'Then $sin(x)^2 <= x^2$.'
submit dave "$(jq -nc --arg p "$PA" --arg t "$INEQ" '{problem: $p, kind: "proof", payload: $t}')"
SI="$(field .submission.id)"
for _ in $(seq 1 40); do
  req dave GET "/api/v1/submissions/$SI"
  [[ "$(field .submission.status)" == review ]] && break
  sleep 1
done
has .submission.status review "a step the engine cannot check sends the proof to review"
has '.submission.details.steps[0].reason' "could not verify this inequality from the facts known here" "the report says why"

echo "== number theory"
PN="e2e-$RUN-cubes"
req alice POST /api/v1/admin/problems "{\"slug\":\"$PN\",\"title\":\"Cubes\",\"statement_typst\":\"Prove that \$6 | n^3 - n\$.\",\"kind\":\"proof\",\"is_public\":true,\"proof_spec\":{\"goal\":\"6 | n^3 - n\",\"domain\":\"integer\"}}"
code 201 "admin creates a number theory proof problem"
req alice PUT "/api/v1/admin/problems/$PN/checkpoints/1" '{"label":"Parity","prompt_typst":"x","master_expr":"n^3 equiv n (mod 2)","points":2}'
code 200 "admin adds a congruence milestone"
req alice POST /api/v1/admin/problems "{\"slug\":\"e2e-$RUN-baddomain\",\"title\":\"x\",\"statement_typst\":\"x\",\"kind\":\"proof\",\"proof_spec\":{\"goal\":\"x = 1\",\"domain\":\"complex\"}}"
code 400 "an unknown proof domain is rejected"
NT_GOOD=$'$n^3 - n = (n - 1) n (n + 1)$.\nSo $6 | n^3 - n$.'
submit bob "$(jq -nc --arg p "$PN" --arg t "$NT_GOOD" '{problem: $p, kind: "proof", payload: $t}')"
SN="$(field .submission.id)"
wait_judged bob "$SN"
has .submission.verdict halmos "a congruence proof is checked on every residue and is a HALMOS"
has '.submission.details.steps[1].tactic' residues "the report names the residue check"
NT_BAD=$'Then $n^3 ≡ n (mod 2)$.\nSo $n^3 ≡ n + 1 (mod 3)$.'
submit dave "$(jq -nc --arg p "$PN" --arg t "$NT_BAD" '{problem: $p, kind: "proof", payload: $t}')"
SNB="$(field .submission.id)"
wait_judged dave "$SNB"
has .submission.verdict partial "a false congruence after a milestone is partial"
has .submission.score 2 "it keeps the congruence milestone's points"
has '.submission.details.steps[1].witness.n' 0 "with n = 0 as the counterexample"

echo "== inequalities"
PI="e2e-$RUN-amgm"
req alice POST /api/v1/admin/problems "{\"slug\":\"$PI\",\"title\":\"AM-GM\",\"statement_typst\":\"Prove that \$a^2 + b^2 + c^2 >= ab + bc + ca\$.\",\"kind\":\"proof\",\"is_public\":true,\"proof_spec\":{\"goal\":\"a^2 + b^2 + c^2 >= ab + bc + ca\",\"max_terms\":2}}"
code 201 "admin creates an inequality proof problem with a step limit"
req alice PUT "/api/v1/admin/problems/$PI/checkpoints/1" '{"label":"Two terms","prompt_typst":"x","master_expr":"a^2 + b^2 >= 2ab","points":2}'
code 200 "admin adds an inequality milestone"
req alice POST /api/v1/admin/problems "{\"slug\":\"e2e-$RUN-badterms\",\"title\":\"x\",\"statement_typst\":\"x\",\"kind\":\"proof\",\"proof_spec\":{\"goal\":\"x >= 0\",\"max_terms\":-3}}"
code 400 "a negative step limit is rejected"
IN_GOOD=$'Since $(a - b)^2 >= 0$, $a^2 + b^2 >= 2ab$.\nLikewise $b^2 + c^2 >= 2bc$ and $c^2 + a^2 >= 2ca$.\nAdding, $a^2 + b^2 + c^2 >= ab + bc + ca$.'
submit bob "$(jq -nc --arg p "$PI" --arg t "$IN_GOOD" '{problem: $p, kind: "proof", payload: $t}')"
SQ="$(field .submission.id)"
wait_judged bob "$SQ"
has .submission.verdict halmos "an inequality proof checked by certificates is a HALMOS"
has '.submission.details.steps[0].cert' "a^2 - 2ab + b^2 = (a - b)^2" "the report shows the sum of squares"
has '.submission.details.steps[4].tactic' sum "adding known inequalities is recognised"
IN_BAD=$'Since $(a - b)^2 >= 0$, $a^2 + b^2 >= 2ab$.\nSo $a^2 >= a$.'
submit dave "$(jq -nc --arg p "$PI" --arg t "$IN_BAD" '{problem: $p, kind: "proof", payload: $t}')"
SQB="$(field .submission.id)"
wait_judged dave "$SQB"
has .submission.verdict partial "a false inequality after a milestone is partial"
has .submission.score 2 "it keeps the inequality milestone's points"
has '.submission.details.steps[2].witness.a' 1/2 "with a = 1/2 as the counterexample"

echo "== beyond algebra"
PR="e2e-$RUN-sqrt2"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PR" '{slug: $s, title: "Root two", statement_typst: "Prove that $sqrt(2)$ is irrational.", kind: "proof", is_public: true, proof_spec: {goal: "sqrt(2) notin QQ"}}')"
code 201 "admin creates an irrationality proof problem"
SQRT2=$'Suppose, for contradiction, that $sqrt(2)$ is rational.\nThen $sqrt(2) = p/q$ with $p, q in ZZ$, $q > 0$ and $gcd(p, q) = 1$.\nSquaring, $p^2 = 2q^2$, so $2 | p$, since $2$ is prime.\nLet $p = 2k$. Then $q^2 = 2k^2$, so $2 | q$.\nThis contradicts $gcd(p, q) = 1$.\nTherefore $sqrt(2)$ is irrational.'
submit bob "$(jq -nc --arg p "$PR" --arg t "$SQRT2" '{problem: $p, kind: "proof", payload: $t}')"
SR="$(field .submission.id)"
wait_judged bob "$SR"
has .submission.verdict halmos "a proof by contradiction that sqrt(2) is irrational is a HALMOS"
has '[.submission.details.steps[].tactic] | index("contradiction") != null' true "the report shows the contradiction"
PG="e2e-$RUN-gauss"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PG" '{slug: $s, title: "Gauss", statement_typst: "Prove that $1 + 2 + ... + n = n(n+1)/2$.", kind: "proof", is_public: true, proof_spec: {hypotheses: ["n >= 1"], goal: "1 + 2 + ... + n = n(n+1)/2", domain: "integer"}}')"
code 201 "admin creates an induction proof problem"
GAUSS=$'We prove it by induction on $n$.\nBase case: $n = 1$: $1 = 1 dot 2/2$.\nInductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some $k >= 1$.\nThen $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.'
submit bob "$(jq -nc --arg p "$PG" --arg t "$GAUSS" '{problem: $p, kind: "proof", payload: $t}')"
SG="$(field .submission.id)"
wait_judged bob "$SG"
has .submission.verdict halmos "a proof by induction is a HALMOS"
has '[.submission.details.steps[].tactic] | index("induction") != null' true "the report shows the induction"
PF="e2e-$RUN-cauchy"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PF" '{slug: $s, title: "Cauchy", statement_typst: "f(x + y) = f(x) + f(y). Prove f(0) = 0.", kind: "proof", is_public: true, proof_spec: {hypotheses: ["f(x + y) = f(x) + f(y)"], goal: "f(0) = 0", functions: ["f"], forall: ["x", "y"]}}')"
code 201 "admin creates a functional equation problem"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "e2e-$RUN-badfn" '{slug: $s, title: "x", statement_typst: "x", kind: "proof", proof_spec: {goal: "f(0) = 0", functions: ["fg"]}}')"
code 400 "a function name that is not a single letter is rejected"
CAUCHY=$'Setting $x = y = 0$ gives $f(0) = 2 f(0)$, so $f(0) = 0$.'
submit bob "$(jq -nc --arg p "$PF" --arg t "$CAUCHY" '{problem: $p, kind: "proof", payload: $t}')"
SF="$(field .submission.id)"
wait_judged bob "$SF"
has .submission.verdict halmos "a substitution into a functional equation is a HALMOS"
has '.submission.details.steps[0].reason' "substitutes x = 0, y = 0 into the hypothesis" "the report names the substitution"
PS="e2e-$RUN-statement"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PS" '{slug: $s, title: "Root two again", statement_typst: "Prove that $sqrt(2)$ is irrational.", kind: "proof", is_public: true}')"
code 201 "admin creates a proof problem with no proof setup"
req bob GET "/api/v1/problems/$PS"
has .problem.auto_checked true "a statement that asks for a proof is checked automatically"
submit bob "$(jq -nc --arg p "$PS" --arg t "$SQRT2" '{problem: $p, kind: "proof", payload: $t}')"
SS="$(field .submission.id)"
wait_judged bob "$SS"
has .submission.verdict halmos "with no setup, the proof is checked against the statement's claim"
has .submission.details.spec_from_statement.goal "(sqrt(2)) notin QQ" "the report says what was read from the statement"
BARE="${SQRT2/, since \$2\$ is prime/}"
submit carol "$(jq -nc --arg p "$PS" --arg t "$BARE" '{problem: $p, kind: "proof", payload: $t}')"
SE="$(field .submission.id)"
wait_judged carol "$SE"
has .submission.verdict partial "p^2 even, so p even, with no reason given is not a full score"
has .submission.score 5 "the rubric takes 2 points for Euclid's lemma used without its reason"
has '.submission.details.deductions[0].line' 3 "the report names the step that uses it"

PX="e2e-$RUN-exists"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PX" '{slug: $s, title: "Two squares", statement_typst: "Prove that there exist integers $a, b$ such that $a^2 + b^2 = 5$.", kind: "proof", is_public: true}')"
code 201 "admin creates an existence problem with no proof setup"
EXISTS=$'Take $a = 1$ and $b = 2$.\nThen $a^2 + b^2 = 5$.'
submit dave "$(jq -nc --arg p "$PX" --arg t "$EXISTS" '{problem: $p, kind: "proof", payload: $t}')"
SX="$(field .submission.id)"
wait_judged dave "$SX"
has .submission.verdict halmos "an existence claim proved by witnesses is a HALMOS"
has .submission.details.goal.witnesses "a = 1, b = 2" "the report names the witnesses"

PT="e2e-$RUN-triple"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PT" '{slug: $s, title: "Triple angle", statement_typst: "Prove that $sin 3x = 3 sin x - 4 sin^3 x$.", kind: "proof", is_public: true}')"
code 201 "admin creates a trigonometry problem with no proof setup"
TRIPLE=$'Then $sin 3x = sin(2x + x) = sin 2x cos x + cos 2x sin x$.\nSo $sin 3x = 2 sin x cos^2 x + (1 - 2 sin^2 x) sin x = 3 sin x - 4 sin^3 x$.'
submit carol "$(jq -nc --arg p "$PT" --arg t "$TRIPLE" '{problem: $p, kind: "proof", payload: $t}')"
STR="$(field .submission.id)"
wait_judged carol "$STR"
has .submission.verdict halmos "a trigonometric identity proved in steps is a HALMOS"

PL="e2e-$RUN-log"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PL" '{slug: $s, title: "Logarithms", statement_typst: "Let $a, b, c$ be positive real numbers with $a != 1$. Prove that $log_a (b c) = log_a b + log_a c$.", kind: "proof", is_public: true}')"
code 201 "admin creates a logarithm problem with no proof setup"
LOGS=$'Then $log_a (b c) = ln(b c) / ln a = (ln b + ln c) / ln a$.\nSo $log_a (b c) = log_a b + log_a c$.'
submit dave "$(jq -nc --arg p "$PL" --arg t "$LOGS" '{problem: $p, kind: "proof", payload: $t}')"
SL="$(field .submission.id)"
wait_judged dave "$SL"
has .submission.verdict halmos "a logarithm identity proved in steps is a HALMOS"

PO="e2e-$RUN-orthocenter"
OSPEC='{"complex":["a","b","c"],"hypotheses":["abs(a) = 1","abs(b) = 1","abs(c) = 1"],"goal":"(b + c)/(b - c) + conj((b + c)/(b - c)) = 0"}'
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PO" --argjson spec "$OSPEC" '{slug: $s, title: "Orthocenter", statement_typst: "The points $a, b, c$ lie on the unit circle and $h = a + b + c$. Prove that $A H perp B C$.", kind: "proof", is_public: true, proof_spec: $spec}')"
code 201 "admin creates a complex-number geometry problem"
ORTH=$'Let $h = a + b + c$, so $h - a = b + c$.\nThen $(b + c)/(b - c) + conj((b + c)/(b - c)) = 0$.'
submit carol "$(jq -nc --arg p "$PO" --arg t "$ORTH" '{problem: $p, kind: "proof", payload: $t}')"
SO="$(field .submission.id)"
wait_judged carol "$SO"
has .submission.verdict halmos "a complex-number proof on the unit circle is a HALMOS"

PAG="e2e-$RUN-amgm-root"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PAG" '{slug: $s, title: "AM-GM", statement_typst: "Let $a, b, c$ be positive real numbers with $a b c = 1$. Prove that $a + b + c >= 3$.", kind: "proof", is_public: true}')"
code 201 "admin creates an AM-GM problem with no proof setup"
AMGM=$'By AM-GM, $a + b + c >= 3 root(3, a b c) = 3$.'
submit dave "$(jq -nc --arg p "$PAG" --arg t "$AMGM" '{problem: $p, kind: "proof", payload: $t}')"
SA="$(field .submission.id)"
wait_judged dave "$SA"
has .submission.verdict halmos "AM-GM with a cube root is a HALMOS"
has '[.submission.details.steps[].tactic] | index("roots") != null' true "the report names the roots tactic"

PF="e2e-$RUN-fermat"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PF" '{slug: $s, title: "Fermat", statement_typst: "Let $p$ be a prime and let $a$ be an integer. Prove that $a^p - a$ is divisible by $p$.", kind: "proof", is_public: true}')"
code 201 "admin creates a Fermat problem with no proof setup"
FERMAT=$'By Fermat\'s little theorem, $a^p ≡ a (mod p)$, so $p | a^p - a$.'
submit carol "$(jq -nc --arg p "$PF" --arg t "$FERMAT" '{problem: $p, kind: "proof", payload: $t}')"
SF="$(field .submission.id)"
wait_judged carol "$SF"
has .submission.verdict halmos "Fermat's little theorem modulo a prime is a HALMOS"

PQ="e2e-$RUN-findall"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PQ" '{slug: $s, title: "Find all", statement_typst: "Find all real numbers $x$ such that $x^2 - 5x + 6 = 0$.", kind: "proof", is_public: true}')"
code 201 "admin creates a find-all problem with no proof setup"
ANS=$'Then $(x - 2)(x - 3) = 0$, so $x = 2$ or $x = 3$.'
submit dave "$(jq -nc --arg p "$PQ" --arg t "$ANS" '{problem: $p, kind: "proof", payload: $t}')"
SQA="$(field .submission.id)"
wait_judged dave "$SQA"
has .submission.verdict halmos "a find-all answer derived and checked is a HALMOS"
has .submission.details.goal.answer "x = 2 or x = 3" "the report shows the answer"

PM="e2e-$RUN-minimum"
req alice POST /api/v1/admin/problems "$(jq -nc --arg s "$PM" '{slug: $s, title: "Minimum", statement_typst: "Find the minimum of $x^2 - 2x + 3$.", kind: "proof", is_public: true}')"
code 201 "admin creates a minimum problem with no proof setup"
MIN=$'Then $x^2 - 2x + 3 = (x - 1)^2 + 2 >= 2$, with equality for $x = 1$.'
submit carol "$(jq -nc --arg p "$PM" --arg t "$MIN" '{problem: $p, kind: "proof", payload: $t}')"
SMN="$(field .submission.id)"
wait_judged carol "$SMN"
has .submission.verdict halmos "a minimum with its point of equality is a HALMOS"
has .submission.details.goal.answer "minimum 2" "the report shows the minimum"
has '.submission.details.graph' null "contestants do not get the parse tree"
req alice GET "/api/v1/submissions/$SA"
has '.submission.details.graph.claims[0].math' "a + b + c >= 3 root(3, a b c) = 3" "staff get the parse tree of the proof"

echo "== admin panel"
req alice GET /api/v1/admin/overview
code 200 "admin opens the overview"
if (( $(field .overview.review) >= 1 )); then pass "the overview counts proofs in review"; else fail "the overview counts proofs in review"; fi
req bob GET /api/v1/admin/overview
code 403 "members cannot open the admin panel"
req alice GET "/api/v1/admin/judge-stats?days=7"
code 200 "staff open the judge statistics"
has .days 7 "for the window asked for"
if (( $(field .totals.submitted) >= 3 )); then pass "they count this run's proofs"; else fail "they count this run's proofs"; fi
if (( $(field .totals.waiting) >= 1 )); then pass "including the proof in review"; else fail "including the proof in review"; fi
if (( $(field '.verdicts | map(select(.key == "halmos")) | .[0].count') >= 1 )); then pass "and the verdicts of judged proofs"; else fail "and the verdicts of judged proofs"; fi
if (( $(field '.tactics | length') >= 1 )); then pass "and how steps were verified"; else fail "and how steps were verified"; fi
req alice GET "/api/v1/admin/judge-stats?days=0"
code 200 "all time works too"
req bob GET /api/v1/admin/judge-stats
code 403 "members cannot open the judge statistics"

# Try the judge: a sample proof against an unsaved setup, nothing stored.
TRY_SPEC='{"hypotheses":["a > 0","b > 0"],"goal":"a/b + b/a >= 2"}'
req alice POST /api/v1/admin/try-proof "$(jq -nc --argjson s "$TRY_SPEC" \
  '{proof_spec: $s, proof: "By AM-GM, $a/b + b/a >= 2 sqrt(a/b * b/a) = 2$."}')"
code 200 "staff try a proof against an unsaved setup"
has .verdict halmos "the judge accepts the sample proof"
has '.report.steps[0].status' ok "and reports its steps"
req alice POST /api/v1/admin/try-proof "$(jq -nc --argjson s "$TRY_SPEC" \
  '{proof_spec: $s, proof: "So $a/b + b/a >= 3$."}')"
has .verdict wrong_answer "a false sample proof is wrong"
req alice POST /api/v1/admin/try-proof '{"statement_typst":"Prove that $sqrt(2)$ is irrational.","proof":"Assume $sqrt(2) = p/q$."}'
code 200 "with no spec, the goal is read from the statement"
has '.report.spec_from_statement.goal' "(sqrt(2)) notin QQ" "and the report says which"
req alice POST /api/v1/admin/try-proof '{"proof_spec":{"hypotheses":[]},"proof":"$x = 1$"}'
code 400 "a spec without a goal is refused, as on saving"
req alice POST /api/v1/admin/try-proof "$(jq -nc --argjson s "$TRY_SPEC" '{proof_spec: $s, proof: "  "}')"
code 400 "an empty proof is refused"
req bob POST /api/v1/admin/try-proof "$(jq -nc --argjson s "$TRY_SPEC" '{proof_spec: $s, proof: "x"}')"
code 403 "members cannot try the judge"
req alice GET "/api/v1/admin/problems?q=$PA"
has '.problems[0].slug' "$PA" "problem search finds the proof problem, public or not"
has '.problems[0].auto_checked' true "and shows that it is checked automatically"
req alice GET "/api/v1/admin/submissions?status=review&problem=$PA"
has '.submissions[0].id' "$SI" "submission filters find the proof in review"

req bob POST "/api/v1/admin/reviews/$SI" '{"accept_lines":[1]}'
code 403 "members cannot review proofs"
req alice POST "/api/v1/admin/reviews/$SI" '{"accept_lines":[1]}'
code 202 "staff accept the flagged line"
wait_judged dave "$SI"
has .submission.verdict unproven_goal "with the line accepted the proof is judged: correct, but it never states the goal"
has '.submission.details.steps[0].tactic' accepted "the report marks the accepted line"
has '.submission.reviews[0].accepted_lines[0]' 1 "the review history records the decision"
req alice POST "/api/v1/admin/reviews/$SI" '{"verdict":"partial","score":7}'
code 400 "a grade must fit its verdict's score range"
req alice POST "/api/v1/admin/reviews/$SI" '{"verdict":"partial","score":2,"note":"Right idea, no conclusion."}'
code 202 "staff grade the proof"
wait_judged dave "$SI" 2
has .submission.verdict partial "the grade becomes the verdict"
has .submission.score 2 "with the reviewer's score"
has '.submission.details.review.note' "Right idea, no conclusion." "the contestant sees the reviewer's note"
req alice POST /api/v1/admin/submissions/rejudge "{\"ids\":[$SI,$SG]}"
code 202 "admin rejudges two submissions at once"
has .requeued 2 "both are re-queued"
wait_judged dave "$SI" 3
has .submission.verdict partial "a rejudge keeps the reviewer's grade"
wait_judged bob "$SG" 2
req alice POST "/api/v1/admin/problems/$PA/rejudge"
code 202 "admin rejudges every submission of a problem"
if (( $(field .requeued) >= 3 )); then pass "the whole problem is re-queued"; else fail "the whole problem is re-queued"; fi

req alice PUT "/api/v1/admin/problems/$PA/checkpoints/2" '{"label":"Other root","prompt_typst":"x","master_expr":"x = 3","points":2}'
code 200 "admin adds a second milestone"
req alice DELETE "/api/v1/admin/problems/$PA/checkpoints/2"
code 204 "an unused milestone can be deleted"
req alice DELETE "/api/v1/admin/problems/$P/checkpoints/1"
code 409 "a checkpoint with submissions cannot be deleted"
req alice PUT "/api/v1/admin/contests/$SLUG/problems/B" "{\"problem\":\"$PP\",\"points\":50}"
code 200 "admin adds a second contest problem"
req alice DELETE "/api/v1/admin/contests/$SLUG/problems/B"
code 204 "a contest problem without submissions can be removed"
req alice DELETE "/api/v1/admin/contests/$SLUG/problems/A"
code 409 "a contest problem with submissions cannot be removed"

req alice GET "/api/v1/admin/users?q=$D"
has '.users[0].handle' "$D" "admin finds a user"
req alice PUT "/api/v1/admin/users/$D" '{"role":"setter"}'
code 200 "admin makes them a setter"
req dave GET /api/v1/me
has .user.role setter "the new role applies to their session at once"
req dave GET /api/v1/admin/overview
code 200 "setters can open the admin panel"
req dave GET /api/v1/admin/users
code 403 "setters cannot manage users"
req alice PUT "/api/v1/admin/users/$A" '{"role":"member"}'
code 400 "admins cannot demote themselves"
req alice PUT "/api/v1/admin/users/$D" '{"banned":true}'
code 200 "admin bans a user"
req dave GET /api/v1/me
has .user null "a banned user's session stops working"
req alice PUT "/api/v1/admin/users/$D" '{"banned":false,"role":"member"}'
code 200 "admin unbans them"
req dave GET /api/v1/me
has .user.role member "after the unban their session works again"

echo "== moderation and logout"
req alice POST "/api/v1/admin/submissions/$S2/rejudge"
code 202 "admin rejudges a submission"
wait_judged carol "$S2" 2
has .submission.attempt 2 "rejudge produced attempt 2"
limited=0
for _ in $(seq 1 10); do
  req dave POST /api/v1/submissions '{}'
  if [[ "$CODE" == 429 && "$(field .error.code)" == rate_limited ]]; then limited=1; break; fi
done
if (( limited )); then pass "submission bursts get a JSON 429 from nginx"; else fail "submission bursts get a JSON 429 from nginx"; fi
req bob POST /api/v1/auth/logout
code 204 "logout"
req bob GET /api/v1/me
has .user null "session is gone after logout"

echo "e2e http: $fails failure(s)"
exit $(( fails > 0 ))
