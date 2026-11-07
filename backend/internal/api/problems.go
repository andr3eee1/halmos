package api

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"

	"github.com/jackc/pgx/v5"

	"github.com/andr3eee1/halmos/backend/internal/seed"
)

type problemRow struct {
	ID              int64
	Slug            string
	Title           string
	Statement       string
	Kind            string
	Difficulty      *int
	Tags            []string
	ParamSchema     []byte
	SolverKey       *string
	TemplateVersion int
	TimeLimitMs     int
	IsPublic        bool
	// ProofSpec: automatic proof checking (NULL = graded by a person).
	ProofSpec    []byte
	ProofScoring string
	ProofMaxStep int
	// InStartedContest: part of a published contest that has begun (visible to all).
	InStartedContest bool
	// InEndedContest: part of a published contest that is over (open for practice).
	InEndedContest bool
}

func (p *problemRow) visibleTo(u *user) bool {
	return p.IsPublic || p.InStartedContest || u.staff()
}

// practiceOpen reports whether submissions outside any contest are allowed.
func (p *problemRow) practiceOpen(u *user) bool {
	return p.IsPublic || p.InEndedContest || u.staff()
}

func (s *Server) loadProblem(ctx context.Context, slug string) (*problemRow, error) {
	p := &problemRow{}
	err := s.db.QueryRow(ctx, `
		SELECT p.id, p.slug, p.title, p.statement_typst, p.kind::text, p.difficulty,
		       p.tags, p.param_schema,
		       p.solver_key, p.template_version, p.time_limit_ms, p.is_public,
		       p.proof_spec, p.proof_scoring::text, p.proof_max_step,
		       EXISTS (SELECT 1 FROM contest_problems cp JOIN contests c ON c.id = cp.contest_id
		                WHERE cp.problem_id = p.id AND c.is_published AND c.starts_at <= now()),
		       EXISTS (SELECT 1 FROM contest_problems cp JOIN contests c ON c.id = cp.contest_id
		                WHERE cp.problem_id = p.id AND c.is_published AND c.ends_at <= now())
		  FROM problems p WHERE p.slug = $1`, slug).
		Scan(&p.ID, &p.Slug, &p.Title, &p.Statement, &p.Kind, &p.Difficulty, &p.Tags, &p.ParamSchema,
			&p.SolverKey, &p.TemplateVersion, &p.TimeLimitMs, &p.IsPublic,
			&p.ProofSpec, &p.ProofScoring, &p.ProofMaxStep,
			&p.InStartedContest, &p.InEndedContest)
	if errors.Is(err, pgx.ErrNoRows) {
		return nil, errNotFound("no such problem")
	}
	return p, err
}

// instance returns the user's seeded instance of p, creating it on first use.
func (s *Server) instance(
	ctx context.Context,
	p *problemRow,
	userID int64,
) (int64, json.RawMessage, error) {
	sd := seed.Derive(s.cfg.SeedKey, userID, p.ID, p.TemplateVersion)
	params, err := seed.Expand(p.ParamSchema, sd)
	if err != nil {
		s.log.Error("param_schema expansion failed", "problem", p.Slug, "err", err)
		return 0, nil, &apiError{
			http.StatusInternalServerError,
			"problem_misconfigured",
			"problem parameters are misconfigured",
		}
	}
	if _, err := s.db.Exec(ctx, `
		INSERT INTO problem_instances (problem_id, user_id, template_version, seed, params)
		VALUES ($1, $2, $3, $4, $5::jsonb)
		ON CONFLICT (problem_id, user_id, template_version) DO NOTHING`,
		p.ID, userID, p.TemplateVersion, sd, params); err != nil {
		return 0, nil, err
	}
	var id int64
	var stored string
	err = s.db.QueryRow(ctx, `
		SELECT id, params::text FROM problem_instances
		 WHERE problem_id = $1 AND user_id = $2 AND template_version = $3`,
		p.ID, userID, p.TemplateVersion).Scan(&id, &stored)
	return id, json.RawMessage(stored), err
}

