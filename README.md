# halmos.gg ∎

Competitive mathematics with automated proof judging. A perfect 7/7 verdict is a **HALMOS (∎)**.

## Layout

| Path | Contents |
|---|---|
| `docker/` | Production `docker-compose.yml`, nginx, Redis config, PostgreSQL schema + roles, helper scripts |
| `engine-cpp/` | C++20 judge daemon `halmosd` (Phase 2) |
| `backend/` | API, migrations, Redis submission queue (Phase 3) |
| `frontend/` | Contest arena and leaderboard (Phase 4) |
| `.github/workflows/ci.yml` | Shellcheck, compose validation, `nginx -t`, schema smoke test |

## Quickstart (single VPS or local)

```bash
bash docker/scripts/gen-secrets.sh            # writes docker/.env with random secrets
bash docker/scripts/gen-dev-certs.sh          # self-signed cert until certbot runs
docker compose -f docker/docker-compose.yml up -d --wait postgres redis
```

The full stack (`up -d --build`) additionally needs the `api` and `judge-worker` images from Phases 2–3.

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
| `judge-worker` | `/usr/local/bin/halmosd`; `halmosd --health` exits 0 when Postgres and Redis respond; DB role `halmos_judge`; no internet egress |
| Queue | Redis list `halmos:judge:queue` (`JUDGE_QUEUE_KEY`), payload = submission id |
| Seeds | `HMAC-SHA256(SEED_HMAC_KEY, "halmos:v1:<user_id>:<problem_id>:<template_version>")`, computed by the API only |
| Frontend | Static build in `frontend/dist`, content-hashed files under `/assets/` |

Database invariants (instance ownership, contest windows, verdict mirroring, rating application) are enforced in `docker/postgres/schema.sql`. Privileges are split per role in `docker/postgres/roles.sh`.
