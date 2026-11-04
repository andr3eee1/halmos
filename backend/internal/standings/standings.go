// Package standings scores contests.
//
// Per contest problem, a contestant earns a 0..7 score:
//   - numeric problems: 7 on the first HALMOS final answer; before that the
//     sum of solved checkpoint points, capped at 6 (7/7 needs the answer);
//   - expression problems: the sum of solved checkpoint points, capped at 7;
//   - proof problems: 0 until the proof pipeline grades them.
//
// Contest points are floor(score7 * problem_points / 7). A problem is solved
// at 7/7; each solved problem adds penalty = seconds from contest start to the
// solve + wrong_penalty_seconds per wrong attempt before it. Rows are ordered
// by points desc, penalty asc; equal (points, penalty) share a rank.
package standings

import (
	"sort"
	"time"
)

type ProblemInfo struct {
	ProblemID int64
	Label     string
	Points    int
	Kind      string // numeric | expression | proof
}

type Sub struct {
	UserID           int64
	Handle           string
	ProblemID        int64
	Kind             string // answer | checkpoint
	CheckpointID     int64
	CheckpointPoints int
	Verdict          string // "" while unjudged
	At               time.Time
}

type Cell struct {
	Score7   int    `json:"score7"`
	Points   int    `json:"points"`
	Wrong    int    `json:"wrong"`
	SolvedAt *int64 `json:"solved_at,omitempty"` // seconds after contest start
}

type Row struct {
	Rank    int             `json:"rank"`
	UserID  int64           `json:"user_id"`
	Handle  string          `json:"handle"`
	Score   int             `json:"score"`
	Penalty int64           `json:"penalty"`
	Solved  int             `json:"solved"`
	Cells   map[string]Cell `json:"cells"`
}

type cellState struct {
	solvedAt  *time.Time
	wrong     int
	cpPoints  map[int64]int
	cpSum     int
	cpSolveAt *time.Time // expression problems: when the checkpoint sum reached 7
}

// Compute scores every contestant with at least one judged submission.
// subs must be ordered by submission time.
func Compute(start time.Time, wrongPenalty int64, problems []ProblemInfo, subs []Sub) []Row {
	pinfo := make(map[int64]ProblemInfo, len(problems))
	for _, p := range problems {
		pinfo[p.ProblemID] = p
	}
	type key struct{ user, problem int64 }
	states := map[key]*cellState{}
	handles := map[int64]string{}
	var users []int64
	for _, s := range subs {
		p, ok := pinfo[s.ProblemID]
		if !ok || s.Verdict == "" {
			continue
		}
		if _, seen := handles[s.UserID]; !seen {
			users = append(users, s.UserID)
		}
		handles[s.UserID] = s.Handle
		k := key{s.UserID, s.ProblemID}
		st := states[k]
		if st == nil {
			st = &cellState{cpPoints: map[int64]int{}}
			states[k] = st
		}
		at := s.At
		switch {
		case p.Kind == "numeric" && s.Kind == "answer":
			if st.solvedAt != nil {
				continue
			}
			if s.Verdict == "halmos" {
				st.solvedAt = &at
			} else if s.Verdict == "wrong_answer" {
				st.wrong++
			}
		case s.Kind == "checkpoint":
			if s.Verdict == "halmos" {
				if _, done := st.cpPoints[s.CheckpointID]; !done {
					st.cpPoints[s.CheckpointID] = s.CheckpointPoints
					st.cpSum += s.CheckpointPoints
					if p.Kind == "expression" && st.cpSum >= 7 && st.cpSolveAt == nil {
						st.cpSolveAt = &at
					}
				}
			} else if s.Verdict == "wrong_answer" && p.Kind == "expression" && st.cpSolveAt == nil {
				st.wrong++
			}
		}
	}
	rows := make([]Row, 0, len(users))
	for _, u := range users {
		r := Row{UserID: u, Handle: handles[u], Cells: map[string]Cell{}}
		for _, p := range problems {
			st := states[key{u, p.ProblemID}]
			if st == nil {
				continue
			}
			c := Cell{Wrong: st.wrong}
			var solved *time.Time
			switch p.Kind {
			case "numeric":
				if st.solvedAt != nil {
					c.Score7, solved = 7, st.solvedAt
				} else {
					c.Score7 = min(st.cpSum, 6)
				}
			case "expression":
				c.Score7, solved = min(st.cpSum, 7), st.cpSolveAt
			}
			c.Points = c.Score7 * p.Points / 7
			if solved != nil {
				secs := int64(solved.Sub(start) / time.Second)
				if secs < 0 {
					secs = 0
				}
				c.SolvedAt = &secs
				r.Solved++
				r.Penalty += secs + int64(c.Wrong)*wrongPenalty
			}
			r.Score += c.Points
			r.Cells[p.Label] = c
		}
		rows = append(rows, r)
	}
	Rank(rows)
	return rows
}

// Rank sorts rows and assigns competition ranks (1, 2, 2, 4).
func Rank(rows []Row) {
	sort.Slice(rows, func(i, j int) bool {
		a, b := rows[i], rows[j]
		if a.Score != b.Score {
			return a.Score > b.Score
		}
		if a.Penalty != b.Penalty {
			return a.Penalty < b.Penalty
		}
		return a.UserID < b.UserID
	})
	for i := range rows {
		if i > 0 && rows[i].Score == rows[i-1].Score && rows[i].Penalty == rows[i-1].Penalty {
			rows[i].Rank = rows[i-1].Rank
		} else {
			rows[i].Rank = i + 1
		}
	}
}
