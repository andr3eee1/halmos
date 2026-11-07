package api

import (
	"errors"
	"net/http"
	"strconv"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
)

// Admin panel: overview, lists with filters, bulk rejudge, proof review
// decisions and user management. Authoring lives in admin.go.

// ------------------------------------------------------------- overview

type recentSubmission struct {
	ID        int64     `json:"id"`
	Handle    string    `json:"handle"`
	Problem   string    `json:"problem"`
	Kind      string    `json:"kind"`
	Status    string    `json:"status"`
	Verdict   *string   `json:"verdict"`
	Score     *int      `json:"score"`
	CreatedAt time.Time `json:"created_at"`
}

func (s *Server) adminOverview(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	ctx := r.Context()
	var o struct {
		Queued         int `json:"queued"`
		Judging        int `json:"judging"`
		Review         int `json:"review"`
		Flagged        int `json:"flagged"`
		Submissions24h int `json:"submissions_24h"`
		Accepted24h    int `json:"accepted_24h"`
		Problems       int `json:"problems"`
		PublicProblems int `json:"public_problems"`
		AutoChecked    int `json:"auto_checked"`
		RunningNow     int `json:"running_contests"`
		Upcoming       int `json:"upcoming_contests"`
		Users          int `json:"users"`
		NewUsers7d     int `json:"new_users_7d"`
	}
	err := s.db.QueryRow(ctx, `
		SELECT
		  (SELECT count(*) FROM submissions WHERE status = 'queued'),
		  (SELECT count(*) FROM submissions WHERE status = 'judging'),
		  (SELECT count(*) FROM submissions WHERE status = 'review'),
		  (SELECT count(*) FROM plagiarism_reports WHERE status = 'flagged'),
		  (SELECT count(*) FROM submissions WHERE created_at > now() - interval '24 hours'),
		  (SELECT count(*) FROM submissions
		    WHERE created_at > now() - interval '24 hours' AND verdict = 'halmos'),
		  (SELECT count(*) FROM problems),
		  (SELECT count(*) FROM problems WHERE is_public),
		  (SELECT count(*) FROM problems WHERE proof_spec IS NOT NULL),
		  (SELECT count(*) FROM contests WHERE starts_at <= now() AND ends_at > now()),
		  (SELECT count(*) FROM contests WHERE starts_at > now()),
		  (SELECT count(*) FROM users),
		  (SELECT count(*) FROM users WHERE created_at > now() - interval '7 days')`).
		Scan(&o.Queued, &o.Judging, &o.Review, &o.Flagged, &o.Submissions24h,
			&o.Accepted24h, &o.Problems, &o.PublicProblems, &o.AutoChecked,
			&o.RunningNow, &o.Upcoming, &o.Users, &o.NewUsers7d)
	if err != nil {
		return err
	}
	rows, err := s.db.Query(ctx, `
		SELECT s.id, u.handle, p.slug, s.kind::text, s.status::text, s.verdict::text,
		       s.score, s.created_at
		  FROM submissions s
		  JOIN users u ON u.id = s.user_id
		  JOIN problems p ON p.id = s.problem_id
		 ORDER BY s.id DESC LIMIT 8`)
	if err != nil {
		return err
	}
	recent, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (recentSubmission, error) {
		var x recentSubmission
		err := row.Scan(&x.ID, &x.Handle, &x.Problem, &x.Kind, &x.Status, &x.Verdict,
			&x.Score, &x.CreatedAt)
		return x, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"overview": o, "recent": recent})
	return nil
}

// ------------------------------------------------------------- problems

type adminProblemRow struct {
	Slug        string    `json:"slug"`
	Title       string    `json:"title"`
	Kind        string    `json:"kind"`
	Difficulty  *int      `json:"difficulty"`
	IsPublic    bool      `json:"is_public"`
	AutoChecked bool      `json:"auto_checked"`
	Checkpoints int       `json:"checkpoints"`
	Submissions int       `json:"submissions"`
	Solvers     int       `json:"solvers"`
	UpdatedAt   time.Time `json:"updated_at"`
}

