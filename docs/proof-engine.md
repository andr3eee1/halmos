# Proof engine, v1: the algebra spine

Status: step 1 (parsing) is implemented: `engine-cpp/src/proof_parse.*`,
the statement grammar in `expr.*`, and `halmosd parse-proof`. Steps 2 and 3
are not started; proofs are not judged yet.

This spec covers the first slice of automatic proof judging. A contestant
types a proof in English or Romanian with math between dollar signs.
`halmosd` splits it into steps, checks every step with deterministic algebra
(no AI, no network), and returns a verdict line by line. Steps it cannot
settle go to a human reviewer instead of costing points.

Decisions already made:

| Question | Decision |
|---|---|
| First domain | Algebra only: equations, identities, solving, substitution, case splits by factoring |
| Step the engine cannot verify ("Step Too Large") | Sent to human review, with the line flagged |
| Score when a proof breaks after reaching milestones | Per problem: `milestones` (keep the points) or `strict` (zero on any error) |

Out of scope for v1 (each of these goes to human review): inequalities,
number theory, geometry, trigonometry, roots and logarithms, induction, OCR
of photos, hacking. Photo-only proofs keep today's behaviour and wait for a
reviewer.

---

## 1. Guiding rules

1. **Sound or silent.** The engine accepts a step only through a tactic that
   is a valid deduction (section 4). If no tactic applies, the step is not
   rejected; it goes to review.
2. **No negative verdict without evidence.** Wrong Answer and division
   errors always come with concrete values the contestant can check by hand:
   values that break the step, or a value that makes a denominator zero.
   Structural errors (syntax, an undeclared variable, an assumption the
   problem does not allow) quote the offending text. Without evidence, the
   line goes to review.
3. **Deterministic.** Same proof, same instance, same verdict, on any
   machine and under any load. Budgets count evaluations, not milliseconds.
   Wall time is only a safety stop, and hitting it is `judge_error`, never a
   verdict about the proof.
4. **No new syntax to learn.** Contestants write ordinary mathematics. The
   only convention is the one the proof box already uses: math goes between
   `$...$`.

## 2. Input format

A proof is the text of the existing Typst proof box. Lines are separated by
newlines. Text outside `$...$` is prose. Inside `$...$` is math in the
existing closed-form grammar (`engine-cpp/src/expr.h`), extended with:

| Addition | Syntax |
|---|---|
| Relations | `=`, `!=`; also `≠` |
| Chains | `A = B = C` (inequalities in a chain → review in v1) |
| Implication between math | `=>`, `<=>`, `==>`, `⇒`, `⇔`, inside or outside `$...$` |
| Fractions | `frac(a, b)` (Typst) as well as `a/b` |
| Disjunction in a goal or a conclusion | `or` / `sau` between equations |

### Structural lexer (EN + RO)

Prose is matched case-insensitively after Romanian diacritics are folded
(ă â → a, î → i, ș ş → s, ț ţ → t). The first connector before a math segment
gives the segment its role. Unmatched prose is noise and is ignored.

| Role | English | Romanian | Effect |
|---|---|---|---|
| `ASSUME` | let, assume, suppose, given, for, consider | fie, presupunem, consideram, pentru | Adds a hypothesis or a definition (`t = x + 1/x` with a new `t`) to the current branch. Must be allowed by the problem (section 5) |
| `CASE` | case *n*, if | cazul *n*, daca | Opens a branch. `Case 1.2` nests one level under `Case 1` |
| `DERIVE` | then, so, hence, thus, therefore, we get, it follows, `=>`, `<=>` | atunci, deci, rezulta, obtinem, asadar | A claim the engine must verify |
| `CITE` | by, using, from | conform, din, folosind | Recorded as a hint; unused by algebra in v1 |
| `CLOSE` | in all cases, in both cases, qed, ∎, q.e.d. | in toate cazurile, in ambele cazuri, ctd | Closes the open cases; the next claim must hold in every branch |

A math segment with no connector is a `DERIVE` claim, unless an earlier
segment on the same line was an assumption or a case condition: then it
continues that role ("Fie $x$ cu $x^2 = 4$" assumes both). Math segments joined
only by "or" / "sau" in prose form one disjunction. An unnumbered case
("If …", "Otherwise …") is a sibling of the innermost open case, so nested
cases need numbers (`Case 1.1`). The first line may restate the problem's
hypotheses without being checked against anything.

Typed symbols are accepted and mapped to ASCII: − · × ≤ ≥ ≠ ⇒ ⇔ ∈ ℝ ℤ ℕ ℚ ℂ
² ³.

### Chain unrolling

`$A = B = C = D$` becomes the links `A = B`, `B = C`, `C = D`, each checked on
its own. Transitivity then adds `A = D` as a fact. Every link must pass for
the line to pass. The report names the failing link.

## 3. The proof graph

Parsing produces a tree of **branches**. Each branch holds an ordered list
of **facts**. A fact is an equation stored in zero form `f = L − R`, with its
source line, role and verification status.

