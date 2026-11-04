package standings

import (
	"testing"
	"time"
)

var t0 = time.Date(2026, 11, 1, 12, 0, 0, 0, time.UTC)

func at(min int) time.Time {
	return t0.Add(time.Duration(min) * time.Minute)
}

var probs = []ProblemInfo{
	{ProblemID: 1, Label: "A", Points: 100, Kind: "numeric"},
	{ProblemID: 2, Label: "B", Points: 70, Kind: "expression"},
	{ProblemID: 3, Label: "C", Points: 50, Kind: "proof"},
}

func TestNumericSolveWithPenalty(t *testing.T) {
	rows := Compute(t0, 600, probs, []Sub{
		{UserID: 1, Handle: "a", ProblemID: 1, Kind: "answer", Verdict: "wrong_answer", At: at(5)},
		{UserID: 1, Handle: "a", ProblemID: 1, Kind: "answer", Verdict: "parse_error", At: at(6)},
		{UserID: 1, Handle: "a", ProblemID: 1, Kind: "answer", Verdict: "halmos", At: at(10)},
		{
			UserID:    1,
			Handle:    "a",
			ProblemID: 1,
			Kind:      "answer",
			Verdict:   "wrong_answer",
			At:        at(11),
		}, // after solve: ignored
	})
	if len(rows) != 1 {
		t.Fatalf("rows = %d", len(rows))
	}
	r := rows[0]
	c := r.Cells["A"]
	if r.Score != 100 || r.Solved != 1 || c.Score7 != 7 || c.Wrong != 1 || *c.SolvedAt != 600 {
		t.Fatalf("row = %+v cell = %+v", r, c)
	}
	if r.Penalty != 600+600 {
		t.Fatalf("penalty = %d", r.Penalty)
	}
}

func TestCheckpointPartialCredit(t *testing.T) {
	rows := Compute(t0, 600, probs, []Sub{
		// Numeric problem: checkpoints alone cap at 6/7.
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        1,
			Kind:             "checkpoint",
			CheckpointID:     10,
			CheckpointPoints: 3,
			Verdict:          "halmos",
			At:               at(1),
		},
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        1,
			Kind:             "checkpoint",
			CheckpointID:     10,
			CheckpointPoints: 3,
			Verdict:          "halmos",
			At:               at(2),
		}, // duplicate
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        1,
			Kind:             "checkpoint",
			CheckpointID:     11,
			CheckpointPoints: 5,
			Verdict:          "halmos",
			At:               at(3),
		},
		// Expression problem: 4 + 3 = 7 solves it at minute 20 after one wrong attempt.
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        2,
			Kind:             "checkpoint",
			CheckpointID:     20,
			CheckpointPoints: 4,
			Verdict:          "halmos",
			At:               at(4),
		},
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        2,
			Kind:             "checkpoint",
			CheckpointID:     21,
			CheckpointPoints: 3,
			Verdict:          "wrong_answer",
			At:               at(15),
		},
		{
			UserID:           2,
			Handle:           "b",
			ProblemID:        2,
			Kind:             "checkpoint",
			CheckpointID:     21,
			CheckpointPoints: 3,
			Verdict:          "halmos",
			At:               at(20),
		},
		// Proof problems score 0 for now; unknown problems are ignored.
		{UserID: 2, Handle: "b", ProblemID: 3, Kind: "answer", Verdict: "judge_error", At: at(21)},
		{UserID: 2, Handle: "b", ProblemID: 99, Kind: "answer", Verdict: "halmos", At: at(22)},
	})
	r := rows[0]
	if a := r.Cells["A"]; a.Score7 != 6 || a.Points != 85 || a.SolvedAt != nil {
		t.Fatalf("A = %+v", a)
	}
	if b := r.Cells["B"]; b.Score7 != 7 || b.Points != 70 || b.Wrong != 1 || *b.SolvedAt != 1200 {
		t.Fatalf("B = %+v", b)
	}
	if c := r.Cells["C"]; c.Points != 0 {
		t.Fatalf("C = %+v", c)
	}
	if r.Score != 155 || r.Solved != 1 || r.Penalty != 1200+600 {
		t.Fatalf("row = %+v", r)
	}
}

func TestRankingAndTies(t *testing.T) {
	subs := []Sub{
		{UserID: 3, Handle: "c", ProblemID: 1, Kind: "answer", Verdict: "halmos", At: at(30)},
		{UserID: 4, Handle: "d", ProblemID: 1, Kind: "answer", Verdict: "halmos", At: at(10)},
		{UserID: 5, Handle: "e", ProblemID: 1, Kind: "answer", Verdict: "halmos", At: at(10)},
		{UserID: 6, Handle: "f", ProblemID: 1, Kind: "answer", Verdict: "wrong_answer", At: at(1)},
		{
			UserID:    7,
			Handle:    "g",
			ProblemID: 1,
			Kind:      "answer",
			Verdict:   "",
			At:        at(1),
		}, // pending: no row yet
	}
	rows := Compute(t0, 600, probs, subs)
	if len(rows) != 4 {
		t.Fatalf("rows = %d", len(rows))
	}
	want := []struct {
		user int64
		rank int
	}{{4, 1}, {5, 1}, {3, 3}, {6, 4}}
	for i, w := range want {
		if rows[i].UserID != w.user || rows[i].Rank != w.rank {
			t.Fatalf(
				"rows[%d] = user %d rank %d; want user %d rank %d",
				i,
				rows[i].UserID,
				rows[i].Rank,
				w.user,
				w.rank,
			)
		}
	}
	if rows[3].Score != 0 || rows[3].Cells["A"].Wrong != 1 {
		t.Fatalf("unsolved row = %+v", rows[3])
	}
}
