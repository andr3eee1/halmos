package api

import (
	"encoding/json"
	"errors"
	"net/http"
	"regexp"
	"strconv"
	"time"

	"github.com/jackc/pgx/v5"

	"github.com/andr3eee1/halmos/backend/internal/seed"
)

func requireStaff(r *http.Request) (*user, error) {
	u, err := requireUser(r)
	if err != nil {
		return nil, err
	}
	if !u.staff() {
		return nil, errForbidden("problem setters and admins only")
	}
	return u, nil
}

func requireAdmin(r *http.Request) (*user, error) {
	u, err := requireUser(r)
	if err != nil {
		return nil, err
	}
	if !u.admin() {
		return nil, errForbidden("admins only")
	}
	return u, nil
}

// ------------------------------------------------------------- problems

type problemBody struct {
	Slug            string          `json:"slug"`
	Title           string          `json:"title"`
	StatementTypst  string          `json:"statement_typst"`
	Kind            string          `json:"kind"`
	Difficulty      *int            `json:"difficulty"`
	Tags            []string        `json:"tags"`
	ParamSchema     json.RawMessage `json:"param_schema"`
	SolverKey       *string         `json:"solver_key"`
	TemplateVersion int             `json:"template_version"`
	TimeLimitMs     int             `json:"time_limit_ms"`
	IsPublic        bool            `json:"is_public"`
	// Automatic proof checking (docs/proof-engine.md). On update, an absent
	// field keeps the stored value; "proof_spec": null removes the spec.
	ProofSpec    json.RawMessage `json:"proof_spec"`
	ProofScoring *string         `json:"proof_scoring"`
	ProofMaxStep *int            `json:"proof_max_step"`
}

// proofSpec is the shape halmosd reads from problems.proof_spec.
type proofSpec struct {
	Variables  []string `json:"variables"`
	Hypotheses []string `json:"hypotheses"`
	Goal       *string  `json:"goal"`
	Domain     string   `json:"domain,omitempty"`
	MaxTerms   *int     `json:"max_terms,omitempty"`
	// Functions and sequences (single letters), the variables the
	// hypotheses hold for all values of, and conditions on them.
	Functions   []string `json:"functions,omitempty"`
	Forall      []string `json:"forall,omitempty"`
	ForallWhere []string `json:"forall_where,omitempty"`
	// Complex numbers (points, for the complex-number method).
	Complex []string `json:"complex,omitempty"`
	// Synthetic geometry: capital letters are points of the plane.
	Geometry bool `json:"geometry,omitempty"`
	// "Find all x such that ...": the unknowns; the proof's answer is the
	// goal, so Goal stays empty.
	Find []string `json:"find,omitempty"`
	// "Find the minimum (maximum) of E": the expression; the proof's bound
	// with a point of equality is checked instead of a goal.
	Minimize string `json:"minimize,omitempty"`
	Maximize string `json:"maximize,omitempty"`
}

// specSet reports whether the body sets a proof spec (not absent, not null).
func (b *problemBody) specSet() bool {
	return len(b.ProofSpec) > 0 && string(b.ProofSpec) != "null"
}

// specArg is the proof_spec column value: NULL unless a spec is set.
func (b *problemBody) specArg() any {
	if !b.specSet() {
		return nil
	}
	return string(b.ProofSpec)
}