// adminListProblems lists every problem, public or not, newest first.
func (s *Server) adminListProblems(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	q := strings.TrimSpace(r.URL.Query().Get("q"))
	rows, err := s.db.Query(r.Context(), `
		SELECT p.slug, p.title, p.kind::text, p.difficulty, p.is_public,
		       p.proof_spec IS NOT NULL,
		       (SELECT count(*) FROM problem_checkpoints k WHERE k.problem_id = p.id),
		       (SELECT count(*) FROM submissions s WHERE s.problem_id = p.id),
		       (SELECT count(DISTINCT s.user_id) FROM submissions s
		         WHERE s.problem_id = p.id AND s.verdict = 'halmos'),
		       p.updated_at
		  FROM problems p
		 WHERE $1 = '' OR p.slug ILIKE '%' || $1 || '%' OR p.title ILIKE '%' || $1 || '%'
		 ORDER BY p.updated_at DESC LIMIT 200`, q)
	if err != nil {
		return err
	}
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (adminProblemRow, error) {
		var p adminProblemRow
		err := row.Scan(&p.Slug, &p.Title, &p.Kind, &p.Difficulty, &p.IsPublic, &p.AutoChecked,
			&p.Checkpoints, &p.Submissions, &p.Solvers, &p.UpdatedAt)
		return p, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"problems": list})
	return nil
}

func (s *Server) adminDeleteCheckpoint(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	ordinal, err := strconv.Atoi(r.PathValue("ordinal"))
	if err != nil {
		return errNotFound("no such checkpoint")
	}
	tag, err := s.db.Exec(r.Context(), `
		DELETE FROM problem_checkpoints k USING problems p
		 WHERE p.id = k.problem_id AND p.slug = $1 AND k.ordinal = $2`,
		r.PathValue("slug"), ordinal)
	if isFKViolation(err) {
		return errConflict("submissions were made to this checkpoint; it can be edited but not deleted")
	}
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errNotFound("no such checkpoint")
	}
	w.WriteHeader(http.StatusNoContent)
	return nil
}

func isFKViolation(err error) bool {
	var pe *pgconn.PgError
	return errors.As(err, &pe) && pe.Code == "23503"
}

// ------------------------------------------------------------- contests

func (s *Server) adminDeleteContestProblem(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	var cid int64
	err := s.db.QueryRow(r.Context(), `
		DELETE FROM contest_problems cp USING contests c
		 WHERE c.id = cp.contest_id AND c.slug = $1 AND cp.label = $2
		RETURNING cp.contest_id`,
		r.PathValue("slug"), r.PathValue("label")).Scan(&cid)
	if isFKViolation(err) {
		return errConflict("contestants already submitted to this problem; it cannot be removed")
	}
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("no such contest problem")
	}
	if err != nil {
		return pgError(err)
	}
	if err := s.board.Invalidate(r.Context(), cid); err != nil {
		return err
	}
	w.WriteHeader(http.StatusNoContent)
	return nil
}

// ---------------------------------------------------------- submissions

type adminSubmissionRow struct {
	ID        int64      `json:"id"`
	Handle    string     `json:"handle"`
	Problem   string     `json:"problem"`
	Title     string     `json:"problem_title"`
	Contest   *string    `json:"contest"`
	Kind      string     `json:"kind"`
	Status    string     `json:"status"`
	Verdict   *string    `json:"verdict"`
	Score     *int       `json:"score"`
	Attempt   int        `json:"attempt"`
	CreatedAt time.Time  `json:"created_at"`
	JudgedAt  *time.Time `json:"judged_at"`
}

