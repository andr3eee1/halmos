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
		{"Find all real numbers $x$ such that $x^2 = 4$.", true},
		{"Rezolvați ecuația $2^x = 8$.", true},
		{"Find all functions $f$ with $f(x) = x$.", false},
		{"Find the minimum of $x^2 - 2x + 3$.", true},
	}
	for _, c := range cases {
		if got := asksForProof(c.statement); got != c.want {
			t.Errorf("asksForProof(%q) = %v, want %v", c.statement, got, c.want)
		}
	}
}
