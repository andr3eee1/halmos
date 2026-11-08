package api

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"strconv"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
)

const (
	maxAnswerLen = 4096
	maxProofLen  = 65536
)

// enqueue hands a submission to halmosd. A failure is logged, not returned:
// the row is already committed as 'queued' and the background sweep re-pushes it.
func (s *Server) enqueue(ctx context.Context, id int64) {
	if err := s.rdb.LPush(ctx, s.cfg.JudgeQueue, strconv.FormatInt(id, 10)).Err(); err != nil {
		s.log.Error("enqueue submission", "id", id, "err", err)
	}
}

func (s *Server) rateLimit(ctx context.Context, userID int64) error {
	k := fmt.Sprintf("halmos:rl:sub:%d:%d", userID, time.Now().Unix()/60)
	n, err := s.rdb.Incr(ctx, k).Result()
	if err != nil {
		return err
	}
	if n == 1 {
		s.rdb.Expire(ctx, k, 2*time.Minute)
	}
	if n > int64(s.cfg.SubmitPerMinute) {
		return errTooMany(fmt.Sprintf("at most %d submissions per minute", s.cfg.SubmitPerMinute))
	}
	return nil
}

func (s *Server) createSubmission(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	var body struct {
		Problem    string `json:"problem"`
		Contest    string `json:"contest"`
		Checkpoint int    `json:"checkpoint"`
		Kind       string `json:"kind"`
		Payload    string `json:"payload"`
	}
	// Proofs may arrive as multipart forms carrying photos of handwritten work.
	var photos [][]byte
	if isMultipart(r) {
		form, files, err := readSubmissionForm(r)
		if err != nil {
			return err
		}
		body.Problem = form.Get("problem")
		body.Contest = form.Get("contest")
		body.Kind = form.Get("kind")
		body.Payload = form.Get("payload")
		photos = files
	} else if err := decode(r, &body); err != nil {
		return err
	}
	ctx := r.Context()
	p, err := s.loadProblem(ctx, body.Problem)
	if err != nil {
		return err
	}
	if !p.visibleTo(u) {
		return errNotFound("no such problem")
	}

	kind := body.Kind
	if body.Checkpoint > 0 {
		kind = "checkpoint"
	} else if kind == "" {
		kind = "answer"
		if p.Kind == "proof" {
			kind = "proof"
		}
	}
	switch kind {
	case "answer":
		if p.SolverKey == nil {
			return errBadRequest("this problem has no final numeric answer; submit its checkpoints")
		}
	case "proof":
		if p.Kind != "proof" {
			return errBadRequest("this problem does not take proofs")
		}
	case "checkpoint":
		if body.Checkpoint <= 0 {
			return errBadRequest("checkpoint ordinal is required")
		}
		if p.Kind == "proof" {
			return errBadRequest("proof problems take proofs; their checkpoints are milestones")
		}
	default:
		return errBadRequest("kind must be answer, checkpoint or proof")
	}
	if len(photos) > 0 && kind != "proof" {
		return errBadRequest("photos can only be attached to proof submissions")
	}
	payload := strings.TrimSpace(body.Payload)
	if payload == "" && len(photos) == 1 {
		payload = "[1 photo attached]"
	} else if payload == "" && len(photos) > 1 {
		payload = fmt.Sprintf("[%d photos attached]", len(photos))
	}
	limit := maxAnswerLen
	if kind == "proof" {
		limit = maxProofLen
	}
	if payload == "" || len(payload) > limit {
		return errBadRequest("payload must be 1-%d bytes", limit)
	}

	var contestID *int64
	if body.Contest != "" {
		c, err := s.loadContest(ctx, body.Contest, u)
		if err != nil {
			return err
		}
		now := time.Now()
		if now.Before(c.Start) || !now.Before(c.End) {
			return errConflict("contest is not running")
		}
		var registered, inContest bool
		if err := s.db.QueryRow(ctx, `
			SELECT EXISTS (SELECT 1 FROM contest_registrations WHERE contest_id = $1 AND user_id = $2),
			       EXISTS (SELECT 1 FROM contest_problems WHERE contest_id = $1 AND problem_id = $3)`,
			c.ID, u.ID, p.ID).Scan(&registered, &inContest); err != nil {
			return err
		}
		if !registered {
			return errForbidden("register for the contest first")
		}
		if !inContest {
			return errBadRequest("problem is not part of this contest")
		}
		contestID = &c.ID
	} else if !p.practiceOpen(u) {
		return errForbidden("this problem only accepts submissions inside its contest")
	}

	if err := s.rateLimit(ctx, u.ID); err != nil {
		return err
	}
	processed, err := processPhotos(photos)
	if err != nil {
		return err
	}

	// Proofs get the instance too: a proof spec may use the parameters.
	var instanceID, checkpointID *int64
	instID, _, err := s.instance(ctx, p, u.ID)
	if err != nil {
		return err
	}
	instanceID = &instID
	if kind == "checkpoint" {
		var id int64
		err := s.db.QueryRow(ctx,
			`SELECT id FROM problem_checkpoints WHERE problem_id = $1 AND ordinal = $2`,
			p.ID, body.Checkpoint).
			Scan(&id)
		if errors.Is(err, pgx.ErrNoRows) {
			return errBadRequest("problem has no checkpoint %d", body.Checkpoint)
		}
		if err != nil {
			return err
		}
		checkpointID = &id
	}

	// The submission and its photos commit together.
	tx, err := s.db.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx)
	var id int64
	var created time.Time
	err = tx.QueryRow(ctx, `
		INSERT INTO submissions (user_id, problem_id, contest_id, instance_id,
		                         checkpoint_id, kind, payload)
		VALUES ($1, $2, $3, $4, $5, $6::submission_kind, $7)
		RETURNING id, created_at`,
		u.ID, p.ID, contestID, instanceID, checkpointID, kind, payload).Scan(&id, &created)
	var pe *pgconn.PgError
	if errors.As(err, &pe) && pe.Code == "23514" && strings.Contains(pe.Message, "contest") {
		return errConflict(pe.Message)
	}
	if err != nil {
		return pgError(err)
	}
	// A typed proof goes to the judge, which checks it against the problem's
	// proof spec or the claim its statement asks for, and hands what it cannot
	// read to a person. Photos alone wait for a person.
	judge := kind != "proof" || strings.Contains(payload, "$")
	status := "queued"
	if !judge {
		status = "review"
		if _, err := tx.Exec(ctx, `UPDATE submissions SET status = 'review' WHERE id = $1`, id); err != nil {
			return err
		}
	}
	written, err := s.savePhotos(ctx, tx, id, processed)
	if err != nil {
		removeFiles(written)
		return err
	}
	if err := tx.Commit(ctx); err != nil {
		removeFiles(written)
		return err
	}
	if judge {
		s.enqueue(ctx, id)
	}
	writeJSON(w, http.StatusCreated, map[string]any{"submission": map[string]any{
		"id": id, "kind": kind, "status": status, "created_at": created,
		"photos": len(processed),
	}})
	return nil
}

