#!/usr/bin/env bash
# End-to-end test of halmosd against the real compose stack (postgres, redis,
# judge-worker). Seeds fixtures with a unique run suffix, pushes jobs through
# Redis, and asserts what halmosd wrote back under the halmos_judge role.
#
#   bash engine-cpp/tests/integration.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# The suites run against their own stack (docker/docker-compose.test.yml):
# its own database, so test data never lands in the dev stack's.
PROJECT="${HALMOS_TEST_PROJECT:-halmos-test}"
COMPOSE=(docker compose -p "$PROJECT" -f "$ROOT/docker/docker-compose.yml"
  -f "$ROOT/docker/docker-compose.test.yml")
RUN="$(date +%s)$RANDOM"
HASH='$argon2id$v=19$m=65536,t=3,p=4$c2FsdHNhbHQ$aGFzaGhhc2g'
fails=0

[[ -f "$ROOT/docker/.env" ]] || bash "$ROOT/docker/scripts/gen-secrets.sh" halmos.test

sql(){
  "${COMPOSE[@]}" exec -T postgres sh -c \
    'psql -X -v ON_ERROR_STOP=1 -qAt -U "$POSTGRES_USER" -d "$POSTGRES_DB" -v run="$1" -v hash="$2"' _ "$RUN" "$HASH"
}
rcli(){ "${COMPOSE[@]}" exec -T redis redis-cli "$@"; }

wait_for(){
  for _ in $(seq 1 60); do
    [[ "$(sql <<<"SELECT $1")" == t ]] && return 0
    sleep 1
  done
  echo "timeout waiting for: $1" >&2
  "${COMPOSE[@]}" logs --tail 80 judge-worker >&2
  exit 1
}

expect(){
  local got
  got="$(sql <<<"$1")"
  if [[ "$got" == "$2" ]]; then echo "ok   $3"; else echo "FAIL $3: got [$got], want [$2]"; fails=$((fails+1)); fi
}

echo "== starting postgres, redis, judge-worker"
# scripts/verify.sh starts the stack once for every suite (HALMOS_STACK_UP=1).
[[ -n "${HALMOS_STACK_UP:-}" ]] || "${COMPOSE[@]}" up -d --build --wait postgres redis judge-worker

