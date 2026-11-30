package api

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"strings"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/redis/go-redis/v9"
)

// "Try the judge" for setters (POST /api/v1/admin/try-proof): a sample
// proof is checked as a submission to the problem would be, from what is in
// the editor (spec, statement, scoring), with the saved problem's
// checkpoints as milestones. Nothing is stored; halmosd answers on a reply
// key (engine-cpp/src/main.cpp, trial_job).

type tryProofBody struct {
	Slug         string          `json:"slug"` // optional: the saved problem
	ProofSpec    json.RawMessage `json:"proof_spec"`
	Statement    string          `json:"statement_typst"`
	ProofScoring *string         `json:"proof_scoring"`
	ProofMaxStep *int            `json:"proof_max_step"`
	Proof        string          `json:"proof"`
}

type trialMilestone struct {
	Ordinal  int    `json:"ordinal"`
	Relation string `json:"relation"`
	Points   int    `json:"points"`
}

// How long the API waits for the judge (the model reader may take a few
// seconds a line), and how many trials a setter may run a minute.
const (
	trialWait      = 45 * time.Second
	trialPerMinute = 20
)

func (s *Server) adminTryProof(w http.ResponseWriter, r *http.Request) error {
	u, err := requireStaff(r)
	if err != nil {
		return err
	}
	var b tryProofBody
	if err := decode(r, &b); err != nil {
		return err
	}
	if strings.TrimSpace(b.Proof) == "" {
		return errBadRequest("write a proof to try")
	}
	if len(b.Proof) > 65536 {
		return errBadRequest("the proof is longer than 65536 bytes")
	}
	// The spec, scoring and step limit are checked as they are on saving.
	pb := problemBody{
		Slug:         "trial",
		Kind:         "proof",
		ProofSpec:    b.ProofSpec,
		ProofScoring: b.ProofScoring,
		ProofMaxStep: b.ProofMaxStep,
	}
	if err := pb.validate(); err != nil {
		return err
	}
	if !pb.specSet() && strings.TrimSpace(b.Statement) == "" {
		return errBadRequest("set a proof spec, or write a statement the judge can read the goal from")
	}
	ctx := r.Context()
	k := fmt.Sprintf("halmos:rl:try:%d:%d", u.ID, time.Now().Unix()/60)
	n, err := s.rdb.Incr(ctx, k).Result()
	if err != nil {
		return err
	}
	if n == 1 {
		s.rdb.Expire(ctx, k, 2*time.Minute)
	}
	if n > trialPerMinute {
		return errTooMany(fmt.Sprintf("at most %d trials a minute", trialPerMinute))
	}

	milestones := []trialMilestone{}
	if b.Slug != "" {
		rows, err := s.db.Query(ctx, `
			SELECT c.ordinal, c.master_expr, c.points
			  FROM problem_checkpoints c JOIN problems p ON p.id = c.problem_id
			 WHERE p.slug = $1 ORDER BY c.ordinal`, b.Slug)
		if err != nil {
			return err
		}
		milestones, err = pgx.CollectRows(rows, func(row pgx.CollectableRow) (trialMilestone, error) {
			var m trialMilestone
			err := row.Scan(&m.Ordinal, &m.Relation, &m.Points)
			return m, err
		})
		if err != nil {
			return err
		}
	}

	var raw [16]byte
	if _, err := rand.Read(raw[:]); err != nil {
		return err
	}
	id := hex.EncodeToString(raw[:])
	scoring := "milestones"
	if pb.ProofScoring != nil {
		scoring = *pb.ProofScoring
	}
	maxStep := 40
	if pb.ProofMaxStep != nil {
		maxStep = *pb.ProofMaxStep
	}
	var spec json.RawMessage = json.RawMessage("null")
	if pb.specSet() {
		spec = pb.ProofSpec
	}
	job, err := json.Marshal(map[string]any{
		"id":         id,
		"proof_spec": spec,
		"statement":  b.Statement,
		"scoring":    scoring,
		"max_step":   maxStep,
		"milestones": milestones,
		"text":       b.Proof,
	})
	if err != nil {
		return err
	}
	if err := s.rdb.LPush(ctx, s.cfg.TrialQueue, job).Err(); err != nil {
		return err
	}
	wait, cancel := context.WithTimeout(ctx, trialWait)
	defer cancel()
	res, err := s.rdb.BLPop(wait, trialWait, s.cfg.TrialQueue+":reply:"+id).Result()
	if errors.Is(err, redis.Nil) || errors.Is(err, context.DeadlineExceeded) {
		return &apiError{http.StatusGatewayTimeout, "judge_timeout",
			"the judge did not answer in time; try again in a moment"}
	}
	if err != nil {
		return err
	}
	if len(res) != 2 || !json.Valid([]byte(res[1])) {
		return errors.New("trial: malformed reply from the judge")
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(http.StatusOK)
	_, err = w.Write([]byte(res[1]))
	return err
}