type submissionOut struct {
	ID         int64           `json:"id"`
	Handle     string          `json:"handle"`
	Problem    string          `json:"problem"`
	Contest    *string         `json:"contest"`
	Checkpoint *int            `json:"checkpoint"`
	Kind       string          `json:"kind"`
	Payload    string          `json:"payload,omitempty"`
	Status     string          `json:"status"`
	Verdict    *string         `json:"verdict"`
	Score      *int            `json:"score"`
	Attempt    int             `json:"attempt"`
	CreatedAt  time.Time       `json:"created_at"`
	JudgedAt   *time.Time      `json:"judged_at"`
	Details    json.RawMessage `json:"details,omitempty"`
	Photos     []attachmentOut `json:"photos,omitempty"`
	Reviews    []reviewOut     `json:"reviews,omitempty"`
}

const submissionSelect = `
	SELECT s.id, u.handle, p.slug, c.slug, k.ordinal, s.kind::text, s.payload,
	       s.status::text, s.verdict::text,
	       s.score, s.latest_attempt, s.created_at, s.judged_at,
	       CASE WHEN s.status = 'review' THEN pr.report ELSE v.details END, s.user_id
	  FROM submissions s
	  JOIN users u ON u.id = s.user_id
	  JOIN problems p ON p.id = s.problem_id
	  LEFT JOIN contests c ON c.id = s.contest_id
	  LEFT JOIN problem_checkpoints k ON k.id = s.checkpoint_id
	  LEFT JOIN verdicts v ON v.submission_id = s.id AND v.attempt = s.latest_attempt
	  -- The engine's report for a proof in review.
	  LEFT JOIN LATERAL (SELECT report FROM proof_reports
	                      WHERE submission_id = s.id ORDER BY id DESC LIMIT 1) pr ON true`

