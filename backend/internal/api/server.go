// Package api is the halmos.gg HTTP API (/api/v1/*, /ws/events, /healthz).
package api

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"regexp"
	"strconv"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/redis/go-redis/v9"

	"github.com/andr3eee1/halmos/backend/internal/auth"
	"github.com/andr3eee1/halmos/backend/internal/config"
	"github.com/andr3eee1/halmos/backend/internal/events"
	"github.com/andr3eee1/halmos/backend/internal/handoff"
	"github.com/andr3eee1/halmos/backend/internal/standings"
)

type Server struct {
	cfg     config.Config
	db      *pgxpool.Pool
	rdb     *redis.Client
	sess    *auth.Sessions
	board   *standings.Board
	hub     *events.Hub
	handoff *handoff.Store
	log     *slog.Logger
}

func New(cfg config.Config, db *pgxpool.Pool, rdb *redis.Client, log *slog.Logger) *Server {
	s := &Server{
		cfg:   cfg,
		db:    db,
		rdb:   rdb,
		sess:  &auth.Sessions{RDB: rdb, Secret: cfg.SessionSecret, TTL: 30 * 24 * time.Hour},
		board: &standings.Board{DB: db, RDB: rdb},
		hub:   events.NewHub(),
		log:   log,
	}
	s.handoff = newHandoffStore(s)
	return s
}

func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()
	route := func(pattern string, fn handlerFunc) { mux.Handle(pattern, s.wrap(fn)) }

	mux.HandleFunc("GET /healthz", s.health)
	mux.HandleFunc("GET /ws/events", s.websocket)

	route("POST /api/v1/auth/register", s.register)
	route("POST /api/v1/auth/login", s.login)
	route("POST /api/v1/auth/logout", s.logout)
	route("GET /api/v1/me", s.me)

	route("GET /api/v1/users/{handle}", s.userProfile)
	route("GET /api/v1/leaderboard", s.leaderboard)

	route("GET /api/v1/problems", s.listProblems)
	route("GET /api/v1/problems/{slug}", s.getProblem)

	route("GET /api/v1/contests", s.listContests)
	route("GET /api/v1/contests/{slug}", s.getContest)
	route("POST /api/v1/contests/{slug}/register", s.registerContest)
	route("DELETE /api/v1/contests/{slug}/register", s.unregisterContest)
	route("GET /api/v1/contests/{slug}/standings", s.contestStandings)

	route("POST /api/v1/submissions", s.createSubmission)
	route("GET /api/v1/submissions", s.listSubmissions)
	route("GET /api/v1/submissions/{id}", s.getSubmission)
	route("GET /api/v1/submissions/{id}/attachments/{ordinal}", s.getAttachment)

	route("POST /api/v1/photo-handoffs", s.createHandoff)
	route("GET /api/v1/photo-handoffs/{id}", s.getHandoff)
	route("GET /api/v1/photo-handoffs/{id}/photos/{ordinal}", s.getHandoffPhoto)
	route("DELETE /api/v1/photo-handoffs/{id}", s.deleteHandoff)
	route("GET /api/v1/phone-upload", s.phoneStatus)
	route("POST /api/v1/phone-upload/redeem", s.phoneRedeem)
	route("POST "+phoneUploadPath, s.phoneUpload)

	route("POST /api/v1/admin/problems", s.adminCreateProblem)
	route("PUT /api/v1/admin/problems/{slug}", s.adminUpdateProblem)
	route("PUT /api/v1/admin/problems/{slug}/checkpoints/{ordinal}", s.adminPutCheckpoint)
	route("POST /api/v1/admin/contests", s.adminCreateContest)
	route("PUT /api/v1/admin/contests/{slug}", s.adminUpdateContest)
	route("PUT /api/v1/admin/contests/{slug}/problems/{label}", s.adminPutContestProblem)
	route("POST /api/v1/admin/contests/{slug}/finalize", s.adminFinalizeContest)
	route("POST /api/v1/admin/submissions/{id}/rejudge", s.adminRejudge)
	route("GET /api/v1/admin/overview", s.adminOverview)
	route("GET /api/v1/admin/judge-stats", s.adminJudgeStats)
	route("POST /api/v1/admin/try-proof", s.adminTryProof)
	route("GET /api/v1/admin/problems", s.adminListProblems)
	route("DELETE /api/v1/admin/problems/{slug}/checkpoints/{ordinal}", s.adminDeleteCheckpoint)
	route("POST /api/v1/admin/problems/{slug}/rejudge", s.adminRejudgeProblem)
	route("DELETE /api/v1/admin/contests/{slug}/problems/{label}", s.adminDeleteContestProblem)
	route("GET /api/v1/admin/submissions", s.adminListSubmissions)
	route("POST /api/v1/admin/submissions/rejudge", s.adminRejudgeMany)
	route("POST /api/v1/admin/reviews/{id}", s.adminReviewProof)
	route("GET /api/v1/admin/users", s.adminListUsers)
	route("PUT /api/v1/admin/users/{handle}", s.adminUpdateUser)
	route("GET /api/v1/admin/plagiarism", s.adminListPlagiarism)
	route("POST /api/v1/admin/plagiarism/{id}", s.adminReviewPlagiarism)

	mux.Handle("/api/", s.wrap(func(w http.ResponseWriter, r *http.Request) error {
		return errNotFound("no such endpoint")
	}))
	return s.middleware(mux)
}

