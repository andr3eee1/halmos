package standings

import (
	"context"
	"encoding/json"
	"fmt"
	"strconv"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/redis/go-redis/v9"
)

// Views of a live contest. "public" stops at the scoreboard freeze while the
// contest runs; "live" is the unfrozen truth for staff (and for everyone once
// the contest has ended).
const (
	ViewLive   = "live"
	ViewPublic = "public"
)

type Meta struct {
	ID       int64
	Start    time.Time
	End      time.Time
	Freeze   *time.Time
	Penalty  int64
	Problems []ProblemInfo
}

func (m Meta) cutoff(view string) time.Time {
	if view == ViewPublic && m.Freeze != nil && m.Freeze.Before(m.End) {
		return *m.Freeze
	}
	return m.End
}

// Board caches each view as a Redis hash of user_id -> row JSON. Rows are
// recomputed per user on every verdict; a missing marker triggers a full
// rebuild from Postgres, so Redis can be flushed at any time.
type Board struct {
	DB  *pgxpool.Pool
	RDB *redis.Client
}

func rowsKey(cid int64, view string) string {
	return fmt.Sprintf("halmos:board:%d:%s", cid, view)
}

func builtKey(cid int64) string {
	return fmt.Sprintf("halmos:board:%d:built", cid)
}

func LoadMeta(ctx context.Context, db *pgxpool.Pool, cid int64) (Meta, error) {
	m := Meta{ID: cid}
	err := db.QueryRow(
		ctx,
		`SELECT starts_at, ends_at, freeze_at, wrong_penalty_seconds FROM contests WHERE id = $1`,
		cid,
	).
		Scan(&m.Start, &m.End, &m.Freeze, &m.Penalty)
	if err != nil {
		return m, err
	}
	rows, err := db.Query(ctx, `
		SELECT cp.problem_id, cp.label, cp.points,
		       CASE WHEN p.kind IN ('numeric', 'expression') THEN p.kind::text
		            ELSE 'proof' END
		  FROM contest_problems cp JOIN problems p ON p.id = cp.problem_id
		 WHERE cp.contest_id = $1 ORDER BY cp.label`, cid)
	if err != nil {
		return m, err
	}
	defer rows.Close()
	for rows.Next() {
		var p ProblemInfo
		if err := rows.Scan(&p.ProblemID, &p.Label, &p.Points, &p.Kind); err != nil {
			return m, err
		}
		m.Problems = append(m.Problems, p)
	}
	return m, rows.Err()
}

// LoadSubs reads judged-or-pending answer/checkpoint submissions before cutoff;
// userID 0 means every contestant.
func LoadSubs(
	ctx context.Context,
	db *pgxpool.Pool,
	cid, userID int64,
	cutoff time.Time,
) ([]Sub, error) {
	rows, err := db.Query(ctx, `
		SELECT s.user_id, u.handle, s.problem_id, s.kind::text, COALESCE(s.checkpoint_id, 0),
		       COALESCE(k.points, 0), COALESCE(s.verdict::text, ''), s.created_at
		  FROM submissions s
		  JOIN users u ON u.id = s.user_id
		  LEFT JOIN problem_checkpoints k ON k.id = s.checkpoint_id
		 WHERE s.contest_id = $1 AND s.created_at < $2 AND s.kind <> 'proof'
		   AND ($3 = 0 OR s.user_id = $3)
		 ORDER BY s.created_at, s.id`, cid, cutoff, userID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Sub
	for rows.Next() {
		var s Sub
		err := rows.Scan(&s.UserID, &s.Handle, &s.ProblemID, &s.Kind, &s.CheckpointID,
			&s.CheckpointPoints, &s.Verdict, &s.At)
		if err != nil {
			return nil, err
		}
		out = append(out, s)
	}
	return out, rows.Err()
}

// Final computes complete, unfrozen standings straight from Postgres.
func Final(ctx context.Context, db *pgxpool.Pool, cid int64) ([]Row, error) {
	m, err := LoadMeta(ctx, db, cid)
	if err != nil {
		return nil, err
	}
	subs, err := LoadSubs(ctx, db, cid, 0, m.End)
	if err != nil {
		return nil, err
	}
	return Compute(m.Start, m.Penalty, m.Problems, subs), nil
}

func (b *Board) Rebuild(ctx context.Context, cid int64) error {
	m, err := LoadMeta(ctx, b.DB, cid)
	if err != nil {
		return err
	}
	views := map[string][]Row{}
	for _, v := range []string{ViewLive, ViewPublic} {
		subs, err := LoadSubs(ctx, b.DB, cid, 0, m.cutoff(v))
		if err != nil {
			return err
		}
		views[v] = Compute(m.Start, m.Penalty, m.Problems, subs)
	}
	_, err = b.RDB.TxPipelined(ctx, func(p redis.Pipeliner) error {
		for v, rows := range views {
			k := rowsKey(cid, v)
			p.Del(ctx, k)
			for _, r := range rows {
				js, _ := json.Marshal(r)
				p.HSet(ctx, k, strconv.FormatInt(r.UserID, 10), js)
			}
		}
		p.Set(ctx, builtKey(cid), time.Now().UTC().Format(time.RFC3339), 0)
		return nil
	})
	return err
}

// UpdateUser recomputes one contestant's rows after a verdict.
func (b *Board) UpdateUser(ctx context.Context, cid, userID int64) error {
	n, err := b.RDB.Exists(ctx, builtKey(cid)).Result()
	if err != nil || n == 0 {
		return err // not cached yet: the next read rebuilds everything
	}
	m, err := LoadMeta(ctx, b.DB, cid)
	if err != nil {
		return err
	}
	field := strconv.FormatInt(userID, 10)
	for _, v := range []string{ViewLive, ViewPublic} {
		subs, err := LoadSubs(ctx, b.DB, cid, userID, m.cutoff(v))
		if err != nil {
			return err
		}
		rows := Compute(m.Start, m.Penalty, m.Problems, subs)
		if len(rows) == 0 {
			b.RDB.HDel(ctx, rowsKey(cid, v), field)
			continue
		}
		js, _ := json.Marshal(rows[0])
		if err := b.RDB.HSet(ctx, rowsKey(cid, v), field, js).Err(); err != nil {
			return err
		}
	}
	return nil
}

// Invalidate forces a rebuild on the next read (problem set or rules changed).
func (b *Board) Invalidate(ctx context.Context, cid int64) error {
	return b.RDB.Del(ctx, builtKey(cid)).Err()
}

func (b *Board) Get(ctx context.Context, cid int64, view string) ([]Row, error) {
	n, err := b.RDB.Exists(ctx, builtKey(cid)).Result()
	if err != nil {
		return nil, err
	}
	if n == 0 {
		if err := b.Rebuild(ctx, cid); err != nil {
			return nil, err
		}
	}
	all, err := b.RDB.HGetAll(ctx, rowsKey(cid, view)).Result()
	if err != nil {
		return nil, err
	}
	rows := make([]Row, 0, len(all))
	for _, js := range all {
		var r Row
		if json.Unmarshal([]byte(js), &r) == nil {
			rows = append(rows, r)
		}
	}
	Rank(rows)
	return rows, nil
}
