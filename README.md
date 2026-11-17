# halmos.gg ∎

Competitive mathematics with automated proof judging. A perfect 7/7 verdict is a **HALMOS (∎)**.

## Layout

| Path | Contents |
|---|---|
| `docker/` | Production `docker-compose.yml`, nginx, Redis config, PostgreSQL schema + roles, helper scripts |
| `engine-cpp/` | C++20 judge daemon `halmosd`: seeds, AST + Schwartz-Zippel, Zhang-Shasha, Elo-MMR |
| `backend/` | Go API: auth, seeded problem instances, contests, submissions → Redis queue, live standings, finalization |
| `frontend/` | React + Tailwind + Watermelon UI: contests, problems with live math preview, standings, profiles, admin authoring |
| `.github/workflows/ci.yml` | Shellcheck, compose, `nginx -t`, schema smoke test, engine (clang-format, ASan/UBSan, e2e), backend (gofmt, vet, race), frontend (prettier, types, vitest), full-stack and browser end-to-end |

## Quickstart (single VPS or local)

```bash
bash docker/scripts/gen-secrets.sh            # writes docker/.env with random secrets
bash docker/scripts/gen-dev-certs.sh          # self-signed cert until certbot runs
docker compose -f docker/docker-compose.yml up -d --wait postgres redis
```

Full stack (the nginx image is built from `frontend/` with the app baked in):

```bash
docker compose -f docker/docker-compose.yml up -d --build --wait
```

Make the first admin after registering through the API:

```bash
docker compose -f docker/docker-compose.yml exec api /app/api promote <handle> admin
```

Schema smoke test (runs in a rolled-back transaction):

```bash
docker compose -f docker/docker-compose.yml exec -T postgres \
  sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
  < docker/postgres/tests/smoke.sql
```

Upgrading an existing database: `schema.sql` only runs on an empty volume, so apply new migrations by hand, in order. Each one is idempotent:

```bash
for m in docker/postgres/migrations/*.sql; do
  docker compose -f docker/docker-compose.yml exec -T postgres \
    sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' < "$m"
done
```

Backups: proof photos live in the `uploads` volume (`/data/uploads` in the `api` container). Back it up together with Postgres, because the `submission_attachments` rows point into it.

## Service contracts

| Service | Contract |
|---|---|
| `api` | Listens on `:8080`; `GET /healthz`; image ships busybox `wget`; HTTP under `/api/v1/`, WebSocket under `/ws/`; DB role `halmos_api` |
| `judge-worker` | `/usr/local/bin/halmosd`; `halmosd --health` exits 0 when Postgres and Redis respond; DB role `halmos_judge`; no internet egress; one container per deployment |
| Judge queue | `LPUSH halmos:judge:queue <submission_id>` after inserting a submission. Rejudge: set `status = 'queued'`, then push again. Proofs are pushed only when typed on a problem with a proof spec; the judge either records a verdict or moves the proof to `review` with a row in `proof_reports` |
| Rating queue | `LPUSH halmos:rating:queue <contest_id>` once `contest_results` is final and the contest has ended. Ratings are applied at most once |
| Events | Redis pub/sub `halmos:events`: `{"type":"verdict","submission_id",…,"verdict","score","attempt"}` and `{"type":"ratings","contest_id","players"}` |
| Seeds | `HMAC-SHA256(SEED_HMAC_KEY, "halmos:v1:<user_id>:<problem_id>:<template_version>")`, computed by the API only; expansion into parameters is specified in `engine-cpp/src/params.h` (golden vectors in `tests/test_params.cpp`) |
| Frontend | Built into the nginx image from `frontend/` (`npm run build` → `dist/`); content-hashed files under `/assets/`; SPA fallback to `index.html` |

Database invariants (instance ownership, contest windows, verdict mirroring, rating application) are enforced in `docker/postgres/schema.sql`. Privileges are split per role in `docker/postgres/roles.sh`.

## Judge engine (`halmosd`)