func (b *problemBody) validate() error {
	if !slugRe.MatchString(b.Slug) || len(b.Slug) > 64 {
		return errBadRequest("slug must be lowercase words joined by '-' (max 64)")
	}
	if b.Kind != "numeric" && b.Kind != "expression" && b.Kind != "proof" {
		return errBadRequest("kind must be numeric, expression or proof")
	}
	if len(b.ParamSchema) == 0 {
		b.ParamSchema = json.RawMessage(`{}`)
	}
	// A schema that cannot be expanded would break every instance.
	if _, err := seed.Expand(b.ParamSchema, make([]byte, 32)); err != nil {
		return errBadRequest("param_schema: %v", err)
	}
	if b.Tags == nil {
		b.Tags = []string{}
	}
	if b.TemplateVersion == 0 {
		b.TemplateVersion = 1
	}
	if b.TimeLimitMs == 0 {
		b.TimeLimitMs = 2000
	}
	if b.specSet() {
		if b.Kind != "proof" {
			return errBadRequest("proof_spec is only for proof problems")
		}
		var spec proofSpec
		if err := json.Unmarshal(b.ProofSpec, &spec); err != nil {
			return errBadRequest("proof_spec: %v", err)
		}
		if spec.Domain != "" && spec.Domain != "integer" && spec.Domain != "real" {
			return errBadRequest("proof_spec domain must be integer or real")
		}
		if spec.MaxTerms != nil && (*spec.MaxTerms < 0 || *spec.MaxTerms > 100) {
			return errBadRequest("proof_spec max_terms must be 0-100 (0 = no limit)")
		}
		for _, v := range spec.Find {
			if !varRe.MatchString(v) {
				return errBadRequest("proof_spec unknown %q is not a valid identifier", v)
			}
		}
		if len(spec.Find) > 0 && len(spec.Hypotheses) == 0 {
			return errBadRequest("proof_spec find needs hypotheses: what the unknowns satisfy")
		}
		if spec.Minimize != "" && spec.Maximize != "" {
			return errBadRequest("proof_spec asks for a minimum or a maximum, not both")
		}
		optimize := spec.Minimize != "" || spec.Maximize != ""
		if len(spec.Find) == 0 && !optimize && (spec.Goal == nil || *spec.Goal == "") {
			return errBadRequest("proof_spec needs a goal, such as \"x = 2 or x = 3\", unknowns to find, or an expression to minimize or maximize")
		}
		if spec.Goal == nil {
			empty := ""
			spec.Goal = &empty
		}
		for _, v := range spec.Variables {
			if !varRe.MatchString(v) {
				return errBadRequest("proof_spec variable %q is not a valid identifier", v)
			}
		}
		for _, v := range spec.Complex {
			if !varRe.MatchString(v) || v == "i" {
				return errBadRequest("proof_spec complex number %q is not a valid identifier (i is the imaginary unit)", v)
			}
		}
		for _, fn := range spec.Functions {
			if len(fn) != 1 || !varRe.MatchString(fn) {
				return errBadRequest("proof_spec function %q must be a single letter, such as f", fn)
			}
		}
		for _, v := range spec.Forall {
			if !varRe.MatchString(v) {
				return errBadRequest("proof_spec forall variable %q is not a valid identifier", v)
			}
		}
		if len(spec.ForallWhere) > 0 && len(spec.Forall) == 0 {
			return errBadRequest("proof_spec forall_where needs forall variables")
		}
		if spec.Variables == nil {
			spec.Variables = []string{}
		}
		if spec.Hypotheses == nil {
			spec.Hypotheses = []string{}
		}
		canonical, err := json.Marshal(spec)
		if err != nil {
			return err
		}
		b.ProofSpec = canonical
	}
	if b.ProofScoring != nil && *b.ProofScoring != "milestones" && *b.ProofScoring != "strict" {
		return errBadRequest("proof_scoring must be milestones or strict")
	}
	if b.ProofMaxStep != nil && (*b.ProofMaxStep < 0 || *b.ProofMaxStep > 1000) {
		return errBadRequest("proof_max_step must be 0-1000 (0 = no limit)")
	}
	return nil
}

func (s *Server) adminCreateProblem(w http.ResponseWriter, r *http.Request) error {
	u, err := requireStaff(r)
	if err != nil {
		return err
	}
	var b problemBody
	if err := decode(r, &b); err != nil {
		return err
	}
	if err := b.validate(); err != nil {
		return err
	}
	_, err = s.db.Exec(
		r.Context(),
		`
		INSERT INTO problems (slug, title, statement_typst, kind, difficulty, tags,
		                      param_schema, solver_key, template_version,
		                      time_limit_ms, author_id, is_public,
		                      proof_spec, proof_scoring, proof_max_step)
		VALUES ($1, $2, $3, $4::problem_kind, $5, $6, $7::jsonb, $8, $9, $10, $11, $12,
		        $13::jsonb, COALESCE($14::proof_scoring, 'milestones'), COALESCE($15, 40))`,
		b.Slug,
		b.Title,
		b.StatementTypst,
		b.Kind,
		b.Difficulty,
		b.Tags,
		string(b.ParamSchema),
		b.SolverKey,
		b.TemplateVersion,
		b.TimeLimitMs,
		u.ID,
		b.IsPublic,
		b.specArg(),
		b.ProofScoring,
		b.ProofMaxStep,
	)
	if err != nil {
		return pgError(err)
	}
	writeJSON(w, http.StatusCreated, map[string]any{"problem": map[string]any{"slug": b.Slug}})
	return nil
}

