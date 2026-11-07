package api

import (
	"errors"
	"net/http"
	"regexp"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"

	"github.com/andr3eee1/halmos/backend/internal/auth"
)

var (
	handleRe = regexp.MustCompile(`^[A-Za-z0-9_]{3,24}$`)
	emailRe  = regexp.MustCompile(`^[^@\s]+@[^@\s]+\.[^@\s]+$`)
)

func (s *Server) setSession(w http.ResponseWriter, r *http.Request, userID int64) error {
	token, err := s.sess.Create(r.Context(), userID)
	if err != nil {
		return err
	}
	http.SetCookie(w, &http.Cookie{
		Name:     auth.CookieName,
		Value:    token,
		Path:     "/",
		MaxAge:   int(s.sess.TTL / time.Second),
		HttpOnly: true,
		Secure:   s.cfg.CookieSecure,
		SameSite: http.SameSiteLaxMode,
	})
	return nil
}

func (s *Server) register(w http.ResponseWriter, r *http.Request) error {
	var body struct {
		Handle   string `json:"handle"`
		Email    string `json:"email"`
		Password string `json:"password"`
	}
	if err := decode(r, &body); err != nil {
		return err
	}
	body.Email = strings.TrimSpace(body.Email)
	switch {
	case !handleRe.MatchString(body.Handle):
		return errBadRequest("handle must be 3-24 letters, digits or underscores")
	case len(body.Email) > 254 || !emailRe.MatchString(body.Email):
		return errBadRequest("invalid email address")
	case len(body.Password) < 10 || len(body.Password) > 256:
		return errBadRequest("password must be 10-256 characters")
	}
	hash, err := auth.HashPassword(body.Password)
	if err != nil {
		return err
	}
	var id int64
	err = s.db.QueryRow(r.Context(),
		`INSERT INTO users (handle, email, password_hash) VALUES ($1, $2, $3) RETURNING id`,
		body.Handle, body.Email, hash).Scan(&id)
	var pe *pgconn.PgError
	if errors.As(err, &pe) && pe.Code == "23505" {
		if strings.Contains(pe.ConstraintName, "email") {
			return errConflict("email is already registered")
		}
		return errConflict("handle is taken")
	}
	if err != nil {
		return pgError(err)
	}
	if err := s.setSession(w, r, id); err != nil {
		return err
	}
	u, err := s.loadUser(r, id)
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusCreated, map[string]any{"user": u})
	return nil
}

func (s *Server) loadUser(r *http.Request, id int64) (*user, error) {
	u := &user{}
	err := s.db.QueryRow(r.Context(),
		`SELECT id, handle, email, role::text, tier::text, rating FROM users WHERE id = $1`, id).
		Scan(&u.ID, &u.Handle, &u.Email, &u.Role, &u.Tier, &u.Rating)
	return u, err
}

func (s *Server) login(w http.ResponseWriter, r *http.Request) error {
	var body struct {
		Login    string `json:"login"`
		Password string `json:"password"`
	}
	if err := decode(r, &body); err != nil {
		return err
	}
	if body.Login == "" || len(body.Password) > 256 {
		return errBadRequest("login and password are required")
	}
	var id int64
	var hash string
	var banned *time.Time
	err := s.db.QueryRow(
		r.Context(),
		`SELECT id, password_hash, banned_at FROM users WHERE handle = $1 OR email = $1`,
		strings.TrimSpace(body.Login),
	).
		Scan(&id, &hash, &banned)
	if errors.Is(err, pgx.ErrNoRows) {
		auth.BurnHash(body.Password)
		return &apiError{http.StatusUnauthorized, "bad_credentials", "wrong login or password"}
	}
	if err != nil {
		return err
	}
	ok, err := auth.VerifyPassword(body.Password, hash)
	if err != nil {
		return err
	}
	if !ok {
		return &apiError{http.StatusUnauthorized, "bad_credentials", "wrong login or password"}
	}
	if banned != nil {
		return errForbidden("account is banned")
	}
	if err := s.setSession(w, r, id); err != nil {
		return err
	}
	u, err := s.loadUser(r, id)
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"user": u})
	return nil
}