// ---------------------------------------------------------------- errors

type apiError struct {
	Status  int    `json:"-"`
	Code    string `json:"code"`
	Message string `json:"message"`
}

func (e *apiError) Error() string {
	return e.Message
}

func errBadRequest(msg string, a ...any) error {
	return &apiError{http.StatusBadRequest, "bad_request", fmt.Sprintf(msg, a...)}
}

func errUnauthorized() error {
	return &apiError{http.StatusUnauthorized, "unauthorized", "sign in required"}
}

func errForbidden(msg string) error {
	return &apiError{http.StatusForbidden, "forbidden", msg}
}

func errNotFound(msg string) error {
	return &apiError{http.StatusNotFound, "not_found", msg}
}

func errConflict(msg string) error {
	return &apiError{http.StatusConflict, "conflict", msg}
}

func errTooMany(msg string) error {
	return &apiError{http.StatusTooManyRequests, "rate_limited", msg}
}

// pgError maps constraint violations to client errors with the database's
// own explanation; anything else stays an internal error.
func pgError(err error) error {
	var pe *pgconn.PgError
	if errors.As(err, &pe) {
		switch pe.Code {
		case "23505":
			return errConflict("already exists (" + pe.ConstraintName + ")")
		case "23514", "23502", "22P02", "22007", "22008":
			return errBadRequest("%s", pe.Message)
		case "23503":
			return errBadRequest("references a missing or protected record (%s)", pe.ConstraintName)
		}
	}
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("not found")
	}
	return err
}

// ------------------------------------------------------------- plumbing

type handlerFunc func(w http.ResponseWriter, r *http.Request) error

func (s *Server) wrap(fn handlerFunc) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		err := fn(w, r)
		if err == nil {
			return
		}
		var ae *apiError
		if !errors.As(err, &ae) {
			var mbe *http.MaxBytesError
			if errors.As(err, &mbe) {
				ae = &apiError{
					http.StatusRequestEntityTooLarge,
					"too_large",
					"request body is too large",
				}
			} else {
				s.log.Error("request failed", "method", r.Method, "path", r.URL.Path, "err", err)
				ae = &apiError{http.StatusInternalServerError, "internal", "internal error"}
			}
		}
		writeJSON(w, ae.Status, map[string]any{"error": ae})
	})
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

func decode(r *http.Request, v any) error {
	dec := json.NewDecoder(r.Body)
	dec.DisallowUnknownFields()
	if err := dec.Decode(v); err != nil {
		var mbe *http.MaxBytesError
		if errors.As(err, &mbe) {
			return err
		}
		return errBadRequest("invalid JSON body: %v", err)
	}
	return nil
}

func pageParams(r *http.Request) (limit, offset int) {
	limit, offset = 50, 0
	if v, err := strconv.Atoi(r.URL.Query().Get("limit")); err == nil && v > 0 {
		limit = min(v, 100)
	}
	if v, err := strconv.Atoi(r.URL.Query().Get("offset")); err == nil && v > 0 {
		offset = v
	}
	return
}

var slugRe = regexp.MustCompile(`^[a-z0-9]+(-[a-z0-9]+)*$`)

// ----------------------------------------------------------- middleware

type ctxKey int

const userKey ctxKey = 1

type user struct {
	ID     int64  `json:"id"`
	Handle string `json:"handle"`
	Email  string `json:"email"`
	Role   string `json:"role"`
	Tier   string `json:"tier"`
	Rating int    `json:"rating"`
}

func (u *user) staff() bool {
	return u != nil && (u.Role == "setter" || u.Role == "admin")
}

func (u *user) admin() bool {
	return u != nil && u.Role == "admin"
}

