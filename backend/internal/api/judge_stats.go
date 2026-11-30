package api

import (
	"context"
	"net/http"
	"strconv"
	"time"

	"github.com/jackc/pgx/v5"
)

// Judge statistics for staff (GET /api/v1/admin/judge-stats?days=30): how
// the proof judge does on real submissions. Proofs are counted by when they
// were sent; days=0 counts every proof.

// The proofs of the window, whether a person has decided any of them, and
// each one's current report: the open review's report for a proof in
// review, the latest verdict's details otherwise. $1 is the window in days.
const judgeStatsBase = `
WITH p AS (
  SELECT s.id, s.problem_id, s.status, s.verdict, s.created_at, s.judged_at,
         s.latest_attempt
    FROM submissions s
   WHERE s.kind = 'proof'
     AND ($1::int = 0 OR s.created_at > now() - make_interval(days => $1::int))
), rev AS (
  SELECT DISTINCT r.submission_id AS id
    FROM proof_reviews r JOIN p ON p.id = r.submission_id
), rep AS (
  SELECT p.id, p.status,
         CASE WHEN p.status = 'review' THEN
           (SELECT r.report FROM proof_reports r
             WHERE r.submission_id = p.id ORDER BY r.id DESC LIMIT 1)
         ELSE
           (SELECT v.details FROM verdicts v
             WHERE v.submission_id = p.id AND v.attempt = p.latest_attempt)
         END AS report
    FROM p
), sent AS (
  SELECT DISTINCT ON (r.submission_id) r.submission_id AS id, r.report
    FROM proof_reports r JOIN p ON p.id = r.submission_id
   ORDER BY r.submission_id, r.id DESC
)
`

type statCount struct {
	Key   string `json:"key"`
	Count int    `json:"count"`
}

type statDay struct {
	Day      string `json:"day"` // YYYY-MM-DD
	Auto     int    `json:"auto"`
	Reviewed int    `json:"reviewed"`
	Waiting  int    `json:"waiting"`
	Pending  int    `json:"pending"`
}

type statProblem struct {
	Slug     string `json:"slug"`
	Title    string `json:"title"`
	Proofs   int    `json:"proofs"`
	Auto     int    `json:"auto"`
	Reviewed int    `json:"reviewed"`
	Waiting  int    `json:"waiting"`
}

type judgeStats struct {
	Days   int `json:"days"`
	Totals struct {
		Submitted int `json:"submitted"`
		Auto      int `json:"auto"`     // judged with no person involved
		Reviewed  int `json:"reviewed"` // judged after a reviewer's decision
		Waiting   int `json:"waiting"`  // in review now
		Pending   int `json:"pending"`  // queued or being judged
	} `json:"totals"`
	Timing struct {
		MedianCPUMs *float64 `json:"median_cpu_ms"`
		P95CPUMs    *float64 `json:"p95_cpu_ms"`
		MedianWaitS *float64 `json:"median_wait_s"` // sent to verdict, decided alone
	} `json:"timing"`
	Reader struct {
		Tried  int `json:"tried"`  // proofs the model was asked about
		Helped int `json:"helped"` // proofs with a line it read
		Lines  int `json:"lines"`  // lines it read
	} `json:"reader"`
	Reviews struct {
		Accepted      int      `json:"accepted"` // decisions accepting lines
		Graded        int      `json:"graded"`   // decisions giving a grade
		MedianWaitH   *float64 `json:"median_wait_h"`
		EverSentCount int      `json:"ever_sent"` // proofs sent to review at least once
	} `json:"reviews"`
	Daily        []statDay     `json:"daily"`
	Verdicts     []statCount   `json:"verdicts"`
	ReviewRules  []statCount   `json:"review_rules"`
	StepStatus   []statCount   `json:"step_status"`
	Tactics      []statCount   `json:"tactics"`
	Deductions   []statCount   `json:"deductions"` // points off, by rule
	TopProblems  []statProblem `json:"top_problems"`
	GeneratedAt  time.Time     `json:"generated_at"`
	EngineSample *string       `json:"engine_version"`
}