// adminUpdateProblem replaces the editable fields. Existing instances keep
// their stored parameters; bump template_version to issue new ones.
func (s *Server) adminUpdateProblem(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	var b problemBody
	if err := decode(r, &b); err != nil {
		return err
	}
	b.Slug = r.PathValue("slug")
	if err := b.validate(); err != nil {
		return err
	}
	tag, err := s.db.Exec(
		r.Context(),
		`
		UPDATE problems
		   SET title = $2, statement_typst = $3, kind = $4::problem_kind,
		       difficulty = $5, tags = $6, param_schema = $7::jsonb,
		       solver_key = $8, template_version = $9, time_limit_ms = $10,
		       is_public = $11,
		       proof_spec = CASE WHEN $12 THEN $13::jsonb ELSE proof_spec END,
		       proof_scoring = COALESCE($14::proof_scoring, proof_scoring),
		       proof_max_step = COALESCE($15, proof_max_step)
		 WHERE slug = $1`,
		b.Slug,
		b.Title,
		b.StatementTypst,
		b.Kind,
		b.Difficulty,
		b.Tags,
		string(b.ParamSchema),
		b.SolverKey,
		b.TemplateVersion,
		b.TimeLimitMs,
		b.IsPublic,
		len(b.ProofSpec) > 0,
		b.specArg(),
		b.ProofScoring,
		b.ProofMaxStep,
	)
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errNotFound("no such problem")
	}
	writeJSON(w, http.StatusOK, map[string]any{"problem": map[string]any{"slug": b.Slug}})
	return nil
}

var varRe = regexp.MustCompile(`^[A-Za-z]([0-9]+|_[A-Za-z0-9]+)?$`)