| Module | What it does |
|---|---|
| `params` | Expands a 32-byte instance seed into template parameters (`int`, `prime`, `coprime_with`) |
| `solvers` | Compiled master solvers: `modular_tower` (aᵇ mod p), `lattice_paths` (C(a+b,a) mod p, Lucas), `linear_congruence` |
| `expr` + `equiv` | Parses closed forms (`2n`, `n(n+1)/2`, `2^(n+1)`, decimals, Typst `frac(a, b)`, `dot`, `times`) and tests equivalence by Schwartz-Zippel over F_p, p = 10⁹+7, with symbolic exponents in Z_(p−1). Statements add relations, chains (`a = b >= c`), `or` and declarations (`x, y in RR`) |
| `proof_parse` | Turns a typed proof (English or Romanian, math between `$...$`) into branches of assume / case / derive claims, with chain links and citations |
| `proof_check` | Checks every claim with deterministic algebra modulo two primes. Accepted steps: identities, rewrites, combinations of facts, multiplying or dividing both sides, substitution, zero-product rules, case splits; congruences and divisibility over the integers are decided on every residue class; inequalities are proved by exact positivity certificates (facts, their products and squares) found with an exact LP; proofs by contradiction, irrationality (`sqrt(2) notin QQ`), induction, sums and functional equations are checked too. A claim no tactic verifies is wrong only with a small-integer counterexample; otherwise it goes to human review. Scores with milestones or strictly. See [docs/proof-engine.md](docs/proof-engine.md) |
| `reader` | Optional: a small open model on CPU (llama.cpp, Qwen2.5-1.5B, off by default) that translates sentences the parser cannot read into claims; the checker verifies each one and a translation is kept only if it checks. See [docs/proof-reader.md](docs/proof-reader.md) |
| `ted` | Zhang-Shasha tree edit distance between submissions' surface ASTs for the same checkpoint; similar pairs go to `plagiarism_reports` for human review |
| `elommr` | Elo-MMR (Gaussian approximation) with ties, re-centred so integer deltas sum to exactly 0 |

Verdicts:
- correct → `halmos` 7/7;
- mismatch → `wrong_answer` (with a witness point for expressions, a counterexample for proofs);
- malformed input → `parse_error`;
- evaluation over budget → `time_limit`;
- misconfigured problem → `judge_error`;
- proofs only: `unproven_goal` (correct steps that never state the goal) and `domain_error` (dividing by something that can be zero);
- milestone points under a broken proof → `partial`.

Proofs the engine cannot settle get no verdict: their status becomes `review`.

Operator CLI (also inside the container):

```bash
docker run --rm halmos/halmosd solve modular_tower '{"a":7,"b":12,"p":1009}'
```
```bash
docker run --rm halmos/halmosd check 'n(n+1)(2n+1)/6' '(2n^3+3n^2+n)/6' n
```
```bash
printf '%s\n' 'Fie $x$ cu $x^2 = 4$.' 'Deci $x = 2$ sau $x = -2$.' | docker run --rm -i halmos/halmosd parse-proof
```
```bash
printf '%s\n' 'Fie $x$ cu $x^2 = 4$.' 'Deci $(x - 2)(x + 2) = 0$, so $x = 2$ sau $x = -2$.' \
  | docker run --rm -i halmos/halmosd check-proof '{"hypotheses":["x^2 = 4"],"goal":"x = 2 or x = -2"}'
```

Tuning (optional env): `HALMOSD_WORKERS` (3), `HALMOSD_SZ_TRIALS` (24), `HALMOSD_PLAG_MIN_NODES` (15), `HALMOSD_PLAG_SIMILARITY` (0.9), `HALMOSD_PLAG_WINDOW` (300), `HALMOSD_ELO_BETA` (200), `HALMOSD_ELO_SIG_LIMIT` (80).

End-to-end test: `bash engine-cpp/tests/integration.sh`. This suite, `backend/tests/e2e.sh` and `frontend/tests/ui.sh` run against their own stack, Compose project `halmos-test` (`docker/docker-compose.test.yml`: own volumes, no published ports), so test data never reaches the dev database. `scripts/verify.sh` starts it empty and removes it afterwards (`--keep-stack` keeps it). `scripts/coverage.sh` writes the judge coverage report (terminal summary and a PDF, docs/coverage.md).

## API (`backend/`)

JSON over `/api/v1`, session cookie `halmos_session` (HttpOnly, Secure, SameSite=Lax, 30-day sliding). State-changing requests with a foreign `Origin` are refused. Errors are `{"error":{"code","message"}}`, including nginx rate-limit rejections (429).

