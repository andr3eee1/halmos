package api

import "testing"

func TestAsksForProof(t *testing.T) {
	cases := []struct {
		statement string
		want      bool
	}{
		{"Prove that $sqrt(2)$ is irrational.", true},
		{"Fie $a, b > 0$. Arătați  că $a + b >= 2 sqrt(a b)$.", true},
		{"SHOW THAT\n$n^3 - n$ is divisible by $6$.", true},
		{"Prove that there are infinitely many primes.", false},
		{"Compute $1 + 2 + ... + 100$.", false},
	}
	for _, c := range cases {
		if got := asksForProof(c.statement); got != c.want {
			t.Errorf("asksForProof(%q) = %v, want %v", c.statement, got, c.want)
		}
	}
}

func TestRubricRule(t *testing.T) {
	for _, c := range []struct {
		raw  string
		word string
		ok   bool
	}{
		{"", "review", true},
		{"2", "review", true},
		{"0", "fail", true},
		{"7", "fail", true},
		{"8", "fail", false},
		{"-1", "review", false},
		{`"review"`, "review", true},
		{`"fail"`, "review", false},
		{`1.5`, "fail", false},
	} {
		err := rubricRule([]byte(c.raw), "x", c.word)
		if (err == nil) != c.ok {
			t.Errorf("rubricRule(%s, %q) = %v, want ok=%v", c.raw, c.word, err, c.ok)
		}
	}
}
