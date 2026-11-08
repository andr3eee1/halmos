package api

import "strings"

// proofAsks are the phrases with which a statement asks for a proof. The
// judge reads the claim after them when a problem has no proof spec
// (engine-cpp/src/proof_infer.cpp, which decides what it can check).
var proofAsks = []string{
	"prove that", "show that", "demonstrate that", "verify that",
	"establish that", "prove the inequality", "prove the identity",
	"arata ca", "aratati ca", "aratam ca", "arate ca", "demonstrati ca",
	"demonstreaza ca", "demonstram ca", "demonstreze ca",
	"demonstrati inegalitatea", "demonstrati egalitatea",
	"aratati inegalitatea",
	// "Find all x such that ...": the answer is checked both ways.
	"find all real", "find all integer", "find all positive",
	"find all natural", "solve the equation", "solve in",
	"determine all real", "determine all integer",
	"rezolvati ecuatia", "rezolvati in", "determinati toate numerele",
	"aflati toate numerele", "gasiti toate numerele",
	// "Find the minimum of E": the bound and its point of equality.
	"find the minimum", "find the maximum", "determine the minimum",
	"determine the maximum", "find the least value", "find the greatest value",
	"valoarea minima", "valoarea maxima", "aflati minimul", "aflati maximul",
	"determinati minimul", "determinati maximul",
}

var foldDiacritics = strings.NewReplacer(
	"ă", "a", "Ă", "a", "â", "a", "Â", "a", "î", "i", "Î", "i",
	"ș", "s", "Ș", "s", "ş", "s", "Ş", "s", "ț", "t", "Ț", "t", "ţ", "t", "Ţ", "t",
)

// asksForProof reports whether a statement asks to prove a typed claim, so
// typed proofs of it are checked automatically. It is a hint for the
// problem page: the judge may still find the claim unreadable and hand the
// proof to a reviewer.
func asksForProof(statement string) bool {
	if !strings.Contains(statement, "$") {
		return false
	}
	s := strings.ToLower(foldDiacritics.Replace(statement))
	s = strings.Join(strings.Fields(s), " ")
	for _, p := range proofAsks {
		if strings.Contains(s, p) {
			return true
		}
	}
	return false
}
