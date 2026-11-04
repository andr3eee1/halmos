# halmos.gg ∎

Competitive mathematics with automated proof judging. A perfect 7/7 verdict is a **HALMOS (∎)**.

## Layout

| Path | Contents |
|---|---|
| `docker/` | Production `docker-compose.yml`, nginx, Redis config, PostgreSQL schema + roles, helper scripts |
| `engine-cpp/` | C++20 judge daemon `halmosd`: seeds, AST + Schwartz-Zippel, Zhang-Shasha, Elo-MMR |
| `backend/` | API, migrations, Redis submission queue (Phase 3) |
| `frontend/` | Contest arena and leaderboard (Phase 4) |
| `.github/workflows/ci.yml` | Shellcheck, compose, `nginx -t`, schema smoke test, engine unit tests (ASan/UBSan), engine end-to-end test |

## Quickstart (single VPS or local)

```bash
bash docker/scripts/gen-secrets.sh            # writes docker/.env with random secrets
bash docker/scripts/gen-dev-certs.sh          # self-signed cert until certbot runs
docker compose -f docker/docker-compose.yml up -d --wait postgres redis
```

`judge-worker` can be added to that command now. The full stack (`up -d --build`) also needs the `api` image from Phase 3.

Schema smoke test (runs in a rolled-back transaction):

```bash
docker compose -f docker/docker-compose.yml exec -T postgres \
  sh -c 'psql -v ON_ERROR_STOP=1 -U "$POSTGRES_USER" -d "$POSTGRES_DB"' \
  < docker/postgres/tests/smoke.sql
```

## Service contracts

| Service | Contract |
|---|---|
| `api` | Listens on `:8080`; `GET /healthz`; image ships busybox `wget`; HTTP under `/api/v1/`, WebSocket under `/ws/`; DB role `halmos_api` |
| `judge-worker` | `/usr/local/bin/halmosd`; `halmosd --health` exits 0 when Postgres and Redis respond; DB role `halmos_judge`; no internet egress; one container per deployment |
| Judge queue | `LPUSH halmos:judge:queue <submission_id>` after inserting a submission. Rejudge: set `status = 'queued'`, then push again. Proof submissions are never claimed |
| Rating queue | `LPUSH halmos:rating:queue <contest_id>` once `contest_results` is final and the contest has ended. Ratings are applied at most once |
| Events | Redis pub/sub `halmos:events`: `{"type":"verdict","submission_id",…,"verdict","score","attempt"}` and `{"type":"ratings","contest_id","players"}` |
| Seeds | `HMAC-SHA256(SEED_HMAC_KEY, "halmos:v1:<user_id>:<problem_id>:<template_version>")`, computed by the API only; expansion into parameters is specified in `engine-cpp/src/params.h` (golden vectors in `tests/test_params.cpp`) |
| Frontend | Static build in `frontend/dist`, content-hashed files under `/assets/` |

Database invariants (instance ownership, contest windows, verdict mirroring, rating application) are enforced in `docker/postgres/schema.sql`. Privileges are split per role in `docker/postgres/roles.sh`.

## Judge engine (`halmosd`)

| Module | What it does |
|---|---|
| `params` | Expands a 32-byte instance seed into template parameters (`int`, `prime`, `coprime_with`) |
| `solvers` | Compiled master solvers: `modular_tower` (aᵇ mod p), `lattice_paths` (C(a+b,a) mod p, Lucas), `linear_congruence` |
| `expr` + `equiv` | Parses closed forms (`2n`, `n(n+1)/2`, `2^(n+1)`, decimals) and tests equivalence by Schwartz-Zippel over F_p, p = 10⁹+7, with symbolic exponents in Z_(p−1) |
| `ted` | Zhang-Shasha tree edit distance between submissions' surface ASTs for the same checkpoint; similar pairs go to `plagiarism_reports` for human review |
| `elommr` | Elo-MMR (Gaussian approximation) with ties, re-centred so integer deltas sum to exactly 0 |

Verdicts: correct → `halmos` 7/7; mismatch → `wrong_answer` (with a witness point for expressions); malformed input → `parse_error`; evaluation over budget → `time_limit`; misconfigured problem → `judge_error`.

Operator CLI (also inside the container):

```bash
docker run --rm halmos/halmosd solve modular_tower '{"a":7,"b":12,"p":1009}'
```
```bash
docker run --rm halmos/halmosd check 'n(n+1)(2n+1)/6' '(2n^3+3n^2+n)/6' n
```

Tuning (optional env): `HALMOSD_WORKERS` (3), `HALMOSD_SZ_TRIALS` (24), `HALMOSD_PLAG_MIN_NODES` (15), `HALMOSD_PLAG_SIMILARITY` (0.9), `HALMOSD_PLAG_WINDOW` (300), `HALMOSD_ELO_BETA` (200), `HALMOSD_ELO_SIG_LIMIT` (80).

End-to-end test against the running stack: `bash engine-cpp/tests/integration.sh`.