- The root branch starts with the problem's hypotheses.
- `ASSUME` adds a fact without checking it. That is allowed only for a
  definition of a fresh variable, a case condition, or a restated
  hypothesis; anything else is Domain Error ("assumes something the problem
  does not give").
- `DERIVE` adds a fact once a tactic verifies it from the branch's facts
  (its own plus all its ancestors').
- `CASE` children of one parent must be **exhaustive**. v1 accepts two
  patterns:
  - **Zero-product split**: the parent has a fact `f = 0` and the cases are
    `f₁ = 0, …, f_k = 0` with `f ≡ c·f₁·…·f_k` (c a nonzero constant).
  - **Complementary pair**: `g = 0` and `g ≠ 0`.

  Any other case structure goes to review.
- A branch is **closed** if it derives a contradiction (`c = 0` for a
  nonzero constant c). A closed branch satisfies every goal.

Premises are all facts of the branch, not only the previous line. This is
more forgiving than a strict line-to-line edge and just as sound.

## 4. Core 1: the step cascade

Each claim `S` is turned into zero form `f_S`. Tactics run in order, and the
first that succeeds verifies the step and is recorded in the report.

All tests evaluate in F_p at random points. Points come from the existing
splitmix64 stream, seeded per submission attempt. Each "≡" is
Schwartz-Zippel with 24 points. A false accept needs a polynomial of degree
d to vanish at all 24 points: probability at most (d/p)²⁴. Final
acceptance repeats the check with a **second prime**. That stops crafted
inputs like `1000000007·x = 0`, which vanish mod p but not over the
rationals.

| # | Tactic | Test | Covers |
|---|---|---|---|
| T0 | Substitution | Before any test, substitute definitions (`t = E`) and solved values in the branch (`x = 2` inside Case 1) | "plug in", working inside a case |
| T1 | Identity | `L ≡ R` | Expanding, factoring, simplifying, chain links |
| T2 | Rewrite | `f_S ≡ c·f_F` for one fact F and a constant c ≠ 0 (projective fingerprint: divide both value vectors by their first nonzero entry and compare) | Moving terms across sides, multiplying both sides by a constant, swapping sides |
| T3 | Linear combination | `f_S ≡ Σ cᵢ·f_Fᵢ` over at most 3 facts. Solve for the cᵢ on 3 points, then confirm on 24 others | Adding or subtracting equations, eliminating a variable linearly |
| T4 | Multiply by an expression | `f_S ≡ g·f_F` where g is read off the line's structure (both sides of F multiplied by the same factor) | "multiply both sides by x" |
| T5 | Divide by an expression | `f_S·g ≡ c·f_F`. Valid only if `g ≠ 0` is a fact in the branch or g is a nonzero constant. Otherwise Domain Error if a witness exists (below), or review if not | "divide both sides by x − 1" |

If no tactic verifies the step:

1. **Witness search.** Look for small integer values (each variable in
   −20…20, at most 70 000 points) that satisfy every fact of the branch
   exactly and make the claim false. Exact rational arithmetic is used, with
   overflow detection; a point that overflows is skipped. If a point is
   found → **Wrong Answer on line k**, with the values and both sides
   evaluated.
2. Otherwise → **review** ("Step Too Large on line k").

Denominators: before a line is used, every denominator in it is tested by the
same witness search. If a point in the branch makes it zero and no `g ≠ 0`
fact covers it → **Domain Error on line k**, with that point.

### Step size

The cascade proves that a step is *true*, not that it is *shown*. Without a
limit, a one-line proof of an identity would pass T1. Each verified step
therefore gets a size: the Zhang-Shasha tree edit distance (existing
`ted.cpp`) between the step's expression and the closest premise, after
canonical ordering of sums and products. If the size exceeds the problem's
`max_step` (default 12 edits; setters can raise or lower it), the step goes
to review instead of passing.

## 5. Problem setup

New fields on proof problems, set in the admin page:

| Field | Example | Meaning |
|---|---|---|
| Variables | `x` | Free variables the proof may use. Fresh ones can appear only through `Let t = …` |
| Hypotheses | `x^2 - 5x + 6 = 0` | Facts given by the problem, one per line. May use instance parameters |
| Goal | `x = 2 or x = 3` | What every open branch must end with |
| Scoring | `milestones` / `strict` | See section 6 |
| Max step | 12 | Step-size threshold (section 4) |

**Milestones** reuse `problem_checkpoints`. For proof problems, `master_expr`
holds a relation (`(x - 2)(x - 3) = 0`) and `points` its value. A milestone
is reached when a verified fact passes T2 against it, which makes the match
indifferent to term order, sides and constant factors. Comparing a handful
of facts against a handful of milestones costs microseconds, so no stored
hash table is needed. Milestones are computed per contestant instance, like
checkpoints today.

## 6. Verdicts and scoring

The goal is **reached** when every open leaf branch has a verified fact that
passes T2 against one disjunct of the goal (or against the whole goal, for a
single equation).

| Outcome | Verdict code | Score under `milestones` | Score under `strict` |
|---|---|---|---|
| Every step verified, goal reached | `halmos` — AC | 7 | 7 |
| Every step verified, goal not reached | `unproven_goal` (new) — UG | milestones reached | milestones reached |
| First failure is a wrong step | `wrong_answer` — WA | milestones reached before the failure; stored as `partial` if > 0 | 0 |
| First failure is a domain or syntax error | `domain_error` (new) / `parse_error` — CE | as for WA | 0 |
| A step went to review, no earlier failure | *(no verdict yet)*: submission status `review` (new) | decided by the reviewer | decided by the reviewer |

Milestone points are capped at 6, so only a complete proof scores 7. Points
count only from lines **before** the first failure, because later lines may
rest on the false one. A WA or CE that keeps points under `milestones` is
stored with verdict `partial`. The failure itself is kept in `details`, so
the existing rule (`halmos` = 7, `partial` = 1–6, everything else 0) stays.

`verdicts.details` holds the full report:

```json
{
  "engine": "proof/1",
  "scoring": "milestones",
  "steps": [
    {"line": 2, "status": "ok", "tactic": "T1"},
    {"line": 3, "status": "ok", "tactic": "split", "cases": [4, 6]},
    {"line": 7, "status": "wrong", "link": "x = 3",
     "witness": {"x": 2}, "lhs": "2", "rhs": "3"}
  ],
  "first_failure": {"line": 7, "kind": "wrong_answer"},
  "milestones": [{"ordinal": 1, "line": 3, "points": 2}],
  "goal": {"reached": false}
}
```

### Review

The admin page gets a **Review** tab listing proofs with status `review`, plus
photo-only proofs. A reviewer sees the proof, the engine's per-line report
with flagged lines highlighted, and the milestones found so far. They then
either:

- **accept the flagged step(s)**: the engine reruns, treating those lines as
  verified (the next attempt), or
- **grade directly**: they set the verdict and score, with a note.

Both paths write a new verdict attempt, so the existing stale-attempt
protection applies.

## 7. Worked example

Problem: hypothesis `x^2 - 5x + 6 = 0`, goal `x = 2 or x = 3`, milestone 1
`(x-2)(x-3) = 0` worth 3 points, scoring `milestones`.

```
Fie $x$ cu $x^2 - 5x + 6 = 0$.                  ASSUME (restated hypothesis)
Atunci $(x - 2)(x - 3) = 0$.                    DERIVE: T2 against the hypothesis; milestone 1 (3 pts)
Cazul 1: $x - 2 = 0$, deci $x = 2$.             CASE (zero-product split); DERIVE T2
Cazul 2: $x - 3 = 0$, deci $x = 3$.             CASE; DERIVE T2
In ambele cazuri $x = 2$ sau $x = 3$.           CLOSE: goal reached in both branches
```

Verdict `halmos`, 7 points.

If line 4 instead said `deci $x = 4$`, the witness search finds `x = 3`:
it satisfies the branch fact `x - 3 = 0` and gives `3 ≠ 4`. The verdict is
Wrong Answer on line 4, shown as `partial` with 3 points (milestone 1),
because the problem uses `milestones`. Under `strict` it would be
`wrong_answer` with 0 points.

## 8. Where it lives

| Piece | Location |
|---|---|
| Grammar: relations, chains, `frac`, `or` | `engine-cpp/src/expr.{h,cpp}`, mirrored in `frontend/src/mathexpr.ts` |
| Lexer and proof graph | new `engine-cpp/src/proof_parse.{h,cpp}` |
| Cascade, witness search, step size | new `engine-cpp/src/proof_check.{h,cpp}`, reusing `equiv`, `field`, `ted` |
| Second prime | `field.h` gains a second modulus; the evaluator takes the field as a parameter |
| Judge dispatch | `judge.cpp`: `SUB_PROOF` → `judge_proof`; `db.cpp` claims proof submissions that contain math |
| Schema | migration `003_proof_engine.sql`: verdict codes `unproven_goal`, `domain_error`; status `review`; problem columns `proof_scoring`, `proof_spec`, `proof_max_step` |
| API | proof fields in admin problem endpoints; `GET /admin/reviews`; `POST /admin/reviews/{id}` |
| UI | admin proof setup and milestone editor; per-line report on the submission page; Review tab; a short format guide with EN and RO examples next to the proof box |

## 9. Delivery plan

1. **Parse.** Grammar extensions, lexer, chain unrolling, proof graph, with
   unit tests on EN and RO proofs. A `halmosd parse-proof` command prints
   the graph. No verdicts yet.
2. **Judge.** Cascade T0–T5, second prime, witness search, step size,
   verdicts and scoring policies, migration 003, proof claiming. Unit and
   end-to-end tests.
3. **Product.** Admin proof setup and milestones, per-line report, Review
   tab, format guide. Browser tests.

Each step is one pull request and ships with tests.
