package api

import (
	"context"
	"encoding/json"
	"strconv"
	"time"

	"github.com/andr3eee1/halmos/backend/internal/standings"
)

// finalize freezes final standings into contest_results and, for rated
// contests, hands the contest to halmosd for Elo-MMR. Re-running it before
// ratings are applied recomputes the results (e.g. after a rejudge).
func (s *Server) finalize(ctx context.Context, cid int64) (int, error) {
	tx, err := s.db.Begin(ctx)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback(ctx)
	var ended, applied, rated bool
	if err := tx.QueryRow(ctx, `
		SELECT ends_at <= now(), ratings_applied_at IS NOT NULL, is_rated
		  FROM contests WHERE id = $1 FOR UPDATE`, cid).
		Scan(&ended, &applied, &rated); err != nil {
		return 0, pgError(err)
	}
	if !ended {
		return 0, errConflict("contest has not ended")
	}
	if applied {
		return 0, errConflict("ratings are already applied; standings are final")
	}
	rows, err := standings.Final(ctx, s.db, cid)
	if err != nil {
		return 0, err
	}
	if _, err := tx.Exec(ctx, `DELETE FROM contest_results WHERE contest_id = $1`, cid); err != nil {
		return 0, pgError(err)
	}
	for _, r := range rows {
		if _, err := tx.Exec(ctx, `
			INSERT INTO contest_results (contest_id, user_id, rank, score, penalty_seconds, solved)
			VALUES ($1, $2, $3, $4, $5, $6)`,
			cid, r.UserID, r.Rank, r.Score, r.Penalty, r.Solved); err != nil {
			return 0, pgError(err)
		}
	}
	if err := tx.Commit(ctx); err != nil {
		return 0, err
	}
	if rated && len(rows) > 0 {
		if err := s.rdb.LPush(ctx, s.cfg.RatingQueue, strconv.FormatInt(cid, 10)).Err(); err != nil {
			return len(rows), err
		}
	}
	if err := s.board.Invalidate(ctx, cid); err != nil {
		s.log.Warn("invalidate standings", "contest", cid, "err", err)
	}
	s.log.Info("contest finalized", "contest", cid, "contestants", len(rows), "rated", rated)
	return len(rows), nil
}

// RunBackground finalizes contests once they end and every submission is
// judged, and re-pushes submissions that are queued in Postgres but appear to
// be missing from Redis.
func (s *Server) RunBackground(ctx context.Context) {
	t := time.NewTicker(s.cfg.BackgroundInterval)
	defer t.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
			s.finalizeDue(ctx)
			s.requeueStale(ctx)
		}
	}
}

func (s *Server) finalizeDue(ctx context.Context) {
	rows, err := s.db.Query(ctx, `
		SELECT c.id FROM contests c
		 WHERE c.is_published AND c.ends_at <= now() AND c.ratings_applied_at IS NULL
		   AND NOT EXISTS (SELECT 1 FROM contest_results r WHERE r.contest_id = c.id)
		   AND EXISTS (SELECT 1 FROM submissions s WHERE s.contest_id = c.id AND s.kind <> 'proof')
		   AND NOT EXISTS (SELECT 1 FROM submissions s
		                    WHERE s.contest_id = c.id AND s.kind <> 'proof'
		                      AND s.status <> 'judged')`)
	if err != nil {
		s.log.Error("finalize scan", "err", err)
		return
	}
	var ids []int64
	for rows.Next() {
		var id int64
		if rows.Scan(&id) == nil {
			ids = append(ids, id)
		}
	}
	rows.Close()
	for _, id := range ids {
		if _, err := s.finalize(ctx, id); err != nil {
			s.log.Error("finalize contest", "contest", id, "err", err)
		}
	}
}

func (s *Server) requeueStale(ctx context.Context) {
	rows, err := s.db.Query(ctx, `
		SELECT id FROM submissions
		 WHERE status = 'queued' AND created_at < now() - interval '2 minutes'
		 ORDER BY id LIMIT 500`)
	if err != nil {
		s.log.Error("requeue scan", "err", err)
		return
	}
	var ids []int64
	for rows.Next() {
		var id int64
		if rows.Scan(&id) == nil {
			ids = append(ids, id)
		}
	}
	rows.Close()
	for _, id := range ids {
		// At most one re-push per submission every 5 minutes; halmosd's atomic
		// claim makes any duplicate harmless.
		k := "halmos:requeued:" + strconv.FormatInt(id, 10)
		if ok, err := s.rdb.SetNX(ctx, k, 1, 5*time.Minute).Result(); err == nil && ok {
			s.enqueue(ctx, id)
		}
	}
	if len(ids) > 0 {
		s.log.Warn("re-enqueued stale submissions", "count", len(ids))
	}
}

type judgeEvent struct {
	Type         string `json:"type"`
	SubmissionID int64  `json:"submission_id"`
	UserID       int64  `json:"user_id"`
	ContestID    *int64 `json:"contest_id"`
}

// RunEvents consumes halmosd's pub/sub channel: verdicts update the live
// standings and are pushed to the submitter; standings and rating changes are
// broadcast so open scoreboards refresh.
func (s *Server) RunEvents(ctx context.Context) {
	for ctx.Err() == nil {
		sub := s.rdb.Subscribe(ctx, s.cfg.EventsChannel)
		ch := sub.Channel()
	recv:
		for {
			select {
			case <-ctx.Done():
				break recv
			case m, ok := <-ch:
				if !ok {
					break recv
				}
				s.handleEvent(ctx, []byte(m.Payload))
			}
		}
		sub.Close()
		select {
		case <-ctx.Done():
		case <-time.After(time.Second):
		}
	}
}

func (s *Server) handleEvent(ctx context.Context, payload []byte) {
	var ev judgeEvent
	if err := json.Unmarshal(payload, &ev); err != nil {
		s.log.Warn("malformed event", "err", err)
		return
	}
	switch ev.Type {
	case "verdict":
		if ev.ContestID != nil {
			if err := s.board.UpdateUser(ctx, *ev.ContestID, ev.UserID); err != nil {
				s.log.Error("update standings", "contest", *ev.ContestID, "err", err)
			}
			msg, _ := json.Marshal(map[string]any{"type": "standings", "contest_id": *ev.ContestID})
			s.hub.Broadcast(msg)
		}
		s.hub.SendUser(ev.UserID, payload)
	case "ratings":
		s.hub.Broadcast(payload)
	case "handoff":
		// Published by the API itself (handoff.go) for the owner's open pages.
		s.hub.SendUser(ev.UserID, payload)
	}
}