func scanSubmission(row pgx.Row) (*submissionOut, int64, error) {
	o := &submissionOut{}
	var owner int64
	var details []byte
	err := row.Scan(
		&o.ID,
		&o.Handle,
		&o.Problem,
		&o.Contest,
		&o.Checkpoint,
		&o.Kind,
		&o.Payload,
		&o.Status,
		&o.Verdict,
		&o.Score,
		&o.Attempt,
		&o.CreatedAt,
		&o.JudgedAt,
		&details,
		&owner,
	)
	if details != nil {
		o.Details = details
	}
	return o, owner, err
}

// withoutGraph drops the parse tree from a proof report: it is a tool for
// staff, not part of the feedback.
func withoutGraph(details json.RawMessage) json.RawMessage {
	if !strings.Contains(string(details), `"graph"`) {
		return details
	}
	var m map[string]json.RawMessage
	if err := json.Unmarshal(details, &m); err != nil {
		return details
	}
	delete(m, "graph")
	out, err := json.Marshal(m)
	if err != nil {
		return details
	}
	return out
}

func (s *Server) getSubmission(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		return errNotFound("no such submission")
	}
	o, owner, err := scanSubmission(
		s.db.QueryRow(r.Context(), submissionSelect+` WHERE s.id = $1`, id),
	)
	if errors.Is(err, pgx.ErrNoRows) || (err == nil && owner != u.ID && !u.staff()) {
		return errNotFound("no such submission")
	}
	if err != nil {
		return err
	}
	if !u.staff() {
		o.Details = withoutGraph(o.Details)
	}
	if o.Photos, err = s.attachments(r.Context(), id); err != nil {
		return err
	}
	if o.Kind == "proof" {
		if o.Reviews, err = s.proofReviews(r, id); err != nil {
			return err
		}
	}
	writeJSON(w, http.StatusOK, map[string]any{"submission": o})
	return nil
}

func (s *Server) listSubmissions(w http.ResponseWriter, r *http.Request) error {
	u, err := requireUser(r)
	if err != nil {
		return err
	}
	limit, offset := pageParams(r)
	q := r.URL.Query()
	rows, err := s.db.Query(r.Context(), submissionSelect+`
		 WHERE s.user_id = $1 AND ($2 = '' OR p.slug = $2) AND ($3 = '' OR c.slug = $3)
		 ORDER BY s.id DESC LIMIT $4 OFFSET $5`, u.ID, q.Get("problem"), q.Get("contest"), limit, offset)
	if err != nil {
		return err
	}
	defer rows.Close()
	list := []*submissionOut{}
	for rows.Next() {
		o, _, err := scanSubmission(rows)
		if err != nil {
			return err
		}
		o.Payload = ""
		o.Details = nil
		list = append(list, o)
	}
	if err := rows.Err(); err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"submissions": list})
	return nil
}