// adminListSubmissions lists everyone's submissions, newest first, with
// optional filters and keyset paging (?before=<id>).
func (s *Server) adminListSubmissions(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	q := r.URL.Query()
	limit, _ := pageParams(r)
	before := int64(0)
	if v, err := strconv.ParseInt(q.Get("before"), 10, 64); err == nil {
		before = v
	}
	// Only the filters in use go into the query, compared as enums, so each
	// can use its index (status: submissions_pending_idx, verdict and kind:
	// their (column, id) indexes) and the newest rows come first.
	where := []string{"true"}
	args := []any{}
	filter := func(cond string, v any) {
		args = append(args, v)
		where = append(where, strings.ReplaceAll(cond, "$?", "$"+strconv.Itoa(len(args))))
	}
	for _, f := range []struct{ key, cond string }{
		{"status", "s.status = $?::submission_status"},
		{"verdict", "s.verdict = $?::verdict_code"},
		{"kind", "s.kind = $?::submission_kind"},
	} {
		v := q.Get(f.key)
		if v == "" {
			continue
		}
		if !enumValues[f.key][v] {
			return errBadRequest("unknown %s %q", f.key, v)
		}
		filter(f.cond, v)
	}
	if v := q.Get("problem"); v != "" {
		filter("p.slug = $?", v)
	}
	if v := q.Get("user"); v != "" {
		filter("u.handle = $?", v)
	}
	if v := q.Get("contest"); v != "" {
		filter("c.slug = $?", v)
	}
	if before > 0 {
		filter("s.id < $?", before)
	}
	args = append(args, limit)
	rows, err := s.db.Query(r.Context(), `
		SELECT s.id, u.handle, p.slug, p.title, c.slug, s.kind::text, s.status::text,
		       s.verdict::text, s.score, s.latest_attempt, s.created_at, s.judged_at
		  FROM submissions s
		  JOIN users u ON u.id = s.user_id
		  JOIN problems p ON p.id = s.problem_id
		  LEFT JOIN contests c ON c.id = s.contest_id
		 WHERE `+strings.Join(where, " AND ")+`
		 ORDER BY s.id DESC LIMIT $`+strconv.Itoa(len(args)), args...)
	if err != nil {
		return err
	}
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (adminSubmissionRow, error) {
		var x adminSubmissionRow
		err := row.Scan(&x.ID, &x.Handle, &x.Problem, &x.Title, &x.Contest, &x.Kind, &x.Status,
			&x.Verdict, &x.Score, &x.Attempt, &x.CreatedAt, &x.JudgedAt)
		return x, err
	})
	if err != nil {
		return err
	}
	out := map[string]any{"submissions": list, "next_before": nil}
	if len(list) == limit {
		out["next_before"] = list[len(list)-1].ID
	}
	writeJSON(w, http.StatusOK, out)
	return nil
}

// rejudgeable: judged submissions, and proofs waiting for review.
const rejudgeable = `(status = 'judged' OR (kind = 'proof' AND status = 'review'))`

func (s *Server) requeue(r *http.Request, rows pgx.Rows, err error) (int, error) {
	if err != nil {
		return 0, err
	}
	ids, err := pgx.CollectRows(rows, pgx.RowTo[int64])
	if err != nil {
		return 0, err
	}
	for _, id := range ids {
		s.enqueue(r.Context(), id)
	}
	return len(ids), nil
}