| Area | Endpoints |
|---|---|
| Auth | `POST /auth/register` `{handle,email,password}` · `POST /auth/login` `{login,password}` · `POST /auth/logout` · `GET /me` |
| Users | `GET /users/{handle}` (profile + rating history) · `GET /leaderboard` |
| Problems | `GET /problems?tag=` · `GET /problems/{slug}` (signed in: creates and returns your seeded `instance.params`) |
| Contests | `GET /contests` · `GET /contests/{slug}` · `POST`/`DELETE /contests/{slug}/register` · `GET /contests/{slug}/standings` |
| Submissions | `POST /submissions` `{problem, contest?, checkpoint?, kind?, payload}` · `GET /submissions?problem=&contest=` · `GET /submissions/{id}` |
| Proof photos | `POST /submissions` as `multipart/form-data` (the same fields plus up to 6 `photos`) · `GET /submissions/{id}/attachments/{n}` (author and staff only) |
| Phone handoff | `POST /photo-handoffs` `{problem, contest?}` · `GET /photo-handoffs/{id}` · `GET /photo-handoffs/{id}/photos/{n}` · `DELETE /photo-handoffs/{id}` (owner only) · phone, by bearer token: `GET /phone-upload` · `POST /phone-upload/photos` (raw image) · `POST /phone-upload/redeem` `{code}` ([docs/phone-handoff.md](docs/phone-handoff.md)) |
| Setters/admins | `POST /admin/problems` · `PUT /admin/problems/{slug}` (proof problems: `proof_spec` `{variables, hypotheses, goal}`, `proof_scoring`, `proof_max_step`; their checkpoints are milestones) · `PUT /admin/problems/{slug}/checkpoints/{n}` · `POST /admin/contests` · `PUT /admin/contests/{slug}` · `PUT /admin/contests/{slug}/problems/{label}` |
| Staff panel | `GET /admin/overview` · `GET /admin/problems?q=` · `GET /admin/submissions?status=&verdict=&kind=&problem=&user=&contest=&before=` · `DELETE /admin/problems/{slug}/checkpoints/{n}` · `DELETE /admin/contests/{slug}/problems/{label}` · `POST /admin/reviews/{id}` (`accept_lines`, or `verdict`, `score`, `note`) |
| Admins | `POST /admin/contests/{slug}/finalize` · `POST /admin/submissions/{id}/rejudge` · `POST /admin/submissions/rejudge` `{ids}` · `POST /admin/problems/{slug}/rejudge` · `GET /admin/plagiarism` · `POST /admin/plagiarism/{id}` `{status}` · `GET /admin/users?q=` · `PUT /admin/users/{handle}` `{role, banned}` |
| Live | `GET /ws/events` (WebSocket): your verdicts, `standings` pings, rating updates, photos arriving from your phone |

Scoring (`internal/standings`): each contest problem earns 0–7. On numeric problems, a HALMOS final answer gives 7 and checkpoints alone are capped at 6. On expression problems, checkpoint points add up to at most 7. Proof problems score 0 until proofs are graded. Contest points are `floor(score7 × points / 7)`. Solved problems add penalty: seconds from the start plus `wrong_penalty_seconds` per earlier wrong answer. The public scoreboard stops at `freeze_at` while the contest runs. Once a contest ends and every submission is judged, the API writes `contest_results` and queues rated contests for Elo-MMR.

Proof photos (`internal/photo`): contestants can photograph handwritten proofs and upload them. Each submission takes up to 6 JPEG, PNG or WebP images: 10 MB per image, 64 MB per request. nginx allows 64 MB on that one route only. The server decodes every image, applies its EXIF orientation and re-encodes it. PNG stays PNG; everything else becomes JPEG q85. The longest side is at most 2400 px. Re-encoding drops all metadata, GPS location included. Images over 40 megapixels are refused before decoding, which blocks decompression bombs. Files go under `UPLOAD_DIR`, and their `submission_attachments` rows are written in the same transaction. A proof made only of photos stores `[N photos attached]` as its payload.

Phone handoff (`internal/handoff`, [docs/phone-handoff.md](docs/phone-handoff.md)): on a PC, **Use your phone** shows a QR code for a 15-minute upload link. The phone uploads photos with the link's token alone, with no sign-in. The photos appear live on the PC form and are submitted like any others. The token reaches nothing but the upload endpoint, never appears in a URL the server sees, and dies when the proof is sent or the page is closed.