func (s *Server) logout(w http.ResponseWriter, r *http.Request) error {
	if c, err := r.Cookie(auth.CookieName); err == nil {
		if err := s.sess.Delete(r.Context(), c.Value); err != nil {
			return err
		}
	}
	http.SetCookie(w, &http.Cookie{Name: auth.CookieName, Value: "", Path: "/", MaxAge: -1,
		HttpOnly: true, Secure: s.cfg.CookieSecure, SameSite: http.SameSiteLaxMode})
	w.WriteHeader(http.StatusNoContent)
	return nil
}

// me reports the signed-in user, or {"user": null} for anonymous visitors
// (not an error: every page load asks).
func (s *Server) me(w http.ResponseWriter, r *http.Request) error {
	writeJSON(w, http.StatusOK, map[string]any{"user": currentUser(r)})
	return nil
}

func (s *Server) userProfile(w http.ResponseWriter, r *http.Request) error {
	type profile struct {
		Handle        string    `json:"handle"`
		DisplayName   *string   `json:"display_name"`
		CountryCode   *string   `json:"country_code"`
		Rating        int       `json:"rating"`
		MaxRating     int       `json:"max_rating"`
		RatedContests int       `json:"rated_contests"`
		Halmos        int       `json:"halmos_count"`
		JoinedAt      time.Time `json:"joined_at"`
	}
	type change struct {
		Contest   string    `json:"contest"`
		Title     string    `json:"title"`
		Rank      int       `json:"rank"`
		OldRating int       `json:"old_rating"`
		NewRating int       `json:"new_rating"`
		Delta     int       `json:"delta"`
		At        time.Time `json:"at"`
	}
	var p profile
	var id int64
	// One snapshot for the profile and its rating history, so a rating update
	// committed between the two reads cannot show the new history next to
	// the old rating.
	tx, err := s.db.BeginTx(r.Context(), pgx.TxOptions{
		IsoLevel:   pgx.RepeatableRead,
		AccessMode: pgx.ReadOnly,
	})
	if err != nil {
		return err
	}
	defer tx.Rollback(r.Context())
	err = tx.QueryRow(r.Context(), `
		SELECT id, handle, display_name, country_code, rating, max_rating, rated_contests, created_at,
		       (SELECT count(DISTINCT problem_id) FROM submissions
		         WHERE user_id = u.id AND verdict = 'halmos' AND kind = 'answer')
		  FROM users u WHERE handle = $1 AND banned_at IS NULL`, r.PathValue("handle")).
		Scan(&id, &p.Handle, &p.DisplayName, &p.CountryCode, &p.Rating, &p.MaxRating,
			&p.RatedContests, &p.JoinedAt, &p.Halmos)
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("no such user")
	}
	if err != nil {
		return err
	}
	rows, err := tx.Query(r.Context(), `
		SELECT c.slug, c.title, rc.rank, rc.old_rating, rc.new_rating, rc.delta, rc.created_at
		  FROM rating_changes rc JOIN contests c ON c.id = rc.contest_id
		 WHERE rc.user_id = $1 ORDER BY rc.created_at`, id)
	if err != nil {
		return err
	}
	history, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (change, error) {
		var c change
		err := row.Scan(&c.Contest, &c.Title, &c.Rank, &c.OldRating, &c.NewRating, &c.Delta, &c.At)
		return c, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"user": p, "rating_history": history})
	return nil
}

func (s *Server) leaderboard(w http.ResponseWriter, r *http.Request) error {
	type entry struct {
		Rank          int     `json:"rank"`
		Handle        string  `json:"handle"`
		CountryCode   *string `json:"country_code"`
		Rating        int     `json:"rating"`
		MaxRating     int     `json:"max_rating"`
		RatedContests int     `json:"rated_contests"`
	}
	limit, offset := pageParams(r)
	rows, err := s.db.Query(r.Context(), `
		SELECT handle, country_code, rating, max_rating, rated_contests
		  FROM users WHERE banned_at IS NULL AND rated_contests > 0
		 ORDER BY rating DESC, id LIMIT $1 OFFSET $2`, limit, offset)
	if err != nil {
		return err
	}
	i := offset
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (entry, error) {
		var e entry
		i++
		e.Rank = i
		err := row.Scan(&e.Handle, &e.CountryCode, &e.Rating, &e.MaxRating, &e.RatedContests)
		return e, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"users": list})
	return nil
}