func (s *Server) adminJudgeStats(w http.ResponseWriter, r *http.Request) error {
	if _, err := requireStaff(r); err != nil {
		return err
	}
	days := 30
	if v, err := strconv.Atoi(r.URL.Query().Get("days")); err == nil && v >= 0 {
		days = min(v, 3650)
	}
	ctx := r.Context()
	var st judgeStats
	st.Days = days
	st.GeneratedAt = time.Now().UTC()

	t := &st.Totals
	if err := s.db.QueryRow(ctx, judgeStatsBase+`
		SELECT count(*),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NULL),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NOT NULL),
		       count(*) FILTER (WHERE p.status = 'review'),
		       count(*) FILTER (WHERE p.status IN ('queued', 'judging'))
		  FROM p LEFT JOIN rev ON rev.id = p.id`, days).
		Scan(&t.Submitted, &t.Auto, &t.Reviewed, &t.Waiting, &t.Pending); err != nil {
		return err
	}

	tm := &st.Timing
	if err := s.db.QueryRow(ctx, judgeStatsBase+`
		SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY v.cpu_time_us) / 1000.0,
		       percentile_cont(0.95) WITHIN GROUP (ORDER BY v.cpu_time_us) / 1000.0,
		       (SELECT percentile_cont(0.5) WITHIN GROUP (
		                 ORDER BY extract(epoch FROM p2.judged_at - p2.created_at))
		          FROM p p2 LEFT JOIN rev r2 ON r2.id = p2.id
		         WHERE p2.status = 'judged' AND r2.id IS NULL)
		  FROM p JOIN verdicts v
		    ON v.submission_id = p.id AND v.attempt = p.latest_attempt
		 WHERE v.cpu_time_us IS NOT NULL`, days).
		Scan(&tm.MedianCPUMs, &tm.P95CPUMs, &tm.MedianWaitS); err != nil {
		return err
	}

	rd := &st.Reader
	if err := s.db.QueryRow(ctx, judgeStatsBase+`
		SELECT count(*) FILTER (WHERE coalesce((report->'reader'->>'tried')::int, 0) > 0),
		       count(*) FILTER (WHERE coalesce((report->'reader'->>'read')::int, 0) > 0),
		       coalesce(sum(coalesce((report->'reader'->>'read')::int, 0)), 0)
		  FROM rep WHERE report IS NOT NULL`, days).
		Scan(&rd.Tried, &rd.Helped, &rd.Lines); err != nil {
		return err
	}

	rv := &st.Reviews
	if err := s.db.QueryRow(ctx, judgeStatsBase+`
		SELECT count(*) FILTER (WHERE cardinality(r.accepted_lines) > 0),
		       count(*) FILTER (WHERE r.verdict IS NOT NULL),
		       (SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY h)
		          FROM (SELECT extract(epoch FROM min(r3.created_at) - p3.created_at) / 3600.0 AS h
		                  FROM proof_reviews r3 JOIN p p3 ON p3.id = r3.submission_id
		                 GROUP BY p3.id, p3.created_at) x),
		       (SELECT count(*) FROM sent)
		  FROM proof_reviews r JOIN p ON p.id = r.submission_id`, days).
		Scan(&rv.Accepted, &rv.Graded, &rv.MedianWaitH, &rv.EverSentCount); err != nil {
		return err
	}

	daily, err := collect(ctx, s, days, `
		SELECT to_char(date_trunc('day', p.created_at), 'YYYY-MM-DD'),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NULL),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NOT NULL),
		       count(*) FILTER (WHERE p.status = 'review'),
		       count(*) FILTER (WHERE p.status IN ('queued', 'judging'))
		  FROM p LEFT JOIN rev ON rev.id = p.id
		 GROUP BY 1 ORDER BY 1 DESC LIMIT 366`,
		func(row pgx.CollectableRow) (statDay, error) {
			var d statDay
			err := row.Scan(&d.Day, &d.Auto, &d.Reviewed, &d.Waiting, &d.Pending)
			return d, err
		})
	if err != nil {
		return err
	}
	for i, j := 0, len(daily)-1; i < j; i, j = i+1, j-1 {
		daily[i], daily[j] = daily[j], daily[i]
	}
	st.Daily = daily

	counts := []struct {
		dst *[]statCount
		sql string
	}{
		{&st.Verdicts, `SELECT verdict::text, count(*) FROM p
		   WHERE status = 'judged' GROUP BY 1 ORDER BY 2 DESC`},
		{&st.ReviewRules, `SELECT l->>'rule', count(*) FROM sent,
		   jsonb_array_elements(coalesce(report->'hints'->'lines', '[]'::jsonb)) l
		   WHERE l ? 'rule' GROUP BY 1 ORDER BY 2 DESC LIMIT 12`},
		{&st.StepStatus, `SELECT x->>'status', count(*) FROM rep,
		   jsonb_array_elements(coalesce(report->'steps', '[]'::jsonb)) x
		   WHERE x ? 'status' GROUP BY 1 ORDER BY 2 DESC`},
		{&st.Tactics, `SELECT x->>'tactic', count(*) FROM rep,
		   jsonb_array_elements(coalesce(report->'steps', '[]'::jsonb)) x
		   WHERE x ? 'tactic' AND x->>'status' IN ('ok', 'case', 'gap')
		   GROUP BY 1 ORDER BY 2 DESC LIMIT 14`},
		{&st.Deductions, `SELECT x->>'kind', coalesce(sum((x->>'points')::int), 0)::int
		   FROM rep, jsonb_array_elements(coalesce(report->'deductions', '[]'::jsonb)) x
		   WHERE x ? 'kind' GROUP BY 1 ORDER BY 2 DESC LIMIT 12`},
	}
	for _, c := range counts {
		rows, err := collect(ctx, s, days, c.sql, func(row pgx.CollectableRow) (statCount, error) {
			var x statCount
			err := row.Scan(&x.Key, &x.Count)
			return x, err
		})
		if err != nil {
			return err
		}
		*c.dst = rows
	}

	st.TopProblems, err = collect(ctx, s, days, `
		SELECT pr.slug, pr.title, count(*),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NULL),
		       count(*) FILTER (WHERE p.status = 'judged' AND rev.id IS NOT NULL),
		       count(*) FILTER (WHERE p.status = 'review')
		  FROM p JOIN problems pr ON pr.id = p.problem_id
		  LEFT JOIN rev ON rev.id = p.id
		 GROUP BY pr.id, pr.slug, pr.title
		 ORDER BY count(*) FILTER (WHERE p.status = 'review' OR rev.id IS NOT NULL) DESC,
		          count(*) DESC, pr.slug
		 LIMIT 10`,
		func(row pgx.CollectableRow) (statProblem, error) {
			var x statProblem
			err := row.Scan(&x.Slug, &x.Title, &x.Proofs, &x.Auto, &x.Reviewed, &x.Waiting)
			return x, err
		})
	if err != nil {
		return err
	}

	// The engine that judged the newest proof, for the page's footer.
	_ = s.db.QueryRow(ctx, judgeStatsBase+`
		SELECT v.engine_version FROM p JOIN verdicts v
		    ON v.submission_id = p.id AND v.attempt = p.latest_attempt
		 ORDER BY p.id DESC LIMIT 1`, days).Scan(&st.EngineSample)

	writeJSON(w, http.StatusOK, st)
	return nil
}

// collect runs one statistics query over the window's proofs.
func collect[T any](ctx context.Context, s *Server, days int, sql string,
	scan func(pgx.CollectableRow) (T, error)) ([]T, error) {
	rows, err := s.db.Query(ctx, judgeStatsBase+sql, days)
	if err != nil {
		return nil, err
	}
	out, err := pgx.CollectRows(rows, scan)
	if out == nil {
		out = []T{}
	}
	return out, err
}