echo "== seeding fixtures (run $RUN)"
declare -A id
while IFS='=' read -r k v; do [[ -n "$k" ]] && id[$k]="$v"; done < <(sql <<'SQL'
INSERT INTO users (handle, email, password_hash) VALUES
  ('it' || :'run' || 'a', 'a' || :'run' || '@halmos.test', :'hash'),
  ('it' || :'run' || 'b', 'b' || :'run' || '@halmos.test', :'hash'),
  ('it' || :'run' || 'c', 'c' || :'run' || '@halmos.test', :'hash');
SELECT id AS ua FROM users WHERE handle = 'it' || :'run' || 'a' \gset
SELECT id AS ub FROM users WHERE handle = 'it' || :'run' || 'b' \gset
SELECT id AS uc FROM users WHERE handle = 'it' || :'run' || 'c' \gset
INSERT INTO problems (slug, title, statement_typst, kind, param_schema, solver_key, is_public)
VALUES ('it-' || :'run' || '-tower', 'Modular Tower', 'Compute $a^b mod p$.', 'numeric',
        '{"a":{"type":"int","min":2,"max":50},"b":{"type":"int","min":1,"max":1000},"p":{"type":"prime","min":1000,"max":100000}}',
        'modular_tower', true)
RETURNING id AS pt \gset
INSERT INTO problem_checkpoints (problem_id, ordinal, label, prompt_typst, master_expr, variables, points)
VALUES (:pt, 1, 'Sum', 'Closed form of $sum_(k=1)^n k^2 + a n$.', 'n(n+1)(2n+1)/6 + a*n', '{n}', 3)
RETURNING id AS kp \gset
INSERT INTO contests (slug, title, starts_at, ends_at, is_published)
VALUES ('it-' || :'run' || '-live', 'Live', now() - interval '1 hour', now() + interval '1 hour', true)
RETURNING id AS cl \gset
INSERT INTO contests (slug, title, starts_at, ends_at, is_published)
VALUES ('it-' || :'run' || '-done', 'Done', now() - interval '3 hours', now() - interval '2 hours', true)
RETURNING id AS cd \gset
INSERT INTO contest_problems (contest_id, problem_id, label) VALUES (:cl, :pt, 'A'), (:cd, :pt, 'A');
INSERT INTO contest_registrations (contest_id, user_id)
SELECT c, u FROM unnest(ARRAY[:cl, :cd]::bigint[]) c, unnest(ARRAY[:ua, :ub, :uc]::bigint[]) u;
INSERT INTO problem_instances (problem_id, user_id, template_version, seed, params)
SELECT :pt, u, 1, sha256(convert_to(u::text, 'UTF8')), '{"a":7,"b":12,"p":1009}'
  FROM unnest(ARRAY[:ua, :ub, :uc]::bigint[]) u;
INSERT INTO submissions (user_id, problem_id, contest_id, instance_id, checkpoint_id, kind, payload)
SELECT u, :pt, :cl, (SELECT id FROM problem_instances WHERE problem_id = :pt AND user_id = u), k, kind::submission_kind, payload
  FROM (VALUES (1, :ua, NULL::bigint, 'answer', '767'),
               (2, :ub, NULL, 'answer', '42'),
               (3, :uc, NULL, 'answer', 'seven hundred'),
               (4, :ua, :kp, 'checkpoint', 'n^3/3'),
               (5, :ub, :kp, 'checkpoint', '(2n^3+3n^2+n)/6+7n'),
               (6, :uc, :kp, 'checkpoint', '(2n^3+3n^2+n)/6+7n')) v(ord, u, k, kind, payload)
 ORDER BY ord;
INSERT INTO submissions (user_id, problem_id, contest_id, kind, payload)
VALUES (:ua, :pt, :cl, 'proof', 'Proof. By induction on n.');
INSERT INTO contest_results (contest_id, user_id, rank, score, penalty_seconds, solved)
VALUES (:cd, :ua, 1, 7, 0, 1), (:cd, :ub, 2, 3, 0, 0), (:cd, :uc, 3, 0, 0, 0);
\echo ua=:ua
\echo pt=:pt
\echo cl=:cl
\echo cd=:cd
SELECT 's' || row_number() OVER (ORDER BY id) || '=' || id FROM submissions WHERE problem_id = :pt ORDER BY id;
SQL
)
for k in ua pt cd s1 s2 s3 s4 s5 s6 s7; do [[ -n "${id[$k]:-}" ]] || { echo "fixture id $k missing" >&2; exit 1; }; done

echo "== enqueueing jobs"
for k in s1 s2 s3 s4 s5 s6 s7; do rcli LPUSH halmos:judge:queue "${id[$k]}" >/dev/null; done
rcli LPUSH halmos:rating:queue "${id[cd]}" >/dev/null
wait_for "count(*) = 6 FROM submissions WHERE problem_id = ${id[pt]} AND status = 'judged'"
wait_for "ratings_applied_at IS NOT NULL FROM contests WHERE id = ${id[cd]}"