// adminRejudgeMany re-queues up to 200 submissions by id.
func (s *Server) adminRejudgeMany(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireAdmin(r); err != nil {
		return err
	}
	var b struct {
		IDs []int64 `json:"ids"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	if len(b.IDs) == 0 || len(b.IDs) > 200 {
		return errBadRequest("ids must list 1-200 submissions")
	}
	rows, err := s.db.Query(r.Context(), `
		UPDATE submissions SET status = 'queued'
		 WHERE id = ANY($1) AND `+rejudgeable+` RETURNING id`, b.IDs)
	n, err := s.requeue(r, rows, err)
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusAccepted, map[string]any{"requeued": n})
	return nil
}

// adminRejudgeProblem re-queues every judged submission (and proof in
// review) of a problem, e.g. after fixing its solver or proof spec.
func (s *Server) adminRejudgeProblem(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireAdmin(r); err != nil {
		return err
	}
	rows, err := s.db.Query(r.Context(), `
		UPDATE submissions SET status = 'queued'
		 WHERE id IN (SELECT s.id FROM submissions s JOIN problems p ON p.id = s.problem_id
		               WHERE p.slug = $1 ORDER BY s.id DESC LIMIT 2000)
		   AND `+rejudgeable+` RETURNING id`, r.PathValue("slug"))
	n, err := s.requeue(r, rows, err)
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusAccepted, map[string]any{"requeued": n})
	return nil
}

// --------------------------------------------------------- proof review

type reviewOut struct {
	By            *string   `json:"by"`
	AcceptedLines []int32   `json:"accepted_lines"`
	Verdict       *string   `json:"verdict"`
	Score         *int      `json:"score"`
	Note          string    `json:"note"`
	CreatedAt     time.Time `json:"created_at"`
}

func (s *Server) proofReviews(r *http.Request, id int64) ([]reviewOut, error) {
	rows, err := s.db.Query(r.Context(), `
		SELECT u.handle, v.accepted_lines, v.verdict::text, v.score, v.note, v.created_at
		  FROM proof_reviews v LEFT JOIN users u ON u.id = v.reviewer_id
		 WHERE v.submission_id = $1 ORDER BY v.id`, id)
	if err != nil {
		return nil, err
	}
	return pgx.CollectRows(rows, func(row pgx.CollectableRow) (reviewOut, error) {
		var x reviewOut
		err := row.Scan(&x.By, &x.AcceptedLines, &x.Verdict, &x.Score, &x.Note, &x.CreatedAt)
		return x, err
	})
}

var gradeScores = map[string][2]int{
	"halmos":        {7, 7},
	"partial":       {1, 6},
	"wrong_answer":  {0, 0},
	"unproven_goal": {0, 0},
	"domain_error":  {0, 0},
	"parse_error":   {0, 0},
	"plagiarism":    {0, 0},
}

// adminReviewProof records a reviewer decision and re-queues the proof:
// accepted lines count as verified from now on, and a verdict, if given,
// is final. The judge writes the resulting verdict, with its report.
func (s *Server) adminReviewProof(w http.ResponseWriter, r *http.Request) error {
	u, err := requireStaff(r)
	if err != nil {
		return err
	}
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		return errNotFound("no such submission")
	}
	var b struct {
		AcceptLines []int   `json:"accept_lines"`
		Verdict     *string `json:"verdict"`
		Score       *int    `json:"score"`
		Note        string  `json:"note"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	if len(b.Note) > 2000 {
		return errBadRequest("note must be at most 2000 characters")
	}
	if b.Verdict == nil && len(b.AcceptLines) == 0 {
		return errBadRequest("accept at least one line or give a verdict")
	}
	if b.Verdict != nil {
		rng, ok := gradeScores[*b.Verdict]
		if !ok {
			return errBadRequest("verdict %q cannot be given by a reviewer", *b.Verdict)
		}
		if b.Score == nil {
			b.Score = &rng[0]
		}
		if *b.Score < rng[0] || *b.Score > rng[1] {
			return errBadRequest("a %s verdict scores %d-%d", *b.Verdict, rng[0], rng[1])
		}
	}
	ctx := r.Context()
	tx, err := s.db.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx)
	var kind, status string
	err = tx.QueryRow(ctx, `SELECT kind::text, status::text FROM submissions WHERE id = $1 FOR UPDATE`,
		id).Scan(&kind, &status)
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("no such submission")
	}
	if err != nil {
		return err
	}
	if kind != "proof" {
		return errBadRequest("only proofs are reviewed")
	}
	if status != "review" && status != "judged" {
		return errConflict("the proof is being judged; try again in a moment")
	}
	// Accepted lines accumulate across decisions.
	_, err = tx.Exec(ctx, `
		INSERT INTO proof_reviews (submission_id, reviewer_id, accepted_lines, verdict, score, note)
		SELECT $1, $2,
		       ARRAY(SELECT DISTINCT x FROM unnest(
		         COALESCE((SELECT accepted_lines FROM proof_reviews
		                    WHERE submission_id = $1 ORDER BY id DESC LIMIT 1), '{}')
		         || $3::integer[]) x WHERE x > 0 ORDER BY x),
		       $4::verdict_code, $5, $6`,
		id, u.ID, b.AcceptLines, b.Verdict, b.Score, b.Note)
	if err != nil {
		return pgError(err)
	}
	if _, err := tx.Exec(ctx, `UPDATE submissions SET status = 'queued' WHERE id = $1`, id); err != nil {
		return err
	}
	if err := tx.Commit(ctx); err != nil {
		return err
	}
	s.enqueue(ctx, id)
	writeJSON(w, http.StatusAccepted, map[string]any{"submission": map[string]any{"id": id, "status": "queued"}})
	return nil
}