func (s *Server) adminPutCheckpoint(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	ordinal, err := strconv.Atoi(r.PathValue("ordinal"))
	if err != nil || ordinal < 1 || ordinal > 32767 {
		return errBadRequest("ordinal must be a positive integer")
	}
	var b struct {
		Label       string   `json:"label"`
		PromptTypst string   `json:"prompt_typst"`
		MasterExpr  string   `json:"master_expr"`
		Variables   []string `json:"variables"`
		Points      int      `json:"points"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	if b.Variables == nil {
		b.Variables = []string{}
	}
	// Variable names must be identifiers the halmosd lexer produces.
	for _, v := range b.Variables {
		if !varRe.MatchString(v) {
			return errBadRequest("variable %q is not a valid identifier (a, x2, a_1)", v)
		}
	}
	tag, err := s.db.Exec(r.Context(), `
		INSERT INTO problem_checkpoints (problem_id, ordinal, label, prompt_typst,
		                                 master_expr, variables, points)
		SELECT id, $2, $3, $4, $5, $6, $7 FROM problems WHERE slug = $1
		ON CONFLICT (problem_id, ordinal) DO UPDATE
		   SET label = EXCLUDED.label,
		       prompt_typst = EXCLUDED.prompt_typst,
		       master_expr = EXCLUDED.master_expr,
		       variables = EXCLUDED.variables,
		       points = EXCLUDED.points`,
		r.PathValue("slug"), ordinal, b.Label, b.PromptTypst, b.MasterExpr, b.Variables, b.Points)
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errNotFound("no such problem")
	}
	writeJSON(w, http.StatusOK, map[string]any{"checkpoint": map[string]any{"ordinal": ordinal}})
	return nil
}

// ------------------------------------------------------------- contests

type contestBody struct {
	Slug                string     `json:"slug"`
	Title               string     `json:"title"`
	DescriptionTypst    string     `json:"description_typst"`
	StartsAt            time.Time  `json:"starts_at"`
	EndsAt              time.Time  `json:"ends_at"`
	FreezeAt            *time.Time `json:"freeze_at"`
	WrongPenaltySeconds *int       `json:"wrong_penalty_seconds"`
	IsRated             bool       `json:"is_rated"`
	IsPublished         bool       `json:"is_published"`
}

func (b *contestBody) validate() error {
	if !slugRe.MatchString(b.Slug) || len(b.Slug) > 64 {
		return errBadRequest("slug must be lowercase words joined by '-' (max 64)")
	}
	if b.StartsAt.IsZero() || b.EndsAt.IsZero() {
		return errBadRequest("starts_at and ends_at are required (RFC 3339)")
	}
	if b.WrongPenaltySeconds == nil {
		p := 600
		b.WrongPenaltySeconds = &p
	}
	return nil
}

func (s *Server) adminCreateContest(w http.ResponseWriter, r *http.Request) error {
	u, err := requireStaff(r)
	if err != nil {
		return err
	}
	var b contestBody
	if err := decode(r, &b); err != nil {
		return err
	}
	if err := b.validate(); err != nil {
		return err
	}
	_, err = s.db.Exec(
		r.Context(),
		`
		INSERT INTO contests (slug, title, description_typst, starts_at, ends_at,
		                      freeze_at, wrong_penalty_seconds, is_rated,
		                      is_published, created_by)
		VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)`,
		b.Slug,
		b.Title,
		b.DescriptionTypst,
		b.StartsAt,
		b.EndsAt,
		b.FreezeAt,
		*b.WrongPenaltySeconds,
		b.IsRated,
		b.IsPublished,
		u.ID,
	)
	if err != nil {
		return pgError(err)
	}
	writeJSON(w, http.StatusCreated, map[string]any{"contest": map[string]any{"slug": b.Slug}})
	return nil
}

func (s *Server) adminUpdateContest(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	var b contestBody
	if err := decode(r, &b); err != nil {
		return err
	}
	b.Slug = r.PathValue("slug")
	if err := b.validate(); err != nil {
		return err
	}
	var id int64
	err := s.db.QueryRow(
		r.Context(),
		`
		UPDATE contests
		   SET title = $2, description_typst = $3, starts_at = $4, ends_at = $5,
		       freeze_at = $6, wrong_penalty_seconds = $7, is_rated = $8,
		       is_published = $9
		 WHERE slug = $1 AND ratings_applied_at IS NULL RETURNING id`,
		b.Slug,
		b.Title,
		b.DescriptionTypst,
		b.StartsAt,
		b.EndsAt,
		b.FreezeAt,
		*b.WrongPenaltySeconds,
		b.IsRated,
		b.IsPublished,
	).Scan(&id)
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("no such contest, or its ratings are already applied")
	}
	if err != nil {
		return pgError(err)
	}
	if err := s.board.Invalidate(r.Context(), id); err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"contest": map[string]any{"slug": b.Slug}})
	return nil
}

func (s *Server) adminPutContestProblem(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	var b struct {
		Problem string `json:"problem"`
		Points  int    `json:"points"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	if b.Points == 0 {
		b.Points = 7
	}
	var cid int64
	err := s.db.QueryRow(r.Context(), `
		INSERT INTO contest_problems (contest_id, problem_id, label, points)
		SELECT c.id, p.id, $3, $4
		  FROM contests c, problems p
		 WHERE c.slug = $1 AND p.slug = $2
		ON CONFLICT (contest_id, problem_id) DO UPDATE
		   SET label = EXCLUDED.label, points = EXCLUDED.points
		RETURNING contest_id`,
		r.PathValue("slug"), b.Problem, r.PathValue("label"), b.Points).Scan(&cid)
	if errors.Is(err, pgx.ErrNoRows) {
		return errNotFound("no such contest or problem")
	}
	if err != nil {
		return pgError(err)
	}
	if err := s.board.Invalidate(r.Context(), cid); err != nil {
		return err
	}
	writeJSON(
		w,
		http.StatusOK,
		map[string]any{
			"contest_problem": map[string]any{
				"label":   r.PathValue("label"),
				"problem": b.Problem,
				"points":  b.Points,
			},
		},
	)
	return nil
}