func currentUser(r *http.Request) *user {
	u, _ := r.Context().Value(userKey).(*user)
	return u
}

func requireUser(r *http.Request) (*user, error) {
	if u := currentUser(r); u != nil {
		return u, nil
	}
	return nil, errUnauthorized()
}

type statusWriter struct {
	http.ResponseWriter
	status int
}

func (w *statusWriter) WriteHeader(code int) {
	w.status = code
	w.ResponseWriter.WriteHeader(code)
}

func (w *statusWriter) Unwrap() http.ResponseWriter {
	return w.ResponseWriter
}

// Hijack lets the WebSocket upgrade through the logging wrapper.
func (w *statusWriter) Hijack() (net.Conn, *bufio.ReadWriter, error) {
	hj, ok := w.ResponseWriter.(http.Hijacker)
	if !ok {
		return nil, nil, errors.New("hijacking not supported")
	}
	if w.status == 0 {
		w.status = http.StatusSwitchingProtocols
	}
	return hj.Hijack()
}

func (s *Server) middleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w}
		defer func() {
			if p := recover(); p != nil {
				s.log.Error("panic", "path", r.URL.Path, "panic", fmt.Sprint(p))
				if sw.status == 0 {
					writeJSON(
						sw,
						http.StatusInternalServerError,
						map[string]any{"error": &apiError{500, "internal", "internal error"}},
					)
				}
			}
			if r.URL.Path != "/healthz" {
				s.log.Info(
					"http",
					"method",
					r.Method,
					"path",
					r.URL.Path,
					"status",
					sw.status,
					"ms",
					time.Since(start).Milliseconds(),
					"request_id",
					r.Header.Get("X-Request-ID"),
				)
			}
		}()
		// Proof photos raise the body limit for that one endpoint only.
		limit := int64(128 << 10)
		if r.Method == http.MethodPost && r.URL.Path == "/api/v1/submissions" && isMultipart(r) {
			limit = maxUploadBytes
		} else if r.Method == http.MethodPost && r.URL.Path == phoneUploadPath {
			limit = maxPhotoBytes + 1<<10
		}
		r.Body = http.MaxBytesReader(sw, r.Body, limit)

		// Cross-site request forgery: cookies are SameSite=Lax, and state-changing
		// requests carrying a foreign Origin are refused outright.
		if r.Method != http.MethodGet && r.Method != http.MethodHead {
			if o := r.Header.Get("Origin"); o != "" && s.cfg.PublicOrigin != "" &&
				o != s.cfg.PublicOrigin {
				writeJSON(
					sw,
					http.StatusForbidden,
					map[string]any{
						"error": &apiError{403, "bad_origin", "cross-origin request refused"},
					},
				)
				return
			}
		}

		if c, err := r.Cookie(auth.CookieName); err == nil {
			if u, err := s.loadSessionUser(r.Context(), c.Value); err != nil {
				s.log.Error("session lookup", "err", err)
			} else if u != nil {
				r = r.WithContext(context.WithValue(r.Context(), userKey, u))
			}
		}
		next.ServeHTTP(sw, r)
		if sw.status == 0 {
			sw.status = http.StatusOK
		}
	})
}

func (s *Server) loadSessionUser(ctx context.Context, token string) (*user, error) {
	id, err := s.sess.Lookup(ctx, token)
	if err != nil || id == 0 {
		return nil, err
	}
	u := &user{}
	var banned *time.Time
	err = s.db.QueryRow(
		ctx,
		`SELECT id, handle, email, role::text, tier::text, rating, banned_at FROM users WHERE id = $1`,
		id,
	).
		Scan(&u.ID, &u.Handle, &u.Email, &u.Role, &u.Tier, &u.Rating, &banned)
	if errors.Is(err, pgx.ErrNoRows) || banned != nil {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	return u, nil
}

func (s *Server) health(w http.ResponseWriter, r *http.Request) {
	ctx, cancel := context.WithTimeout(r.Context(), 2*time.Second)
	defer cancel()
	if err := s.db.Ping(ctx); err != nil {
		writeJSON(
			w,
			http.StatusServiceUnavailable,
			map[string]string{"status": "postgres unavailable"},
		)
		return
	}
	if err := s.rdb.Ping(ctx).Err(); err != nil {
		writeJSON(
			w,
			http.StatusServiceUnavailable,
			map[string]string{"status": "redis unavailable"},
		)
		return
	}
	writeJSON(w, http.StatusOK, map[string]string{"status": "ok"})
}
