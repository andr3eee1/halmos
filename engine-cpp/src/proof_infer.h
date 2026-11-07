// Proof setup read from the statement, for proof problems whose setter
// configured none. See docs/proof-engine.md, section 5.
//
// "Let $a, b, c$ be positive reals with $abc = 1$. Prove that
// $a + b + c >= 3$." gives hypotheses a > 0, b > 0, c > 0, abc = 1 and the
// goal a + b + c >= 3. The reading is deliberately narrow: a statement is
// read only when it asks to prove exactly one closed claim, every sentence
// parses, and it names nothing the engine has no model of (functions,
// primes, geometry, existence, "find all"). Anything else stays with a
// human reviewer, as before.
#pragma once
#include <string>

#include "proof_check.h"

namespace hm {

// False, with the reason in why, when the statement cannot be read safely.
bool proof_spec_infer(const std::string& statement, ProofSpec& s,
                      std::string& why);

// The spec as JSON, in the shape proof_spec_from_json reads.
std::string proof_spec_json(const ProofSpec& s);

}  // namespace hm