// ---------------------------------------------------------------- users

type adminUserRow struct {
	Handle      string    `json:"handle"`
	Email       string    `json:"email"`
	Role        string    `json:"role"`
	Rating      int       `json:"rating"`
	Banned      bool      `json:"banned"`
	Submissions int       `json:"submissions"`
	CreatedAt   time.Time `json:"created_at"`
}

func (s *Server) adminListUsers(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireAdmin(r); err != nil {
		return err
	}
	limit, offset := pageParams(r)
	q := strings.TrimSpace(r.URL.Query().Get("q"))
	// Without a search the order matches users_admin_order_idx; a search
	// uses the trigram indexes on handle and email.
	where, args := "", []any{limit, offset}
	if q != "" {
		where = `WHERE u.handle::text ILIKE $3 OR u.email::text ILIKE $3`
		args = append(args, "%"+likeEscaper.Replace(q)+"%")
	}
	rows, err := s.db.Query(r.Context(), `
		SELECT u.handle, u.email, u.role::text, u.rating, u.banned_at IS NOT NULL,
		       (SELECT count(*) FROM submissions s WHERE s.user_id = u.id), u.created_at
		  FROM users u `+where+`
		 ORDER BY (u.role <> 'member') DESC, u.created_at DESC
		 LIMIT $1 OFFSET $2`, args...)
	if err != nil {
		return err
	}
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (adminUserRow, error) {
		var x adminUserRow
		err := row.Scan(&x.Handle, &x.Email, &x.Role, &x.Rating, &x.Banned, &x.Submissions,
			&x.CreatedAt)
		return x, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"users": list})
	return nil
}

// adminUpdateUser changes a user's role or bans them. Admins cannot change
// their own account here, so the last admin cannot lock everyone out.
func (s *Server) adminUpdateUser(w http.ResponseWriter, r *http.Request) error {
	me, err := requireAdmin(r)
	if err != nil {
		return err
	}
	var b struct {
		Role   *string `json:"role"`
		Banned *bool   `json:"banned"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	handle := r.PathValue("handle")
	if strings.EqualFold(handle, me.Handle) {
		return errBadRequest("you cannot change your own role or ban yourself")
	}
	if b.Role != nil && *b.Role != "member" && *b.Role != "setter" && *b.Role != "admin" {
		return errBadRequest("role must be member, setter or admin")
	}
	tag, err := s.db.Exec(r.Context(), `
		UPDATE users
		   SET role = COALESCE($2::user_role, role),
		       banned_at = CASE WHEN $3::boolean IS NULL THEN banned_at
		                        WHEN $3 THEN COALESCE(banned_at, now())
		                        ELSE NULL END
		 WHERE handle = $1`, handle, b.Role, b.Banned)
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errNotFound("no such user")
	}
	writeJSON(w, http.StatusOK, map[string]any{"user": map[string]any{"handle": handle}})
	return nil
}

// Values of the enums the admin submission filters compare against.
var enumValues = map[string]map[string]bool{
	"status": {"queued": true, "judging": true, "judged": true, "review": true},
	"verdict": {
		"halmos": true, "partial": true, "wrong_answer": true, "parse_error": true,
		"time_limit": true, "plagiarism": true, "judge_error": true,
		"unproven_goal": true, "domain_error": true,
	},
	"kind": {"answer": true, "checkpoint": true, "proof": true},
}

// likeEscaper makes a search term literal inside an ILIKE pattern.
var likeEscaper = strings.NewReplacer(`\`, `\`, `%`, `\%`, `_`, `\_`)