echo "== verdicts"
v(){ echo "SELECT verdict || '/' || score || '/' || status FROM submissions WHERE id = ${id[$1]}"; }
expect "$(v s1)" "halmos/7/judged" "numeric answer 767 = 7^12 mod 1009 is a HALMOS"
expect "$(v s2)" "wrong_answer/0/judged" "numeric answer 42 is wrong"
expect "$(v s3)" "parse_error/0/judged" "non-numeric answer is a parse error"
expect "$(v s4)" "wrong_answer/0/judged" "inequivalent closed form is wrong"
expect "$(v s5)" "halmos/7/judged" "equivalent closed form with a=7 substituted is a HALMOS"
expect "$(v s6)" "halmos/7/judged" "copied closed form is still mathematically correct"
expect "SELECT status FROM submissions WHERE id = ${id[s7]}" "review" "a proof on a problem without a proof spec goes to human review"
expect "SELECT ast_canonical FROM submissions WHERE id = ${id[s5]}" "(+ (/ (+ (* 2 (^ n 3)) (* 3 (^ n 2)) n) 6) (* 7 n))" "surface AST persisted"
expect "SELECT engine_version || ' ' || sz_trials FROM verdicts WHERE submission_id = ${id[s5]}" "halmosd/0.2.0 24" "verdict records engine and Schwartz-Zippel trials"
expect "SELECT details ? 'witness' FROM verdicts WHERE submission_id = ${id[s4]}" "t" "wrong closed form records a witness point"
expect "SELECT count(*) FROM plagiarism_reports WHERE submission_a = ${id[s5]} AND submission_b = ${id[s6]} AND tree_edit_distance = 0 AND status = 'flagged'" "1" "Zhang-Shasha flags the identical tree"
expect "SELECT count(*) FROM plagiarism_reports WHERE ${id[s4]} IN (submission_a, submission_b)" "0" "distinct trees are not flagged"

echo "== ratings"
expect "SELECT count(*) || ' ' || sum(delta) FROM rating_changes WHERE contest_id = ${id[cd]}" "3 0" "three zero-sum Elo-MMR deltas"
expect "SELECT bool_and(r.new_rating = u.rating) FROM rating_changes r JOIN users u ON u.id = r.user_id WHERE r.contest_id = ${id[cd]}" "t" "user ratings updated by trigger"
expect "SELECT rating > 1500 AND rated_contests = 1 FROM users WHERE id = ${id[ua]}" "t" "winner gains rating"

echo "== rejudge"
sql <<<"UPDATE submissions SET status = 'queued' WHERE id = ${id[s2]}" >/dev/null
rcli LPUSH halmos:judge:queue "${id[s2]}" >/dev/null
wait_for "latest_attempt = 2 FROM submissions WHERE id = ${id[s2]}"
expect "SELECT count(*) || ' ' || max(attempt) FROM verdicts WHERE submission_id = ${id[s2]}" "2 2" "rejudge appends attempt 2"

echo "== crash recovery"
"${COMPOSE[@]}" stop judge-worker >/dev/null
s8="$(sql <<<"INSERT INTO submissions (user_id, problem_id, instance_id, kind, payload)
  SELECT user_id, problem_id, id, 'answer', '1534/2' FROM problem_instances WHERE problem_id = ${id[pt]} AND user_id = ${id[ua]}
  RETURNING id")"
sql <<<"UPDATE submissions SET status = 'judging' WHERE id = ${id[s3]}" >/dev/null
"${COMPOSE[@]}" start judge-worker >/dev/null
wait_for "status = 'judged' FROM submissions WHERE id = $s8"
expect "$(echo "SELECT verdict || '/' || score FROM submissions WHERE id = $s8")" "halmos/7" "queued-but-never-pushed submission judged after restart"
wait_for "latest_attempt = 2 FROM submissions WHERE id = ${id[s3]}"
expect "SELECT verdict FROM submissions WHERE id = ${id[s3]}" "parse_error" "submission stuck in 'judging' is reset and rejudged"

echo "== queue hygiene and health"
if [[ "$(rcli LLEN halmos:judge:queue:processing)" == "0" ]]; then echo "ok   processing list drained"; else echo "FAIL processing list not empty"; fails=$((fails+1)); fi
if "${COMPOSE[@]}" exec -T judge-worker halmosd --health; then echo "ok   halmosd --health"; else echo "FAIL halmosd --health"; fails=$((fails+1)); fi