Optional env: `UPLOAD_DIR` (`/data/uploads`), `SUBMIT_PER_MINUTE` (12), `BACKGROUND_INTERVAL_SECONDS` (30), `HALMOS_ENV=development` (drops the Secure cookie flag).

Full-stack end-to-end test through nginx (60 checks, from authoring to ratings): `bash backend/tests/e2e.sh`.

## Frontend (`frontend/`)

React 19 + Vite + TypeScript + Tailwind v4, built on [Watermelon UI](https://ui.watermelon.sh) components (button, badge, card, table, animated tabs, avatar, input, textarea) installed with the shadcn CLI from `registry.watermelon.sh` into `src/components/ui/` (see `components.json`). Restrained zinc theme in `src/index.css`; problem statements are set in Source Serif. nginx serves the static build; `/api` and `/ws` go to the Go API.

| Page | What it does |
|---|---|
| `/` | Visitors get the landing page: hero with a live verdict demo, running contests and top ratings, how it works, what gets judged, the rating tiers, pricing (free; Halmos Black announced as in the works) and an FAQ. Members get their home page instead. Link previews use `public/og.png` (1200×630) and the Open Graph tags in `index.html`, which point at `https://halmos.gg` |
| `/problems/:slug` (`?contest=`) | Typeset statement, your personal instance parameters, final-answer form (proof problems: a Typst textarea plus **Take photo**, which opens the phone camera, and **Choose photos**; the browser shrinks photos before upload; on a PC, **Use your phone** shows a QR code so the phone takes the photos and they appear in the form live), one card per checkpoint with a live LaTeX preview of the closed form being typed (flags syntax errors and unknown variables before submitting), your submissions with verdicts pushed live over the WebSocket |
| `/contests/:slug`, `/standings` | Countdown, registration, problem set once started; scoreboard with solved (∎ + time), partial (k/7) and wrong (−n) cells, freeze indicator, live refresh |
| `/leaderboard`, `/users/:handle` | Rating tiers (Lemma → Halmos), rating chart and contest history |
| `/phone` | Standalone phone page opened from that QR code: no sign-in, no navigation, camera or file pick, upload progress, a done state |
| `/submissions/:id` | Verdict details: parse-error caret, or the point where a wrong closed form differs from the reference; proof photos shown as numbered pages |
| `/admin` | The admin panel (section menu, see below) |

Admin panel (`src/pages/admin/`), for setters and admins:
- **Overview**: judge queue, review and plagiarism counts, latest submissions.
- **Problems**: searchable list. The editor covers the statement with a live preview; checking (a solver, or proof setup: hypotheses, goal, scoring, step limit); parameters; checkpoints or milestones (add, edit, delete); and rejudging a whole problem.
- **Contests**: schedule, problem set, finalize.
- **Submissions**: filters, and per-row or bulk rejudge.
- **Review**: proofs waiting for a person; accept flagged lines or grade with a note.
- **Plagiarism** and **Users** (roles, bans): admins only.

Submission pages of typed proofs show the per-line report (`components/ProofReport.tsx`).

Math: statements use a Typst subset (`src/typst.ts`: paragraphs, `= headings`, lists, `*strong*`, `_emphasis_`, `` `raw` ``, `$inline$` and `$ display $` math) translated to LaTeX and typeset with KaTeX, which is self-hosted, so the strict CSP holds. Full Typst (tables, figures) would need the typst.ts WebAssembly compiler.

```bash
cd frontend && npm ci && npm test && npm run build
```

Local development with hot reload: run the stack with the dev overlay, which publishes nginx on `https://localhost:8443` instead of ports 80/443, then start Vite. Vite serves `http://localhost:5173` and proxies `/api` and `/ws` to the stack, using the stack's own origin so the API's origin checks pass. Set `HALMOS_STACK` to point it elsewhere. `.claude/launch.json` holds the same Vite command for Claude Code's preview.

```bash
docker compose -f docker/docker-compose.yml -f docker/docker-compose.dev.yml up -d --build --wait
cd frontend && npm ci && npm run dev
```

Browser end-to-end test (Chromium through nginx: admin authoring → contestant solves live → scoreboard; fails on any console error or CSP violation): `bash frontend/tests/ui.sh`.