func (s *Server) adminFinalizeContest(w http.ResponseWriter, r *http.Request) error {
	u, err := requireAdmin(r)
	if err != nil {
		return err
	}
	c, err := s.loadContest(r.Context(), r.PathValue("slug"), u)
	if err != nil {
		return err
	}
	n, err := s.finalize(r.Context(), c.ID)
	if err != nil {
		return err
	}
	writeJSON(
		w,
		http.StatusOK,
		map[string]any{"finalized": true, "contestants": n, "ratings_queued": c.Rated && n > 0},
	)
	return nil
}

// ------------------------------------------------------- moderation

func (s *Server) adminRejudge(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireAdmin(r); err != nil {
		return err
	}
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		return errNotFound("no such submission")
	}
	tag, err := s.db.Exec(
		r.Context(),
		// Proofs can be rejudged from review too, e.g. after the problem's
		// proof spec was fixed.
		`UPDATE submissions SET status = 'queued'
		  WHERE id = $1 AND (status = 'judged' OR (kind = 'proof' AND status = 'review'))`,
		id,
	)
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errConflict("submission does not exist or is still being judged")
	}
	s.enqueue(r.Context(), id)
	writeJSON(
		w,
		http.StatusAccepted,
		map[string]any{"submission": map[string]any{"id": id, "status": "queued"}},
	)
	return nil
}

func (s *Server) adminListPlagiarism(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireAdmin(r); err != nil {
		return err
	}
	status := r.URL.Query().Get("status")
	if status == "" {
		status = "flagged"
	}
	type report struct {
		ID         int64     `json:"id"`
		Problem    string    `json:"problem"`
		SubA       int64     `json:"submission_a"`
		HandleA    string    `json:"handle_a"`
		SubB       int64     `json:"submission_b"`
		HandleB    string    `json:"handle_b"`
		Distance   int       `json:"tree_edit_distance"`
		Similarity float32   `json:"similarity"`
		Status     string    `json:"status"`
		CreatedAt  time.Time `json:"created_at"`
	}
	limit, offset := pageParams(r)
	rows, err := s.db.Query(r.Context(), `
		SELECT pr.id, p.slug, pr.submission_a, ua.handle, pr.submission_b, ub.handle,
		       pr.tree_edit_distance, pr.similarity, pr.status::text, pr.created_at
		  FROM plagiarism_reports pr
		  JOIN problems p ON p.id = pr.problem_id
		  JOIN submissions sa ON sa.id = pr.submission_a
		  JOIN users ua ON ua.id = sa.user_id
		  JOIN submissions sb ON sb.id = pr.submission_b
		  JOIN users ub ON ub.id = sb.user_id
		 WHERE pr.status::text = $1
		 ORDER BY pr.similarity DESC, pr.id LIMIT $2 OFFSET $3`, status, limit, offset)
	if err != nil {
		return err
	}
	list, err := pgx.CollectRows(rows, func(row pgx.CollectableRow) (report, error) {
		var x report
		err := row.Scan(
			&x.ID,
			&x.Problem,
			&x.SubA,
			&x.HandleA,
			&x.SubB,
			&x.HandleB,
			&x.Distance,
			&x.Similarity,
			&x.Status,
			&x.CreatedAt,
		)
		return x, err
	})
	if err != nil {
		return err
	}
	writeJSON(w, http.StatusOK, map[string]any{"reports": list})
	return nil
}

func (s *Server) adminReviewPlagiarism(w http.ResponseWriter, r *http.Request) error {
	u, err := requireAdmin(r)
	if err != nil {
		return err
	}
	var b struct {
		Status string `json:"status"`
	}
	if err := decode(r, &b); err != nil {
		return err
	}
	if b.Status != "confirmed" && b.Status != "dismissed" {
		return errBadRequest("status must be confirmed or dismissed")
	}
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		return errNotFound("no such report")
	}
	tag, err := s.db.Exec(r.Context(), `
		UPDATE plagiarism_reports
		   SET status = $2::plagiarism_status, reviewed_by = $3, reviewed_at = now()
		 WHERE id = $1`, id, b.Status, u.ID)
	if err != nil {
		return pgError(err)
	}
	if tag.RowsAffected() == 0 {
		return errNotFound("no such report")
	}
	writeJSON(
		w,
		http.StatusOK,
		map[string]any{"report": map[string]any{"id": id, "status": b.Status}},
	)
	return nil
}