echo "== proof checking (docs/proof-engine.md)"
while IFS='=' read -r k v; do [[ -n "$k" ]] && id[$k]="$v"; done < <(sql <<'SQL'
INSERT INTO problems (slug, title, statement_typst, kind, is_public, proof_spec)
VALUES ('it-' || :'run' || '-roots', 'Roots', 'Solve $x^2 - 5x + 6 = 0$.', 'proof', true,
        '{"variables":["x"],"hypotheses":["x^2 - 5x + 6 = 0"],"goal":"x = 2 or x = 3"}')
RETURNING id AS pr \gset
INSERT INTO problem_checkpoints (problem_id, ordinal, label, prompt_typst, master_expr, points)
VALUES (:pr, 1, 'One root', 'Find one root.', 'x = 2', 3);
SELECT id AS ua FROM users WHERE handle = 'it' || :'run' || 'a' \gset
SELECT id AS ub FROM users WHERE handle = 'it' || :'run' || 'b' \gset
SELECT id AS uc FROM users WHERE handle = 'it' || :'run' || 'c' \gset
INSERT INTO submissions (user_id, problem_id, kind, payload) VALUES
  (:ua, :pr, 'proof', E'Fie $x$ cu $x^2 - 5x + 6 = 0$.\nAtunci $(x - 2)(x - 3) = 0$.\nCazul 1: $x - 2 = 0$, deci $x = 2$.\nCazul 2: $x - 3 = 0$, deci $x = 3$.\nÎn ambele cazuri $x = 2$ sau $x = 3$.'),
  (:ub, :pr, 'proof', E'Atunci $(x - 2)(x - 3) = 0$.\nCazul 1: $x - 2 = 0$, deci $x = 2$.\nCazul 2: $x - 3 = 0$, deci $x = 4$.'),
  (:uc, :pr, 'proof', '[2 photos attached]');
SELECT 'p' || row_number() OVER (ORDER BY id) || '=' || id FROM submissions WHERE problem_id = :pr ORDER BY id;
SQL
)
for k in p1 p2 p3; do rcli LPUSH halmos:judge:queue "${id[$k]}" >/dev/null; done
wait_for "count(*) = 3 FROM submissions WHERE id IN (${id[p1]}, ${id[p2]}, ${id[p3]}) AND status IN ('judged', 'review')"
expect "$(v p1)" "halmos/7/judged" "typed Romanian proof is a HALMOS"
expect "$(v p2)" "partial/3/judged" "proof that breaks after a milestone keeps its points"
expect "SELECT (details #>> '{first_issue,kind}') || ' ' || (details #>> '{steps,4,witness,x}') FROM verdicts WHERE submission_id = ${id[p2]}" "wrong 3" "wrong step is reported with its counterexample"
expect "SELECT status || ': ' || (SELECT report ->> 'reason' FROM proof_reports WHERE submission_id = ${id[p3]}) FROM submissions WHERE id = ${id[p3]}" "review: the proof has no typed math to check" "photo-only proof goes to review with a report"
sql <<<"INSERT INTO proof_reviews (submission_id, verdict, score, note) VALUES (${id[p3]}, 'partial', 4, 'Graded from the photos.');
UPDATE submissions SET status = 'queued' WHERE id = ${id[p3]};" >/dev/null
rcli LPUSH halmos:judge:queue "${id[p3]}" >/dev/null
wait_for "status = 'judged' FROM submissions WHERE id = ${id[p3]}"
expect "$(v p3)" "partial/4/judged" "a reviewer's grade on a photo-only proof becomes its verdict"
expect "SELECT details #>> '{review,note}' FROM verdicts WHERE submission_id = ${id[p3]}" "Graded from the photos." "the verdict keeps the reviewer's note"
# check-proof exits 1 for anything but a HALMOS, so capture before matching.
checked="$(printf '%s\n' 'Atunci $(x - 2)(x - 3) = 0$.' | "${COMPOSE[@]}" exec -T judge-worker halmosd check-proof \
  '{"hypotheses":["x^2 - 5x + 6 = 0"],"goal":"x = 2 or x = 3"}' || true)"
if [[ "$checked" == *'"verdict":"unproven_goal"'* ]]; then
  echo "ok   halmosd check-proof: correct steps that stop short are an unproven goal"
else
  echo "FAIL halmosd check-proof"; fails=$((fails+1))
