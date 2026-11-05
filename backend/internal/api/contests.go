package api

import (
	"context"
	"errors"
	"net/http"
	"time"

	"github.com/jackc/pgx/v5"

	"github.com/andr3eee1/halmos/backend/internal/standings"
)

type contestRow struct {
	ID             int64
	Slug           string
	Title          string
	Description    string
	Start          time.Time
	End            time.Time
	Freeze         *time.Time
	Penalty        int
	Rated          bool
	Published      bool
	RatingsApplied *time.Time
}

func (c *contestRow) status(now time.Time) string {
	switch {
	case now.Before(c.Start):
		return "upcoming"
	case now.Before(c.End):
		return "running"
	}
	return "ended"
}

func (c *contestRow) json(now time.Time) map[string]any {
	return map[string]any{
		"id":                    c.ID,
		"slug":                  c.Slug,
		"title":                 c.Title,
		"description_typst":     c.Description,
		"starts_at":             c.Start,
		"ends_at":               c.End,
		"freeze_at":             c.Freeze,
		"wrong_penalty_seconds": c.Penalty,
		"is_rated":              c.Rated,
		"is_published":          c.Published,
		"status":                c.status(now),
		"ratings_applied":       c.RatingsApplied != nil,
	}
}

const contestCols = `id, slug, title, description_typst, starts_at, ends_at, freeze_at,
	wrong_penalty_seconds,
	is_rated, is_published, ratings_applied_at`

func scanContest(row pgx.Row) (*contestRow, error) {
	c := &contestRow{}
	err := row.Scan(
		&c.ID,
		&c.Slug,
		&c.Title,
		&c.Description,
		&c.Start,
		&c.End,
		&c.Freeze,
		&c.Penalty,
		&c.Rated,
		&c.Published,
		&c.RatingsApplied,
	)
	return c, err
}

// loadContest returns a contest the user may see (published, or staff).
func (s *Server) loadContest(ctx context.Context, slug string, u *user) (*contestRow, error) {
	c, err := scanContest(
		s.db.QueryRow(ctx, `SELECT `+contestCols+` FROM contests WHERE slug = $1`, slug),
	)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && !c.Published && !u.staff()) {
		return nil, errNotFound("no such contest")
	}
	return c, err
}

func (s *Server) listContests(w http.ResponseWriter, r *http.Request) error {
	u := currentUser(r)
	rows, err := s.db.Query(r.Context(), `SELECT `+contestCols+`,
		(SELECT count(*) FROM contest_registrations cr WHERE cr.contest_id = c.id)
		  FROM contests c WHERE c.is_published OR $1
		 ORDER BY c.starts_at DESC LIMIT 100`, u.staff())
	if err != nil {
		return err
	}
	now := time.Now()
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (map[string]any, error) {
		c := &contestRow{}
		var n int
		err := row.Scan(
			&c.ID,
			&c.Slug,
			&c.Title,
			&c.Description,
			&c.Start,
			&c.End,
			&c.Freeze,
			&c.Penalty,
			&c.Rated,
			&c.Published,
			&c.RatingsApplied,
			&n,
		)
		out := c.json(now)
		delete(out, "description_typst")
		out["registrants"] = n
		return out, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"contests": list})
	return nil
}

func (s *Server) getContest(w http.ResponseWriter, r *http.Request) error {
	u := currentUser(r)
	c, err := s.loadContest(r.Context(), r.PathValue("slug"), u)
	if err != nil {
		return err
	}
	now := time.Now()
	out := c.json(now)
	var n int
	err = s.db.QueryRow(r.Context(),
		`SELECT count(*) FROM contest_registrations WHERE contest_id = $1`, c.ID).Scan(&n)
	if err != nil {
		return err
	}
	out["registrants"] = n
	if u != nil {
		var reg bool
		if err := s.db.QueryRow(r.Context(),
			`SELECT EXISTS (SELECT 1 FROM contest_registrations
			                 WHERE contest_id = $1 AND user_id = $2)`,
			c.ID, u.ID).Scan(&reg); err != nil {
			return err
		}
		out["registered"] = reg
	}
	// The problem set stays hidden until the start, except to staff.
	if !now.Before(c.Start) || u.staff() {
		type cp struct {
			Label  string `json:"label"`
			Points int    `json:"points"`
			Slug   string `json:"slug"`
			Title  string `json:"title"`
			Kind   string `json:"kind"`
		}
		rows, err := s.db.Query(r.Context(), `
			SELECT cp.label, cp.points, p.slug, p.title, p.kind::text
			  FROM contest_problems cp JOIN problems p ON p.id = cp.problem_id
			 WHERE cp.contest_id = $1 ORDER BY cp.label`, c.ID)
		if err != nil {
			return err
		}
		probs, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (cp, error) {
			var x cp
			err := row.Scan(&x.Label, &x.Points, &x.Slug, &x.Title, &x.Kind)
			return x, err
		})
		if err != nil {
			return err
		}
		out["problems"] = probs
	}
	writeJSON(w, http.StatusOK, map[string]any{"contest": out})
	return nil
}

func (s *Server) registerContest(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	c, err := s.loadContest(r.Context(), r.PathValue("slug"), u)
	if err != nil {
		return err
	}
	if !time.Now().Before(c.End) {
		return errConflict("contest has ended")
	}
	if _, err := s.db.Exec(r.Context(), `
		INSERT INTO contest_registrations (contest_id, user_id) VALUES ($1, $2)
		ON CONFLICT (contest_id, user_id) DO NOTHING`, c.ID, u.ID); err != nil {
		return pgError(err)
	}
	writeJSON(w, http.StatusOK, map[string]any{"registered": true})
	return nil
}

func (s *Server) unregisterContest(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	c, err := s.loadContest(r.Context(), r.PathValue("slug"), u)
	if err != nil {
		return err
	}
	if !time.Now().Before(c.Start) {
		return errConflict("cannot unregister after the contest has started")
	}
	if _, err := s.db.Exec(r.Context(),
		`DELETE FROM contest_registrations WHERE contest_id = $1 AND user_id = $2`,
		c.ID, u.ID); err != nil {
		return pgError(err)
	}
	writeJSON(w, http.StatusOK, map[string]any{"registered": false})
	return nil
}

func (s *Server) contestStandings(w http.ResponseWriter, r *http.Request) error {
	u := currentUser(r)
	c, err := s.loadContest(r.Context(), r.PathValue("slug"), u)
	if err != nil {
		return err
	}
	now := time.Now()
	view := standings.ViewPublic
	if !now.Before(c.End) || (u.staff() && r.URL.Query().Get("view") == "live") {
		view = standings.ViewLive
	}
	rows := []standings.Row{}
	if !now.Before(c.Start) {
		if rows, err = s.board.Get(r.Context(), c.ID, view); err != nil {
			return err
		}
	}
	var final bool
	if err := s.db.QueryRow(r.Context(),
		`SELECT EXISTS (SELECT 1 FROM contest_results WHERE contest_id = $1)`,
		c.ID).Scan(&final); err != nil {
		return err
	}
	frozen := view == standings.ViewPublic && c.Freeze != nil && !now.Before(*c.Freeze)
	total := len(rows)
	limit, offset := pageParams(r)
	if r.URL.Query().Get("limit") == "" {
		limit = total
	}
	lo, hi := min(offset, total), min(offset+limit, total)
	writeJSON(w, http.StatusOK, map[string]any{
		"contest": c.Slug,
		"view":    view,
		"frozen":  frozen,
		"final":   final,
		"total":   total,
		"rows":    rows[lo:hi],
	})
	return nil
}