func (s *Server) listProblems(w http.ResponseWriter, r *http.Request) error {
	type item struct {
		Slug       string   `json:"slug"`
		Title      string   `json:"title"`
		Kind       string   `json:"kind"`
		Difficulty *int     `json:"difficulty"`
		Tags       []string `json:"tags"`
		Solvers    int      `json:"solvers"`
	}
	limit, offset := pageParams(r)
	tag := r.URL.Query().Get("tag")
	rows, err := s.db.Query(r.Context(), `
		SELECT p.slug, p.title, p.kind::text, p.difficulty, p.tags,
		       (SELECT count(DISTINCT user_id) FROM submissions s
		         WHERE s.problem_id = p.id AND s.verdict = 'halmos' AND s.kind = 'answer')
		  FROM problems p
		 WHERE p.is_public AND ($1 = '' OR $1 = ANY (p.tags))
		 ORDER BY p.difficulty NULLS LAST, p.id
		 LIMIT $2 OFFSET $3`, tag, limit, offset)
	if err != nil {
		return err
	}
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (item, error) {
		var it item
		err := row.Scan(&it.Slug, &it.Title, &it.Kind, &it.Difficulty, &it.Tags, &it.Solvers)
		return it, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"problems": list})
	return nil
}

type checkpointOut struct {
	Ordinal    int      `json:"ordinal"`
	Label      string   `json:"label"`
	Prompt     string   `json:"prompt_typst"`
	Points     int      `json:"points"`
	Variables  []string `json:"variables"`
	MasterExpr *string  `json:"master_expr,omitempty"`
}

func (s *Server) checkpoints(
	ctx context.Context,
	problemID int64,
	withMaster bool,
) ([]checkpointOut, error) {
	rows, err := s.db.Query(ctx, `
		SELECT ordinal, label, prompt_typst, points, variables, master_expr
		  FROM problem_checkpoints WHERE problem_id = $1 ORDER BY ordinal`, problemID)
	if err != nil {
		return nil, err
	}
	return pgx.CollectRows(rows, func(row pgx.CollectableRow) (checkpointOut, error) {
		var c checkpointOut
		var master string
		err := row.Scan(&c.Ordinal, &c.Label, &c.Prompt, &c.Points, &c.Variables, &master)
		if withMaster {
			c.MasterExpr = &master
		}
		return c, err
	})
}

func (s *Server) getProblem(w http.ResponseWriter, r *http.Request) error {
	u := currentUser(r)
	p, err := s.loadProblem(r.Context(), r.PathValue("slug"))
	if err != nil {
		return err
	}
	if !p.visibleTo(u) {
		return errNotFound("no such problem")
	}
	cps, err := s.checkpoints(r.Context(), p.ID, u.staff())
	if err != nil {
		return err
	}
	// On proof problems the checkpoints are hidden milestones.
	if p.Kind == "proof" && !u.staff() {
		cps = []checkpointOut{}
	}
	out := map[string]any{
		"slug":             p.Slug,
		"title":            p.Title,
		"statement_typst":  p.Statement,
		"kind":             p.Kind,
		"difficulty":       p.Difficulty,
		"tags":             p.Tags,
		"template_version": p.TemplateVersion,
		"accepts_answer":   p.SolverKey != nil,
		"checkpoints":      cps,
		"practice_open":    p.practiceOpen(u),
	}
	if p.Kind == "proof" {
		out["auto_checked"] = p.ProofSpec != nil || asksForProof(p.Statement)
	}
	if u.staff() {
		out["param_schema"] = json.RawMessage(p.ParamSchema)
		out["solver_key"] = p.SolverKey
		out["is_public"] = p.IsPublic
		out["time_limit_ms"] = p.TimeLimitMs
		if p.ProofSpec != nil {
			out["proof_spec"] = json.RawMessage(p.ProofSpec)
		}
		out["proof_scoring"] = p.ProofScoring
		out["proof_max_step"] = p.ProofMaxStep
	}
	if u != nil {
		id, params, err := s.instance(r.Context(), p, u.ID)
		if err != nil {
			return err
		}
		out["instance"] = map[string]any{"id": id, "params": params}
	}
	writeJSON(w, http.StatusOK, map[string]any{"problem": out})
	return nil
}