fi

echo "== goal read from the statement (docs/proof-engine.md, section 5)"
while IFS='=' read -r k v; do [[ -n "$k" ]] && id[$k]="$v"; done < <(sql <<'SQL'
INSERT INTO problems (slug, title, statement_typst, kind, is_public)
VALUES ('it-' || :'run' || '-sqrt2', 'Root two', 'Prove that $sqrt(2)$ is irrational.', 'proof', true)
RETURNING id AS pq \gset
SELECT id AS ua FROM users WHERE handle = 'it' || :'run' || 'a' \gset
INSERT INTO submissions (user_id, problem_id, kind, payload) VALUES
  (:ua, :pq, 'proof', E'Assume by contradiction that $sqrt(2)$ is rational.\n$ sqrt(2) = a / b $\nwhere $a, b in ZZ$, $b != 0$, and $gcd(a, b) = 1$.\nThen $a^2 = 2b^2$, so $a$ must be even, since $2$ is prime.\nLet $a = 2k$. Then $b^2 = 2k^2$, so $b$ is even too.\nBoth $a$ and $b$ are even, which contradicts $gcd(a, b) = 1$.\nTherefore $sqrt(2)$ is irrational. $square$')
RETURNING 'q1=' || id;
SQL
)
rcli LPUSH halmos:judge:queue "${id[q1]}" >/dev/null
wait_for "status IN ('judged', 'review') FROM submissions WHERE id = ${id[q1]}"
expect "$(v q1)" "halmos/7/judged" "a typed proof is checked against the claim its statement asks for"
expect "SELECT details #>> '{spec_from_statement,goal}' FROM verdicts WHERE submission_id = ${id[q1]}" "(sqrt(2)) notin QQ" "the report says what was read from the statement"
inferred="$(printf '%s' 'Find all functions $f$ with $f(x) = f(-x)$.' | "${COMPOSE[@]}" exec -T judge-worker halmosd infer-spec 2>&1 || true)"
if [[ "$inferred" == *"more than proving one closed claim"* ]]; then
  echo "ok   halmosd infer-spec refuses a statement that is not one closed claim"
else
  echo "FAIL halmosd infer-spec: $inferred"; fails=$((fails+1))
fi
rules="$("${COMPOSE[@]}" exec -T judge-worker halmosd rules)"
if [[ "$rules" == *'"version":"olympiad/1"'* && "$rules" == *'"id":"lemma_gap"'* ]]; then
  echo "ok   halmosd rules prints the built-in grading rules"
else
  echo "FAIL halmosd rules: $rules"; fails=$((fails+1))
fi

echo "== proof parsing (docs/proof-engine.md)"
graph="$(printf '%s\n' 'Fie $x$ cu $x^2 - 5x + 6 = 0$.' 'Atunci $(x - 2)(x - 3) = 0$.' \
  'Cazul 1: $x - 2 = 0$, deci $x = 2$.' 'Cazul 2: $x - 3 = 0$, deci $x = 3$.' \
  'În ambele cazuri $x = 2$ sau $x = 3$.' | "${COMPOSE[@]}" exec -T judge-worker halmosd parse-proof)"
if [[ "$graph" == *'"close_line":5'* && "$graph" == *'"role":"case"'* && "$graph" == *'"errors":[]'* ]]; then
  echo "ok   halmosd parse-proof builds the case graph of a Romanian proof"
else
  echo "FAIL halmosd parse-proof: $graph"; fails=$((fails+1))
fi
if printf 'Then $x = = 1$.\n' | "${COMPOSE[@]}" exec -T judge-worker halmosd parse-proof >/dev/null; then
  echo "FAIL halmosd parse-proof accepted malformed math"; fails=$((fails+1))
else
  echo "ok   halmosd parse-proof rejects malformed math"
fi

if (( fails )); then
  echo "integration: $fails check(s) failed"
  "${COMPOSE[@]}" logs --tail 80 judge-worker
  exit 1
fi
echo "integration: all checks passed"
