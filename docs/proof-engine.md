# Proof engine, v1: the algebra spine

Status: v1 is implemented, in all three steps.
- Engine: `engine-cpp/src/proof_parse.*`, `proof_check.*` and the statement
  grammar in `expr.*`.
- Database: migrations `003_proof_engine.sql` and `004_proof_reviews.sql`.
- CLI: `halmosd parse-proof` and `check-proof`.
- UI: the admin panel (`frontend/src/pages/admin/`), the per-line report
  (`components/ProofReport.tsx`) and the format guide on the problem page.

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

Added after v1: number theory (congruences and divisibility over the
integers, section 4b), inequalities (4c), roots, rationals and sums (4d),
proofs by contradiction (4e), functional equations and recurrences (4f),
induction (4g), existence claims (4h), trigonometry (4i) and logarithms
(4j), closed forms of sums (4k), geometry by complex numbers (4l), and
floor, ceil, max and min (4m), congruences modulo a variable with
Fermat's and Wilson's theorems (4n), "find all" problems (4o),
divisors of a number (4p), monotone functions and comparisons of
numbers (4q), minimum and maximum problems (4r), gcd and lcm (4s), and the binomial
theorem (4t).

Still out of scope (each of these goes to human review): synthetic
geometry, counting arguments, OCR of photos, hacking. Photo-only proofs wait for a
reviewer.

---

## 1. Guiding rules

1. **Sound or silent.** The engine accepts a step only through a tactic that
   is a valid deduction (section 4). If no tactic applies, the step is not
   rejected; it goes to review.
2. **No negative verdict without evidence.** Wrong Answer and division
   errors always come with concrete values the contestant can check by hand:
   values that break the step, or a value that makes a divisor zero.
   Structural errors (syntax, an unknown variable) quote the offending text.
   Without evidence, the line goes to review.
3. **Deterministic.** Same proof, same instance, same seed, same verdict, on
   any machine and under any load. Budgets count expression evaluations, not
   milliseconds (4 million per proof). Running out sends the proof to review;
   it is never a verdict about the proof.
4. **No new syntax to learn.** Contestants write ordinary mathematics. The
   only convention is the one the proof box already uses: math goes between
   `$...$`.

## 2. Input format

A proof is the text of the existing Typst proof box. Lines are separated by
newlines. Text outside `$...$` is prose. Inside `$...$` is math in the
existing closed-form grammar (`engine-cpp/src/expr.h`), extended with:

| Addition | Syntax |
|---|---|
| Relations | `=`, `!=`, `<`, `<=`, `>`, `>=`; also `≠ ≤ ≥` |
| Chains | `A = B = C`, `0 < a <= b`; each link is checked, then the first-to-last relation is a fact |
| Implication between math | `=>`, `<=>`, `==>`, `⇒`, `⇔`, inside or outside `$...$` |
| Fractions and products | `frac(a, b)`, `a dot b`, `a times b` (Typst) as well as `a/b`, `a*b` |
| Disjunction | `or` / `sau` (or `"or"` in Typst) between equations |
| Declarations | `x, y in RR` |
| Congruences | `n^2 ≡ 1 (mod 8)`, also `equiv` (Typst) and a trailing `mod 8`; one modulus per statement |
| Divisibility | `3 \| n^3 - n` (also `∣`, `divides`), `3 ∤ 7` (also `!\|`) |
| Integer declarations | `n in ZZ`, `n in NN` |

### Structural lexer (EN + RO)

Prose is matched case-insensitively after Romanian diacritics are folded
(ă â → a, î → i, ș ş → s, ț ţ → t). The connector nearest a math segment
gives the segment its role. Unmatched prose is noise and is ignored.

| Role | English | Romanian | Effect |
|---|---|---|---|
| `ASSUME` | let, assume, suppose, given, for, consider, denote, define, set | fie, presupunem, consideram, pentru, notam | A declaration, a definition (`t = x + 1/x` with a new `t`), or a restated fact (section 3) |
| `CASE` | a line starting with case *n*, if, otherwise | cazul *n*, daca, altfel | Opens a branch whose first math is its condition. `Case 1.2` nests under `Case 1` |
| `DERIVE` | then, so, hence, thus, therefore, we get, it follows, `=>`, `<=>` | atunci, deci, rezulta, obtinem, asadar, avem | A claim the engine must verify |
| `CITE` | by, using, from | conform, din, folosind | Recorded as a hint; unused by algebra in v1 |
| `CLOSE` | in all cases, in both cases | in toate cazurile, in ambele cazuri | Closes the innermost group of cases; claims on that line belong to the parent branch |
| Predicate | $x$ is (not) rational / irrational / an integer / natural / even / odd; also "must (also) be", "has to be" | este (nu este) irational / intreg / par / impar; "trebuie sa fie" | The math becomes a membership or parity claim. "Both $a$ and $b$ are even" gives the predicate to both |
| Divisibility | $a$ is (not) divisible by $b$, is a multiple of $b$; $a$ divides / does not divide $b$ | este divizibil cu, se divide cu, este multiplu de; divide, nu divide | Joins the two math segments into `(b) \| (a)` or `(a) \| (b)` |

A math segment with no connector is a `DERIVE` claim, unless an earlier
segment on the same line was an assumption or a case condition: then it
continues that role ("Fie $x$ cu $x^2 = 4$" assumes both). Math segments joined
only by "or" / "sau" in prose form one disjunction. An unnumbered case
("If …", "Otherwise …") is a sibling of the innermost open case, so nested
cases need numbers (`Case 1.1`). "qed", "∎" and "c.t.d." are recorded but have
no effect, and neither does an end mark typed as math (`$square$`, `$qed$`,
`$∎$`). A Typst heading (`= Proof: …`) or a `//` comment line is a title, not
part of the argument, even when it restates the claim.

Typed symbols are accepted and mapped to ASCII: − · × ≤ ≥ ≠ ⇒ ⇔ ∈ ℝ ℤ ℕ ℚ ℂ
² ³.

### Chain unrolling

`$A = B = C = D$` becomes the links `A = B`, `B = C`, `C = D`, each checked on
its own, in order. Each verified link is a fact for the next one.
Transitivity then adds `A = D` as a fact. Every link must pass for the line
to pass, and the report names the failing link.

## 3. The proof graph

Parsing produces a tree of **branches**. Each branch holds an ordered list
of **facts**. A fact is an equation in zero form `f = L − R` (or a `≠`,
inequality or disjunction fact), with its source line.

- The root branch starts with the problem's hypotheses (line 0).
- `ASSUME`:
  - A declaration (`Let $x$ be real`, `Fie $x, y in RR$`) allows the
    variable to be used.
  - A definition of a new variable (`Let $t = x + 1/x$`) adds a fact and a
    substitution.
  - Any other assumption must follow from the known facts, as a restatement.
    Otherwise it goes to review ("assumes something the problem does not
    give"), since it may be a legitimate proof by contradiction.
- `CASE` conditions are added to their branch without checking.
- `DERIVE` adds its facts once a tactic verifies them from the facts of the
  branch and all its ancestors.
- A group of cases is used to prove something only if it is **exhaustive**.
  v1 accepts three patterns:
  - **Zero-product split**: each case has one equation `fᵢ = 0`, and
    `f₁·…·f_k` is a constant combination of the parent's facts from before
    the split (or a known disjunction lists exactly those cases).
  - **Complementary pair**: `g = 0` and `g ≠ 0`.
  - **"Otherwise"**: one case with one condition plus one case with none.
    When the condition is `g = 0` or `g ≠ 0`, the otherwise branch gets the
    opposite fact.

  A split that matches none of these cannot prove anything; the claim goes
  to review with the reason.
- A branch is **contradictory** if its facts force a nonzero constant to be
  zero, or contain both `g = 0` and `g ≠ 0`. That includes an impossible case
  such as `x = 4` under `x² − 5x + 6 = 0`. Every claim in it holds
  vacuously.

## 4. Core 1: the step cascade

Each claim is turned into zero form and checked by the tactics below, in
order; the first that succeeds is recorded in the report.

All tests evaluate in F_p at random points (splitmix64, seeded per
submission attempt). Every test runs modulo **two primes**, 1e9+7 and
998244353. A false accept needs the polynomials to agree at every sampled
point modulo both primes. The second prime stops crafted inputs like
`1000000007·x = 0`, which vanish mod 1e9+7 but not over the rationals.

| # | Tactic | Test | Covers |
|---|---|---|---|
| T0 | Substitution | Before any test: a fact `v = E`, with `v` a lone variable not in `E`, replaces `v` by `E` in its branch. This covers definitions and solved values (`x = 2` inside Case 1). Variables inside symbolic exponents are never substituted | "plug in", working inside a case |
| T1 | Identity | `f_S ≡ 0` | Expanding, factoring, simplifying, chain links |
| T2 | Rewrite | `f_S` is a constant multiple of one fact | Moving terms across sides, swapping sides, multiplying both sides by a constant |
| T3 | Combination | `f_S` is a constant linear combination of the 40 most recent facts. Gauss-Jordan elimination on at least 24 points decides it | Adding or subtracting equations, eliminating a variable |
| T4 | Multiply | `f_S ≡ c·g·f_F`, where g is one of: a denominator of F, a factor of the claim, or `L_F + R_F` | Clearing denominators, multiplying both sides, squaring both sides |
| T5 | Divide | `g·f_S ≡ c·f_F`, where g is a factor of F's sides. Valid only if g is a nonzero constant or `g ≠ 0` is a known fact | Cancelling a common factor |
| — | Zero product | for a disjunction: the product of its zero forms is a combination of facts | "(x−2)(x−3) = 0, so x = 2 or x = 3" |
| — | Known fact | the claim restates a known disjunction or `≠` fact | |
| — | Cases | the claim holds in every branch of an exhaustive split of the current branch | "in both cases …" |

If no tactic verifies the step:

1. **Counterexample search.** The engine looks for small integer values that
   satisfy every fact of the branch exactly and make the claim false:
   - each free variable runs over −20…20 (fewer values when there are more
     than two variables), smallest first;
   - arithmetic is exact rational, with overflow detection.

   A point found → **Wrong Answer on line k**, with the values and both
   sides evaluated.
2. Otherwise → **review** ("could not verify this step").

**Division:** a T5 step whose divisor is not known to be nonzero is a
**Domain Error on line k** when the same search finds a point of the branch
where the divisor is zero; otherwise it goes to review. Denominators that
merely appear in expressions are fine: an identity holds wherever both sides
are defined.

### Step size

The cascade proves that a step is *true*, not that it is *shown*. Without a
limit, a one-line proof of an identity would pass T1. Identity and rewrite
steps therefore get a size: the Zhang-Shasha tree edit distance (`ted.cpp`)
between the two sides, or between the claim and its premise, after canonical
ordering of sums and products. If the size exceeds the problem's
`proof_max_step`, the step goes to review. The default is 40: cancelling
terms already costs about 20 edits. Setters of identity-style problems
should lower it, and 0 turns the check off.

## 4b. Number theory: residues

A polynomial with integer coefficients takes, modulo m, a value that depends
only on the residues of its variables mod m. So a congruence or divisibility
claim about integer variables, with a constant modulus, is decided exactly:
the engine tries every residue assignment consistent with the known facts
(tactic `residues`).

- **Facts used:** equations hold modulo anything; known congruences are used
  when their modulus divides the working modulus. The working modulus is the
  claim's modulus, enlarged to the lcm with known moduli while the search
  stays within 10⁶ assignments.
- **Integers only:** every variable involved must be known to be an integer:
  - the problem's domain is `integer` (all its variables);
  - or a declaration such as `Let $n in ZZ$`;
  - or a new variable introduced as below.

  Otherwise the step goes to review with the reason.
- **Wrong only with evidence:** a false congruence is Wrong Answer only with
  integers that satisfy every fact and break it. The report shows the
  residue it found.
- **Residue case splits** ("Case 1: $n ≡ 0 (mod 3)$ …") are exhaustive when
  every residue assignment allowed by the parent's facts satisfies some case.
  A missing case is reported as "the cases miss some residues".
- **"Let $n = 3k + 1$"** (tactic `write_as`) introduces a new integer `k`. It
  is accepted when the branch proves `n ≡ 1 (mod 3)`; otherwise it goes to
  review, and `k` stays usable.
- **Undecided:** a symbolic modulus (`mod m` with `m` a variable), a
  non-integer substitution, or too many residues go to review.
- **Euclid's lemma needs a reason.** "$2 | a^2$, so $2 | a$" and
  "$a^2 = 2b^2$, so $2 | a$" are true, and residues confirm them, but the
  step is the lemma that a prime dividing a power divides the base: often
  the crux of the problem, and a jury takes points for skipping it. The
  engine spots such a step: a claim `m | x` about one variable that no
  longer follows once the facts where `x` occurs only squared or higher are
  set aside. It passes when:
  - the line gives the reason: "since 2 is prime", "by Euclid's lemma",
    "fiind prim", "the fundamental theorem of arithmetic";
  - or the proof already did, for the same modulus: a cited use, or a
    contradiction block concluding `m | x` ("if $p$ were odd, $p^2$ would
    be odd"). Later uses ("so $q$ is even too") then pass.

  Otherwise the step is a `gap` ("concludes 2 | a from a power of a
  without saying why"), and the `lemma_gap` rule takes 2 points (section
  6). Forward steps need nothing: `a = 2k`, so `2 | a`; `2 | a`, so
  `2 | a^2`.
- **Naming the assumed number:** in "Suppose $p$ is odd, $p = 2m + 1$" the
  equation with the new `m` is a definition, not a second assumption.

Residue steps have no step-size limit: a single congruence over a few
variables is decided outright. A problem whose whole goal is such a
congruence is therefore easy to prove in one line, and setters should rely on
milestones or pose larger goals.

**Notation.** `6!` and other sums and products with number bounds have
residues, so `6! ≡ -1 (mod 7)` (Wilson) checks. `phi(n)` is Euler's
totient of a number (`phi(10) = 4`). `x ≡ 0, 1, 2 (mod 4)` is the
disjunction of the three congruences. "Modulo $3$, $x^2 ≡ 2$ ..." gives the
modulus to the congruences on the line that have none, and a relation
followed by "has no solution" ("is impossible", "nu are soluții") is
claimed negated: "$x^2 ≡ 2$ has no solution" is `x^2 ≢ 2 (mod 3)`.

## 4c. Inequalities: positivity certificates

An inequality step `L >= R` (or `>`, `<=`, `<`) is checked by an exact
identity. The engine writes `L - R` as a polynomial and looks for nonnegative
rational weights such that

```
L - R = sum of  w * (a known fact g >= 0)
              + w * (a product of two known facts)
              + w * (a square)
              + w * (a known fact times a square)
              + a constant >= 0
```

holds term by term. Each term is nonnegative wherever the facts hold, so the
step holds too. A strict step (`>`) also needs a positive weight on something
strictly positive: a strict fact, the product of two strict facts, the square
of something known to be nonzero, or the constant.

- **Exact search:** the weights come from an exact rational LP (two-phase
  simplex with Bland's rule, `engine-cpp/src/lp.*`) over exact polynomials
  (`engine-cpp/src/poly.*`). There is no floating point and no sampling, so a
  verified step comes with its identity. The report shows it as `cert`, for
  example `a^2 - 2ab + b^2 = (a - b)^2`.
- **Families, smallest first:**
  1. `sum`: the facts alone. Covers adding inequalities, chaining
     (`a <= b <= c`) and restating.
  2. `product`: products of two facts. Covers multiplying both sides by
     something positive and squaring `0 <= a <= b`.
  3. `squares`: squares and facts times squares.
- **Where the squares come from:**
  - squares written in the claim or the facts;
  - the variables and their pairwise sums and differences;
  - completing the square one variable at a time (Lagrange's method), so
    every nonnegative quadratic form is covered;
  - binomials `m_i ± m_j` over a half-degree monomial basis. This covers
    every diagonally dominant sum of squares over that basis, for example
    Cauchy–Schwarz (`(ay - bx)^2 + …`) and `a^4 + b^4 >= a^3 b + a b^3`.
- **Equations and definitions** are substituted first. An equation that is
  linear in one variable is solved for it, so `a + b = 2` turns `ab <= 1`
  into `(b - 1)^2 >= 0`. Other equations enter with either sign.
- **Denominators:** `L - R = N / D`. A factor of `D` that the facts show
  positive (or negative) is divided out; an even power is positive wherever
  the claim is defined; any other factor multiplies `N`. So, with `a, b > 0`,
  `1/a + 1/b >= 4/(a + b)` reduces to `(a - b)^2 >= 0`.
- **Integers:** over the integer domain, `g > 0` with integer coefficients
  is used as `g - 1 >= 0`.
- **Case splits by sign** ("Case 1: $x >= 0$ … Case 2: $x < 0$") are
  exhaustive when the cases relate the same two sides, up to a constant
  factor, and together cover `<`, `=` and `>`. Cases whose facts cannot
  hold together are vacuous.
- **Wrong only with evidence:** a step without a certificate is Wrong Answer
  only at a point that satisfies every fact and breaks it. Small integers are
  tried first, then halves, so `a^2 >= a` fails at `a = 1/2`.

**Step size.** The nonlinear terms of the certificate (products, squares,
facts times squares) are counted as `terms`. Above `proof_spec.max_terms`
(default 4) the step goes to review as too large. Citing an inequality
("By AM-GM, …") doubles the limit. So `a^2 + b^2 + c^2 >= ab + bc + ca`
(three squares) is one step, while three-term AM-GM needs a citation or
intermediate steps. 0 removes the limit.

**Roots** (tactic `roots`). AM-GM, GM-HM, QM-AM and the like check as
written, with `sqrt(x)` and `root(k, x)` (k up to 6):

- *Roots of monomials:* a variable under a root is written as a power of a
  new variable, its root, with the least exponent that makes every such
  root a monomial: with `a, b > 0`, a = s², b = t², so `sqrt(ab)` = st and
  `a + b >= 2 sqrt(ab)` is (s − t)² ≥ 0. Even roots need the variable
  nonnegative by the facts; odd roots need nothing (`a + b + c >= 3
  root(3, abc)` with a = x³, …, is x³ + y³ + z³ ≥ 3xyz). Constants that are
  not perfect powers stay roots of their own: `sqrt(2ab)` = sqrt(2)·st.
- *Squaring:* any other square root v = sqrt(R) is removed: with the claim
  t = A + C·v (powers of v reduced by v² = R), t ≥ 0 follows from A ≥ 0 and
  A² − R·C² ≥ 0, or from C·v ≥ 0 and R·C² − A² ≥ 0. Each part may be squared
  again, so `sqrt(a) + sqrt(b) <= sqrt(2(a + b))`, `sqrt((a^2 + b^2)/2) >=
  (a + b)/2` and `sqrt(2) + sqrt(3) < sqrt(10)` check. Absolute values are
  square roots too (|x|² = x²): the triangle inequality `abs(a + b) <=
  abs(a) + abs(b)` and `abs(a - b) >= abs(a) - abs(b)` check; with three
  terms, write it in two steps.
- *Positive factors:* a monomial common to every term, with positive
  variables, is divided out: GM-HM, `sqrt(ab) >= 2ab/(a + b)`, is
  st(s − t)² ≥ 0, so (s − t)² ≥ 0.
- *Equations:* l = r with a root v, v^k = R, l − r = A + C·v, is raised to
  the k-th power: C^k·R = (−A)^k where the facts hold (so `sqrt(ab) = 2`
  given ab = 4, `root(3, abc) = 1` given abc = 1). For even k, C·v and −A
  also need the same sign, and every even root's radicand must be
  nonnegative by the facts alone, as in the evaluator below.

The usual AM-GM chain `a + b + c >= 3 root(3, abc) = 3` (with abc = 1)
checks link by link.

**Dividing by a positive fact.** When a fact says g > 0, t ≥ 0 also
follows from t·g ≥ 0: with x > 0, `x^2 >= x` gives `x >= 1`.

**Disjunctions** ("x ≤ −1 or x ≥ 1"): one alternative is proved with the
others assumed false (not (a ≤ b) is a > b, not (a = b) is a ≠ b); each
alternative is tried. So x² ≥ 1 gives `x <= -1 or x >= 1`.

**Not covered** (these go to review): fractional powers written as
exponents (`a^(1/2)`; write `sqrt(a)`), inequalities whose only
certificates need higher-degree multipliers, and power means beyond what squaring reaches. Schur's inequality has a
certificate but is larger than one unexplained step: cite it ("By
Schur").

**Difference substitution.** When no certificate is found and every
variable of the polynomial is known to be `>= 0` (at most four of them,
degree at most 8), each order `x1 >= x2 >= ... >= xn` is written with
nonnegative gaps, `xn = t`, `x(n-1) = t + u`, ..., and expanded. No negative
coefficient in any order proves the step (tactic `cases`, "every order of
the variables gives nonnegative coefficients"). A strict step also needs
every variable `> 0` and a positive pure power of `t`. Schur's inequality,
`a^3 + b^3 + c^3 + 3abc >= sum a^2 b`, and its fourth-degree form check this
way; with `2abc` the step is wrong at `a = b = c = 1`.

## 4d. Roots, rationals and functions in the grammar

The grammar knows more than polynomials:

| Written | Meaning |
|---|---|
| `sqrt(2)`, `sqrt 2`, `√2`, `root(3, 2)`, `2^(1/3)` | Roots |
| `gcd(a, b)`, `lcm(a, b)`, `abs(x)` | The usual functions |
| `n!`, `binom(n, k)` | `prod_(i=1)^n i` and `n!/(k!(n-k)!)` |
| `sum_(i=1)^n i^2`, `prod_(i=1)^n (1 + 1/i)` | Sums and products (Typst syntax; also `∑`, `∏`) |
| `1 + 2 + ... + n`, `1 + 3 + ... + (2n - 1)` | An ellipsis (`...`, `…`, `dots`) |
| `f(x + y)`, `a_n`, `a_(n+1)` | Declared functions and sequences |
| `x in QQ`, `sqrt(2) notin QQ`, `A = B in QQ` | Membership (also `∉`) |
| "$x$ is rational / irrational / an integer / even / odd" | The same, written in prose; even and odd become `2 \| x`, `2 ∤ x` |

**Ellipses.** The summand is inferred from the terms: the last term with one
of its variables replaced by the index, starting from the value that gives
the first term (`1 + 3 + ... + (2n - 1)` is `sum_(i=1)^n (2i - 1)`), or the
index itself running up to the last term (`1 + 2 + ... + n^2`). Terms after
the last one are added as written (`1 + 2 + ... + k + (k + 1)`). An
ellipsis whose pattern cannot be told is a parse error.

**Declared functions** are single letters listed in `proof_spec.functions`
or declared in the proof (`Let $f: RR -> RR$`). Elsewhere `f(x)` is still
`f·x`.

**Values at random points** (the tests of section 4):

- A function, `gcd` and `lcm` take a pseudo-random value determined by the
  point and their arguments: equal arguments, equal values. So a step that
  holds for every function passes, and one that needs more fails.
- `sqrt` takes one of the two square roots, chosen at random per point;
  every test runs on 2^k times more points when k roots of variables are
  involved, so a step true for only some choices of roots fails
  (`sqrt(x^2) = x` is rejected). A constant radicand is split into primes
  first, since `sqrt(6) = sqrt(2)·sqrt(3)` for positive numbers; any choice
  of signs is then sound. If a radicand prime is not a square modulo the
  usual primes, the check runs modulo two other primes (`p ≡ 1 (mod 8q)`)
  where it is.
- A sum with constant bounds is computed. One whose upper bound is
  `base + c` (c a small integer) is a pseudo-random value of the summand and
  `base`, plus the last `c` terms: so `S(n + 1) = S(n) + f(n + 1)` holds
  exactly, while nothing else about `S` is assumed. Factorials and binomial
  coefficients peel the same way, so Pascal's rule is an identity.

**Rationals.** A claim `E in QQ` holds when `E` is built from integers,
rational variables (`Let $r in QQ$`), parameters and facts `F in QQ` with
`+ - · /` and integer powers (`closure`). `E in ZZ` likewise, without
division. The k-th root of a rational constant that is not a perfect k-th
power is irrational (`known`), except when that is the problem's goal. A
claim `A != B` holds when one side is irrational and the other rational.

**Rational forms.** On a line that writes a rational number as a fraction of
two new letters, `$sqrt(2) = p/q$`, the engine introduces `p` and `q` as
integers with `q != 0` (`rational`). On the same line, `q > 0`, `q >= 1` and
`gcd(p, q) = 1` are accepted, since every rational has such a form; so is
prose such as "in lowest terms", "coprime" or "prime între ele".

**Coprimality in residues.** A fact `gcd(a, b) = 1` excludes the residue
assignments where a prime of the working modulus divides both. With
`2 | p` and `2 | q` known, no assignment is left: the branch is
contradictory.

**Residues, made exact.** Section 4b now enumerates finely enough for two
cases that were unsound before: with constant denominators `D`
(`n(n + 1)/2`), residues run modulo `w·D`; a variable in an exponent (`2^n`)
runs over `0 … L + lcm(w, λ(w)) - 1`, which covers every pattern of
`(n mod w, b^n mod w)` for `n >= 0`. Exponents are taken to be nonnegative
integers. Facts that link the claim's variables to other integers
(`p^2 = 2q^2` for a claim about `p`) join the search while it stays small.

**`A != B`** is verified by a known `!=` fact, a nonzero constant
difference, an irrational against a rational, a strict inequality (section
4c), or different residues modulo 2, 3, 4, 5, 7, 8, 9 or a known modulus.
It is wrong only at a point where `A = B` and every fact holds.

## 4e. Contradiction

"Suppose, for contradiction, that …" (also "to the contrary", "assume not",
"prin absurd", "presupunem contrariul") opens a block, and so does "by
contradiction" next to an assumption ("Assume by contradiction that …").
"We argue by contradiction." on a line of its own opens the block at the
next line that assumes something; "so, by contradiction, …" in a conclusion
opens nothing. Its assumptions are
the block's conditions, like a case; they may introduce new variables. The
block ends on the line that says "contradiction", "contradicts",
"impossible" or "absurd" (on the opening line, only after its last math),
or at the end of the enclosing branch.

When the block ends, the engine reports one more step on its last line:

- **ok** (`contradiction`) when the block's facts cannot hold together
  (section 3, now also `x in QQ` next to `x notin QQ`, and residues with
  coprimality). Its conclusion, the negation of the assumption, becomes a
  fact of the enclosing branch: `=` becomes `!=`, `<` becomes `>=`, `in`
  becomes `notin`, `|` becomes `∤`. An assumption `sqrt(2) = p/q` with new
  `p`, `q` concludes `sqrt(2) notin QQ`. What is chosen about `p` and `q`
  (`p, q in ZZ`, `q != 0` or `q > 0`, `gcd(p, q) = 1`, "in lowest terms")
  may follow on the next line ("where …"), and "as an irreducible fraction:"
  may come on the line before the display.
- **review** when the facts do not visibly conflict ("the contradiction is
  not shown"), or when the assumption has several parts. The conclusion is
  still added, so the reviewer sees the rest of the proof checked.

"Assume the contrary" with no math assumes the negation of the goal.

## 4f. Functional equations and recurrences

`proof_spec.forall` names the variables the hypotheses hold for every value
of; `proof_spec.forall_where` adds conditions on them (`x != 0`). A
hypothesis that mentions such a variable is universal:

- **Substitution.** "Setting $x = y = 0$" (also taking, putting, plugging,
  for, let) adds the instance of every universal hypothesis that uses those
  variables; variables left out keep their names. A substitution must
  satisfy the conditions, or it goes to review.
- **Instances found automatically** (`instance`). A claim that is a linear
  combination of recent facts and one instance passes. The substitution is
  guessed from the function arguments: `f(2x)` against `f(x + y)` suggests
  `x = y = x`, and `a_(k+1)` against `a_(m+1)` suggests `m = k`.
- Without conditions, the hypothesis also holds at its own variables, so
  `f(x + y) = f(x) + f(y)` is a fact about the proof's `x` and `y`.

Use names for the universal variables that the rest of the problem does not
use for something else: for a sequence, `a_(m+1) = 2a_m + 1` with
`forall: ["m"]` next to the hypothesis `n >= 1`.

## 4g. Induction

```
We prove $1 + 2 + ... + n = n(n+1)/2$ by induction on $n$.
Base case: $n = 1$: $1 = 1 dot 2/2$.
Inductive step: assume $1 + 2 + ... + k = k(k+1)/2$ for some $k >= 1$.
Then $1 + 2 + ... + k + (k+1) = k(k+1)/2 + (k+1) = (k+1)(k+2)/2$.
By induction, $1 + 2 + ... + n = n(n+1)/2$.
```

- **Structure.** A line mentioning induction starts it; its math gives the
  variable (`$n$`) and the statement P(n) (otherwise the goal). Lines
  starting "Base case" / "Cazul de bază" / "Verificare" open base cases,
  "Inductive step" / "Pasul inductiv" / "Etapa de demonstrație" the step;
  "By induction" / "Prin inducție" ends it. Cases inside count from the
  step.
- **Base case.** `$n = 1$` fixes the value, and P(1) must hold there
  (checked, as written or not).
- **Step.** The hypothesis is P(k) with a new `k` (also "it holds for
  $n = k$"), or several of P(k), …, P(k + i) for strong induction. The step
  must reach P(k + d) in a line of its own, with d above every hypothesis;
  `k >= c` may restrict it.
- **Conclusion.** One more step on the last line (`induction`): ok when the
  base cases cover n0 … n0 + d - 1, the step's range starts by n0, and the
  problem's facts give n >= n0. P(n) then becomes a fact. Otherwise review,
  with the reason.

**Inequalities with powers, sums and roots.** Section 4c treats
`2^(k+1)` as `2·[2^k]`, a sum's upper bound as in 4d, and `sqrt(x)` as a
variable with `sqrt(x)^2 = x` and `sqrt(x) >= 0`. A power of a positive
constant is positive. So `2^k >= k + 1` gives `2^(k+1) >= k + 2`, and
Bernoulli's inequality follows from a product of facts. A fact whose
denominator another fact shows positive also counts without it.

**Combinations of facts.** An inequality that is a sum of known facts with
constant weights, nonnegative on the inequalities, holds whatever the
denominators: "S <= A and A <= B, so S <= B" chains the bounds of the Basel
induction (`2 - 1/k + 1/(k+1)^2 <= 2 - 1/(k+1)`). The weights are found at
random points modulo two primes and read as small fractions that must agree;
the identity then holds as rational functions. A strict claim needs a strict
fact with a positive weight. The certificate names the lines: "the claim is
1 * (line 4) + 1 * (line 5)".

**Roots of variables.** A variable under a square root that the problem
makes nonnegative is sampled as a square, x = s², with s its root. So a root
of a product of such variables splits: `sqrt(a)·sqrt(b) = sqrt(ab)`,
`sqrt(4a) = 2·sqrt(a)`, `sqrt(a^2 b) = a·sqrt(b)`, and AM-GM for two numbers
reads as written. Without the signs the rule is false (`sqrt(-1)·sqrt(-1)
!= sqrt(1)`), and such a step goes to review.

**Several base cases** may be shown on one line ("Base cases: $a_1 = 1$
and $a_2 = 3$"): each small value whose statement the base case shows
counts. A step from k and k + 1 to k + 2 needs two consecutive base cases,
and says which one is missing.

## 4h. Existence claims

A goal `exists a, b in ZZ: a^2 + b^2 = 5` (also `NN`, `NN*` for positive
integers, `QQ`, `RR` or no set for reals, `PP` for primes, section 4zb;
`∃` works too) is proved by naming witnesses and showing the property:

    Take $a = 1$ and $b = 2$.
    Then $a^2 + b^2 = 5$.

- The witnesses are the proof's: `a` and `b` are not problem variables, so
  the proof must define them ("Take", "Let", "Choose").
- The goal is reached when sound steps state the property and every witness
  is named at the root with a value of the set's kind: an integer for `ZZ`
  (a constant, or a polynomial in integer variables), also `>= 0` for `NN`
  and `>= 1` for `NN*`, a rational for `QQ`. A witness may use the problem's
  variables (`m = n + 1`).
- The report lists the witnesses (`"goal": {"reached": true, "witnesses":
  "a = 1, b = 2"}`) or says what is missing ("a = 1/2 is not shown to be in
  ZZ").
- Wrong witnesses make the property wrong, with the counterexample.
- From a statement: "Prove that there exist integers $a, b$ such that
  $a^2 + b^2 = 5$" and "Arătați că există numerele naturale $m, n$ astfel
  încât $m^2 - n^2 = 7$" are read as existence goals (section 5).

## 4i. Trigonometry

`sin`, `cos`, `tan` (`tg`), `cot` (`ctg`), `sec`, `csc` (`cosec`) and `pi`
(`π`) are part of the grammar, written `sin(2x)`, `sin 2x` or `sin^2 x`;
`30°` is `30·pi/180`.

**Angles as roots of unity.** Each angle variable v gets a random w_v in
the field, with e^(iv) = w_v^L (L clears the denominators of the angles'
coefficients, so `sin(x/2)` works), and multiples of π use a primitive N-th
root of unity ω. For an angle A = Σ c_v·v + r·π + s:

    E = e^(iA) = Π w_v^(c_v L) · ω^(r N / 2) · u^(s L)
    sin A = (E − 1/E) / 2i,   cos A = (E + 1/E) / 2,   i = ω^(N/4)

(u is the root for one radian). An identity between such values is a
rational identity in the w's and ω, so the usual random-point tests decide
it exactly: `sin 3x = 3 sin x − 4 sin^3 x`, the addition formulas,
`tan(x + y)`, half angles, `sin(π/2 − x) = cos x`. The primes are chosen
with p ≡ 1 (mod N); N includes 24, and √2, √3 (and √5 when π/5 appears)
are taken from the roots of unity (√2 = ζ8 + 1/ζ8, √3 = ζ12 + 1/ζ12,
√5 = 1 + 2(ζ5 + 1/ζ5)) so that `sin(π/4) = √2/2` and `cos(π/5) = (1 + √5)/4`
hold with the right sign.

**Triangles.** A hypothesis that is a linear relation among angles
(`A + B + C = pi`) fixes one of them from the others, so
`sin 2A + sin 2B + sin 2C = 4 sin A sin B sin C` checks; without the
hypothesis it does not.

**Soundness.** Only what holds for every value is proved:
- a variable used both as an angle and as a number (`sin x = x`) is two
  independent values, so no identity mixing them is proved;
- an angle that is not linear (`sin(x^2)`) takes the values of an arbitrary
  function, through t = tan(A/2), so `sin^2 + cos^2 = 1` holds for it and
  nothing more;
- if the problem also has odd roots, whose primes must avoid p ≡ 1 (mod 3),
  every angle falls back to that arbitrary model.

**Counterexamples.** A variable that appears only inside sin, cos, … can
be any angle. At x = 2·arctan t with t rational, sin x = 2t/(1+t²) and
cos x = (1−t²)/(1+t²), and the sine and cosine of any integer combination
of such angles and of multiples of π/2 stay rational (exact Gaussian
arithmetic). So the exact search refutes a false step with a real point:
`sin 2x = 2 sin x` is wrong at x = π/2, `tan 2x = 2 tan x` at x = 2·arctan 2.
An angle that is also used as a number has no such point, and the step goes
to review.

**Equations on an interval.** From `sin x = s` (or cos, tan) with x
bounded by numbers on both sides (`0 <= x < 2 pi`), a claim
`x = c1 or x = c2 ...` checks when it lists exactly the solutions in the
interval, computed numerically (tactic `numeric`): `x = pi/6 or
x = 5 pi/6` for sin x = 1/2 on [0, 2π). With 4o this settles such "find
all" problems; a listed value that is not a solution is wrong, and a
missing one goes to review.

**All solutions.** With x unbounded, the answer may be families
`x = c + p k` with k an integer the same line declares (`$k in ZZ$`,
"for some integer $k$"; p a rational multiple of π). The families must
give exactly the solutions of `sin x = s` (cos, tan), compared numerically
over [−80, 80], longer than any common period allowed: `x = pi/6 + 2 k pi
or x = 5 pi/6 + 2 k pi` for sin x = 1/2. Every k from −3 to 3 must satisfy
the conditions, so `x = pi/6 + k pi` is wrong; a missing family goes to
review.

**Inequalities.** For each sine and cosine in an inequality the prover knows
−1 ≤ sin A ≤ 1, −1 ≤ cos A ≤ 1 and sin²A + cos²A = 1 (true for every real
A), and exp A > 0. So `2 sin x cos x <= 1` (a square plus the identity),
`sin x + cos x <= 2` and `exp(x) + 1 > 1` check; a false one such as
`sin x + cos x <= 1` is wrong at a half-angle point (x = 2·arctan(1/2),
where sin x = 4/5 and cos x = 3/5).

## 4j. Logarithms

`ln x`, `log x` (natural), `lg x` (base 10), `log_b x` (`log_2 8`,
`log_(a)(b c)`), `exp(x)` and powers (`ln^2 x`) are part of the grammar.

**ln as a homomorphism on monomials.** A positive variable under a
logarithm gets a value ln x of its own at each point, and each prime has a
value ln p. The logarithm of a monomial c·x1^e1·… in such variables, with
c > 0, is e1·ln x1 + … + ln c, ln c being the sum of its primes' values. So
`ln(ab) = ln a + ln b`, `ln(a/b) = ln a − ln b`, `ln(a^3) = 3 ln a`,
`log_2 8 = 3`, `lg 1000 = 3`, `log_a b · log_b a = 1` and
`log_(a^2) b = (log_a b)/2` hold exactly; `log_b x = ln x / ln b`, and base 1
is undefined.

**exp as a homomorphism on sums.** Each variable under exp has a value e^v,
and e one of its own. exp of a combination of variables, logarithms of
positive monomials and integers, with integer weights, is the matching
product: `exp(x + y) = exp(x)·exp(y)`, `exp(ln x) = x`, `exp(2 ln x) = x^2`;
and `ln(exp A) = A`.

**Soundness.** A variable counts as positive only when the hypotheses give
it (`x > 0`): without that, `ln(x^2) = 2 ln x` is false (x = −1) and is not
proved. Any other argument (`ln(x + 1)`, `ln(a + b)`) is a value of an
arbitrary function, so nothing is assumed about it. The variables' own
values are independent of their logarithms, except as the proof's own
equations tie them: an equation with a logarithm or exponential on one
side also gives its inverse, wherever that side is defined. `log_b E = R`
gives `E = b^R`, `ln E = R` gives `E = exp(R)`, `exp(A) = R` gives
`A = ln R`, and `log_b E = log_b F` gives `E = F`. So `log_2 x = 3`, then
`x = 2^3 = 8` checks, and `x = 9` is wrong at x = 8. Inequalities with
logarithms use monotonicity (4q); exp is known to be positive. Exact values: `log_b x` is computed when x is a rational power
of b (`log_4 2 = 1/2`, `log_2 2^n = n`), `ln 1 = 0` and `exp 0 = 1`, so a
false step such as `log_2 8 = 4` is wrong, with the values shown.

## 4k. Closed forms of sums

A step `sum_(i=a)^(n+c) f(i) = F(n)` (or an ellipsis `1 + 3 + ... + (2n-1)
= n^2`, or a product) with n an integer is checked by telescoping, tactic
`telescoping`:

- F(n) − F(n−1) = f(n + c) identically (for a product, F(n) = F(n−1)·f(n+c));
- F at the first n, where the sum has one term, equals f(a);
- the facts give n at least that first value.

That is the induction done once, so sums of squares and cubes, geometric
series, telescoping fractions and products check in one step. A false
closed form is wrong, with a counterexample from exact sums. Following the
olympiad rule, the goal itself stated as a known formula is not a proof and
goes to review; a known formula used on the way is fine. A proof that first
shows the summand's identity counts, though: "Since $1/(k(k+1)) = 1/k -
1/(k+1)$, the sum telescopes: $sum ... = 1 - 1/(n+1)$" checks.

**Identities in a new letter.** A claim in a letter the proof never
introduced is fine when it is an identity, true for every value of that
letter, such as `1/(k(k+1)) = 1/k - 1/(k+1)` (tactic `identity`, "an
identity in k"). Any other claim in an unknown letter is still a parse
error asking for the letter to be introduced.

A proven closed form is then a rewrite rule: a later claim with that very
sum replaced by its closed form is checked again (tactic `rewrite`, citing
the lines), so `1^3 + ... + n^3 = (1 + ... + n)^2` follows from the two
known sums.

## 4l. Geometry by complex numbers

The complex-number method: points are complex numbers, and the judge
checks the algebra. The problem lists its complex variables
(`proof_spec.complex`, e.g. `["a", "b", "c"]`); `conj(z)` (also
`overline(z)`, `bar(z)`) is the conjugate, `i` the imaginary unit, and
`abs(z)` is sqrt(z·conj(z)) for complex z.

- z and conj(z) are independent unknowns, the standard device: an identity
  in them holds for all points exactly when it holds as an identity, so
  the usual random-point tests decide it. conj distributes over sums,
  products and quotients, fixes real numbers and turns i into −i.
- A hypothesis `abs(z) = r` (r a constant) puts z on a circle:
  conj(z) = r²/z. So triangles inscribed in the unit circle work:
  with `abs(a) = abs(b) = abs(c) = 1` and `h = a + b + c`,
  `(h − a)/(b − c) + conj((h − a)/(b − c)) = 0` (AH ⊥ BC) checks, and
  without the circle it does not.
- A point the proof defines (`Let h = a + b + c`) gets its conjugate from
  its definition.
- Geometric facts are written as the identities they stand for: collinear
  A, B, C as `(a − b)/(a − c) = conj((a − b)/(a − c))`, AB ⊥ CD as
  `(a − b)/(c − d) + conj((a − b)/(c − d)) = 0`, |AB| = |CD| as
  `(a − b) conj(a − b) = (c − d) conj(c − d)`.

Primes are chosen with p ≡ 1 (mod 4), so i exists. A false complex step
goes to review (there is no exact complex counterexample yet), and
statements are not read for geometry: a geometry problem needs its setup.
For geometry written with named points (AB, angle ABC), see 4v.

## 4m. Floor, ceil, max and min

- `max(a, b)` and `min(a, b)` are read as `(a + b + |a − b|)/2` and
  `(a + b − |a − b|)/2` (more arguments fold), so everything that knows
  |x| knows them: `max(a, b) >= (a + b)/2`, `max(a, b) + min(a, b) = a + b`
  and `min(a, b) <= max(a, b)` check, and `max(a, b) <= a` is wrong at
  a = 0, b = 1. A bound on a max of three in one step goes to review;
  take two at a time.
- `floor(E)` and `ceil(E)` are integers (`floor(x) in ZZ`), and an
  inequality knows floor(E) ≤ E < floor(E) + 1 and ceil(E) − 1 < E ≤
  ceil(E); over the integers, `ceil(x) - floor(x) < 2` gives
  `ceil(x) - floor(x) <= 1`.
- Values: when E, as the branch knows it, is an integer polynomial plus a
  constant c, floor(E) is that polynomial plus floor(c). So with n = 2k,
  `floor((n + 1)/2) = k`, and `floor(k + 1/2) = k + 1` is wrong at k = 0.
  Of a number, floor and ceil are exact (`floor(-7/2) = -4`). Any other
  floor is a value of its own: `floor(x) + 1 = 1 + floor(x)` checks,
  `floor(x + 1) = floor(x) + 1` goes to review.
- Counterexamples to a claim with floor or ceil try fractions too:
  `floor(x + 1/2) = floor(x)` is wrong at x = 1/2.

An integer written as `2k + 1` in one case may be written as `2k` with
the same k in a sibling case ("Case 1: n is even. Let n = 2k for some
k in ZZ … Case 2: n is odd. Let n = 2k + 1 …").

**Still out of scope:** synthetic geometry (angle chasing, similar
triangles), counting arguments (pigeonhole, double counting, bijections), sums that do not telescope to a closed form in one
step (binomial identities over k with n inside the summand),
existence proved without an explicit witness, trigonometric and
logarithmic equations solved for their unknown, and inequalities with
logarithms or with trigonometric bounds beyond |sin|, |cos| <= 1 and
sin² + cos² = 1.

**Not congruent and "or".** `a nequiv b (mod m)` (also ≢) says a − b is
not a multiple of m; it is checked on residues like a congruence. A
disjunction of congruences, each with its own `(mod m)`, holds when every
residue class satisfies one alternative (`n^2 ≡ 0 (mod 4) or n^2 ≡ 1
(mod 4)`); a class where none holds is a counterexample. Such a
disjunction may also be the goal: it is reached where a checked claim
states the same alternatives, also when that claim follows the cases of
a split. Math joined by
"or" in words is one disjunction only when both sides are relations:
"squares are $0$ or $1$ modulo $4$" stays prose.

## 4n. Congruences modulo a variable; primes

A modulus that is not a number (`mod m`, `mod p`, `n + 1 | ...`) is
decided by algebra, tactic `modulo`:

- `l ≡ r (mod M)` holds when, for integer polynomials, l − r vanishes once
  M is taken to be 0, with each known congruence `a ≡ b (mod M')`, M' a
  multiple of M, used as a = b (divisibility `M | a` is `a ≡ 0`). M needs
  a variable with coefficient ±1, so that l − r = M·Q + … with Q an
  integer polynomial. So `(a + m)^2 ≡ a^2 (mod m)`, `a ≡ b (mod m)` then
  `a^2 ≡ b^2` and `a^k ≡ b^k` (k ≥ 0), `a ≡ b (mod 2m)` then
  `a ≡ b (mod m)`, `m | a` and `m | b` then `m | a + b`, and
  `n + 1 | n^2 - 1` check.
- Equations hold modulo M as well: one that reduces to a number k says
  M | k, so `a b = 6` gives `a | 6`.
- **Polynomials** (a problem not over the integers): `A | B` is
  divisibility of polynomials over the rationals. A needs a variable v to
  the first power with a number as coefficient; B with v set to A's root
  must be 0 where the facts hold. So `x - 1 | x^3 - 1`, `2x + 1 | 4x^2 - 1`
  and, from p(1) = 0, `x - 1 | p(x)` check ("the factor theorem").
- Every term must be an integer: integer variables, +, −, ·, and powers
  whose exponents the facts show nonnegative. The modulus, or a number
  known only modulo it, may not appear in an exponent, a function or a
  denominator.
- A false step is wrong at a small integer point (`n + 1 | n^2 + 1` at
  n = 2); declared primes take prime values only.

**Primes.** `p in PP` (ℙ) declares a prime, an integer ≥ 2, as do "$p$ is a
prime", "Let $p$ be a prime" and "Fie $p$ un număr prim", in the problem
or for a new variable of the proof (the proof cannot make the problem's
own variable prime). `7 in PP` is tested. Modulo a declared prime p the
claim is first rewritten by

- Fermat's little theorem: a^(p + c) ≡ a^(1 + c), and a^(p − 1 + c) ≡ a^c
  when p does not divide a (a fact `p !| a`, or a number smaller in size
  than a known lower bound of p, such as 2 with p > 3);
- Wilson's theorem: (p − 1)! ≡ −1.

The step says which it used. Statements are read for primes too:
"Let $p$ be a prime and $a$ an integer. Prove that $a^p - a$ is divisible
by $p$" gives the hypothesis `p in PP` and the goal `p | a^p - a`.

## 4o. "Find all" problems

A problem may ask for every value of an unknown: `proof_spec.find`
(`["x"]`), with the conditions as hypotheses and no goal. Statements are
read this way too: "Find all real numbers $x$ such that …", "Solve the
equation $2^x = 8$", "Solve in $RR$ …", "Determinați toate numerele reale
$x$ pentru care …", "Rezolvați ecuația …".

- **The answer** is the proof's last claim that sets the unknown to
  numbers: `x = 2`, or `x = 2 or x = 3`. It becomes the goal, so the proof
  must derive it from the conditions: nothing else is a solution. A
  missing value makes that step false (x = 2 alone does not follow from
  (x − 2)(x − 3) = 0).
- **Every value must be a solution.** The judge substitutes each value in
  every condition and decides it exactly (or numerically, well away from
  equality, for signs such as −sqrt(2) > 0). A value that fails makes the
  answer wrong: with x > 0, `x = sqrt(2) or x = -sqrt(2)` is wrong.
- **Systems** (several unknowns, `find: ["x", "y"]`): each unknown's value
  is the last claim that sets it to a number, alone or in a chain
  (`x = 1`, `y = 2 - x = 1`, `x = y = 1`). Every value must be derived,
  and the values are checked in the conditions together: with x + y = 2
  and x − y = 0, `x = 1 and y = 2` is wrong.
- **Answers by cases**: with no answer at the top level of the proof, the
  last top-level case split whose every branch sets every unknown to a
  number gives the solutions, one per branch ("Case 1: x = 2. Then y = 3.
  Case 2: x = 3. Then y = 2."). The split must be exhaustive (its case
  conditions follow from a known disjunction or cover every sign), each
  branch must derive its values, and each tuple is checked; one that
  fails a condition is wrong. One unknown works the same way (|x| = 2 by
  the sign of x gives x = 2 or x = −2).
- **No solution**: a proof that says so ("no (real) solution", "nu are
  soluții", "nu există", "empty set") and has no answer claim must make
  the conditions contradictory at its top level (the goal becomes 0 = 1).
  If the conditions have a solution at a small point, the answer is wrong
  there (x^2 = 1, "no solution": wrong at x = 1).
- A proof that states no answer of this form goes to review.
- The report shows the answer and whether every value was checked.

Exponential equations are inverted like logarithms (4j): `b^E = R` with a
numeric base b > 0, b ≠ 1 gives `E = log_b R`, so `2^x = 8` then `x = 3`
checks and `x = 4` is wrong.

## 4p. Divisors of a number

- `E | c` with c a nonzero integer (up to 10^6, at most 48 positive
  divisors) and E not a number: E is one of ±d for the divisors d of c.
  So `n + 1 | 2` gives `n + 1 = -2 or n + 1 = -1 or n + 1 = 1 or
  n + 1 = 2`, and a list that leaves one out is wrong (n = −2).
- Modulo a variable (4n), a known congruence that reduces to a number k
  says the modulus divides k: from `n + 1 | n^2 + 1` (modulo n + 1,
  n^2 + 1 is 2), `n + 1 | 2` and `n + 1 | 4` check, and `n + 1 | 1` is
  wrong at n = 1.

A disjunction claim that keeps some alternatives of a known disjunction
holds when each one it leaves out contradicts the facts: from the
divisors of 6 with a b = 6 and 0 < a < b, `a = 1 or a = 2` checks (a = 3
gives b = 2 < a), and so does the factor-pair "find all" built on it. A
goal is also met through definitions: `d = 1` with d = gcd(n, n + 1)
states gcd(n, n + 1) = 1.

Together with 4o this settles the usual integer "find all": "Find all
integers n such that n + 1 divides n^2 + 1" with `n + 1 | 2`, then the
four values of n + 1, then `n = -3 or n = -2 or n = 0 or n = 1`, each
checked.

## 4q. Monotone functions; comparisons of numbers

- `ln`, `log_b` (b > 1; b < 1 reverses), `exp`, `sqrt` and `root(k, ·)`
  keep the order of their arguments where they are defined. So
  `ln a < ln b` follows from `0 < a < b` (the smaller argument must be
  positive for ln, nonnegative for sqrt, and the step says so),
  `exp(x) < exp(y)` from `x < y`, and `log_2 x > 0` from `x > 1` (a number
  on one side is read as f of its preimage: 0 = log_2 1). Known facts work
  the other way: `ln a < ln b` gives `a < b`.
- A comparison of numbers alone that exact arithmetic cannot settle
  (`ln 2 < 1`, `pi > 3`) is computed, tactic `numeric`, when the sides are
  apart by more than rounding could explain; `ln 2 > 1` is wrong ("about
  0.693 and 1"). Closer calls go to review.
- Counterexample search evaluates such inequalities numerically at its
  points too, and skips facts about numbers alone and the bounds every
  real number meets (sin x ≤ 1), so a false step after them is still
  wrong.

## 4r. Minimum and maximum

"Find the minimum of E" (`proof_spec.minimize`, or `maximize`, with the
conditions as hypotheses and no goal); statements are read this way too:
"Find the minimum (value) of …", "Find the greatest value of …",
"Determine the maximum of …", "Determinați valoarea minimă a expresiei …",
"Aflați maximul …".

- **The bound**: the proof's last top-level claim that starts with E and
  ends at a number m through `=` and `>=` (`<=` for a maximum), such as
  `x^2 - 2x + 3 = (x - 1)^2 + 2 >= 2`. `E >= m` becomes the goal, so it
  must hold for every value the conditions allow; a false bound is wrong
  at a counterexample.
- **The point of equality**: values set on a line that speaks of equality
  ("with equality for x = 1", "equality when x = y = 1", "egalitate
  pentru …"). They are a choice, not a deduction: the step is a note. The
  judge substitutes them in every condition and in E, which must equal m;
  a point that fails is wrong.
- **No point given**: the bound is proved but it is not yet the minimum.
  The rule `attainment` takes 2 points.
- The report shows the answer (minimum 2) and whether it was attained.

## 4s. gcd and lcm

- `gcd(A, B)` and `lcm(A, B)` of integers are integers (so is a variable
  defined as one, "Let d = gcd(a, b)"); the judge knows gcd(A, B) | A,
  gcd(A, B) | B, A | lcm(A, B), B | lcm(A, B), and that both are ≥ 0.
- A gcd may be the modulus of the algebra in 4n, as an opaque integer:
  with d = gcd(n, n + 1), `d | n` and `d | n + 1` check, then `d | 1`
  (4p), then `d = 1` from d ≥ 0 (an equation that is one alternative of
  a known disjunction holds when every other alternative contradicts the
  facts).
- Equations between gcds use Euclid's algorithm on polynomials:
  gcd(P, Q) = gcd(P, Q mod P) while P has a variable with coefficient ±1
  (Q mod P is Q with that variable solved from P = 0). So
  `gcd(a, b) = gcd(a - b, b)`, `gcd(n, n + 1) = 1`, `gcd(2n + 1, n) = 1`
  and `gcd(n, n + 2) = gcd(n, 2)` check; `gcd(n, n + 2) = 1` is wrong at
  n = 0.

## 4t. The binomial theorem

`sum_(k=0)^n c binom(n, k) X^k Y^(n - k) = c (X + Y)^n` with c, X and Y
free of k, n symbolic (tactic `known`). The sum is matched on its parsed
tree (binom(n, k) is n!/(k! (n − k)!)); a missing power is 1. So
`sum binom(n, k) = 2^n`, `sum binom(n, k) 2^k = 3^n` and the general
expansion check, and `= 3^n` for the first is wrong at n = 1.

When X + Y = 0 the claim also needs n ≥ 1, since 0^0 = 1: with n ≥ 1,
`sum (-1)^k binom(n, k) = (1 - 1)^n = 0` checks; without it the claim is
wrong at n = 0. Generally `0^E = 0` checks when the facts show E ≥ 1.

## 4u. Counting and the pigeonhole principle

Counting is arithmetic the cascade already checks: `binom(n, k)` is
n!/(k! (n − k)!), so `binom(5, 2) = 10`, `5! = 120`,
`binom(n, 2) = n (n − 1)/2` and Pascal's rule check, n symbolic.

**Pigeonhole.** A line that cites the principle ("pigeonhole",
"Dirichlet", "principiul cutiei") with plain math for N objects and k
boxes and a box with at least m is rewritten to the claim
`N > k (m − 1)`, checked like any inequality from the facts (so N, k and
m may be expressions: `k n + 1` balls in `n` boxes give `k + 1`).

- k is the number followed by a box word: boxes, holes, remainders,
  residues, classes, colors, values, groups, parts, regions, squares,
  pairs, subsets (Romanian: cutii, resturi, clase, culori, valori, …),
  possibly after "possible"/"distinct". The other number is N.
- m is the number after "at least" ("cel putin"), else "two"/"same"
  (2), "three" (3), "four" (4).
- A line whose math is a relation is not rewritten: "since $n + 1 > n$,
  by pigeonhole ..." checks `n + 1 > n` as written.

So "$n + 1$ numbers have $n$ possible remainders, so two share one"
checks, and "$10$ socks in $3$ colors, at least $5$ of one color" is wrong
(10 > 3 · 4 is false).

## 4v. Synthetic geometry

A problem with `proof_spec.geometry` set (the admin switch "Synthetic
geometry") is about points of the plane: every single capital letter is a
point. The math is rewritten before parsing:

| written | means |
| --- | --- |
| `AB` | the length of segment AB, `dist(A, B)` |
| `angle ABC`, `∠ABC` | the angle at B, in radians from 0 to π (`60°` is π/3) |
| `AB ⊥ CD` (`perp`) | `perp(A, B, C, D) = 0`, the cosine of the angle between the lines |
| `AB ∥ CD` (`parallel`) | `para(A, B, C, D) = 0`, its sine |
| `triangle ABC ~ triangle DEF` (`∼`) | `similar(A, B, C, D, E, F) = 0` |
| `triangle ABC ≅ triangle DEF` | `congruent(A, B, C, D, E, F) = 0` |

The constructions are functions of points: `midpoint(A, B)`,
`centroid`, `circumcenter`, `orthocenter`, `incenter` (of three points),
`foot(P, A, B)` (the foot of the perpendicular from P to AB),
`reflect(P, A, B)` (across line AB), `intersect(A, B, C, D)` (of lines AB
and CD). `area(A, B, C)`, `collinear(A, B, C)` and `concyclic(A, B, C, D)`
(both `= 0` when they hold) complete the set. Points add, subtract and
scale (`M = (B + C)/2`); a real variable is a number (`D = B + t (C - B)`
with `0 < t < 1` puts D inside segment BC).

**How a step is checked.** When the algebra cannot settle a claim that
mentions points, the judge samples configurations: random coordinates,
pulled onto the facts known so far (hypotheses, definitions such as
`Let $H = orthocenter(A, B, C)$`, earlier steps) by Newton's method, then
kept if every inequality among the facts holds. The claim is checked in
16 such configurations (tactic `numeric`):

- true in all: the step checks ("true in every configuration sampled from
  the facts");
- false in one: the step is wrong, with that configuration as the
  counterexample (coordinates of each point);
- fewer than 4 configurations, or the claim undefined in one (an angle
  at a point that coincides with another): review.

**Degenerate configurations.** "D on AB, E on AC, DE ∥ BC" also holds with
A, B, C on one line, where AD/AB = AE/AC fails. A coincidence of two
points, or three points on a line, that holds in some sampled
configurations but not all is such a degenerate branch, and those
configurations are dropped. What the facts force (a midpoint on its
segment) holds in every configuration and stays.

Undirected angles mean the facts must pin down the picture: the opposite
angles of a cyclic quadrilateral sum to π only when it is convex, so
`concyclic(A, B, C, D) = 0` alone makes that claim wrong, as it should.
The check is numerical: exact proofs of geometry steps are the
complex-number method of 4l.

## 4w. Cancelling, Vieta, and multiplied facts

- **Cancelling what is nonzero.** An equation divided by an expression the
  facts say is nonzero checks even when the equation does not show it as a
  factor: from `a(x^2 - y^2) + b(x - y) = 0` and `x != y`,
  `a(x + y) + b = 0` (tactic `divide`).
- **Distinct roots.** Equations that are the same equation in two letters
  known to differ, `P(x) = 0`, `P(y) = 0` with `x != y`, give
  `(P(x) - P(y))/(x - y) = 0`; with a third root the same again. So "by
  Vieta, $x + y = 5$ and $x y = 6$" checks for two distinct roots of
  `t^2 - 5t + 6`, and the three relations for three distinct roots of a
  cubic. Without `x != y` the roots may coincide and nothing follows.
- **Facts times a variable.** When no constant combination of the facts
  gives an equation, the facts may also be multiplied by a variable:
  `xy - 6 = x(x + y - 5) - (x^2 - 5x + 6)` (tactic `combination`, checked
  at more points than there are columns, like every combination).

- **Known values of subexpressions.** A fact `E = c` with E compound
  (`x + 1/x = 3`) is put in for E wherever E appears in another equation,
  so `x^3 + 1/x^3 = (x + 1/x)^3 - 3(x + 1/x)` becomes `x^3 + 1/x^3 = 27 - 9`
  and the step `x^3 + 1/x^3 = 27 - 9 = 18` checks. `E = 0` is used as it
  is.
- **Exact fallbacks.** An equation the field evaluation cannot settle is
  compared as two exact rational functions, where roots of constants
  simplify (`2 sqrt(a/b * b/a) = 2`), and an equation of numbers is
  evaluated exactly (`gcd(5, 6) = 1`).
- **Refuted by the facts.** When no counterexample is found, an equation
  whose two sides the facts force to differ by a nonzero constant is wrong
  ("false: the facts make the two sides differ by a nonzero constant").
  That catches `xy = -1` for the roots of `t^2 - 4t + 1`, which are
  irrational and so have no small rational counterexample. Facts that give
  `1 = 0` refute nothing. Last, an equation whose sides the facts order
  strictly is wrong too ("false: the facts give the left side < the right
  side"): `sqrt(8) = 3 sqrt(2)`, since `2 sqrt(2) < 3 sqrt(2)`.

## 4x. Linear recurrences and closed forms

A recurrence is a hypothesis for all m, `a_(m+k) = G(a_(m+k-1), ..., a_m)`
(`forall: ["m"]`, `functions: ["a"]`), with initial values `a_0 = ...`
among the hypotheses.

- **A closed form** `a_n = F(n)` checks when F satisfies the recurrence
  identically and gives the first k initial values (tactic `induction`):
  the induction, done once. A wrong closed form is refuted at the first
  index where it differs from the sequence, computed exactly from the
  recurrence ("false at n = 0: the sequence is 2 there, the formula 3").
- **The characteristic-equation method.** A line naming the characteristic
  equation or the general solution introduces its new letters (t, A, B).
  The characteristic equation and its roots are notes. A general solution
  `a_n = A + B 2^n` checks when it satisfies the recurrence for every value
  of the constants, and then holds, together with its values at the initial
  indices (`A + B = 2`, `A + 2B = 3`), so the constants and the closed form
  follow as ordinary steps. A form that does not satisfy the recurrence is
  wrong.
- As for sums, the goal stated with nothing shown goes to review.

## 4y. The benchmark of solutions

`engine-cpp/tests/corpus.txt` holds olympiad-style problems with full
solutions written as students write them, each with the verdict the judge
must give, and `tests/test_corpus.cpp` runs them with the unit tests (so on
every build and in CI). The runner prints a summary such as

```
corpus   71 solutions: 71 as expected, 71 settled by the judge (halmos 55, ...)
```

- Correct solutions expect `halmos`; solutions with a planted mistake
  expect `wrong_answer`, or `partial` when the next step holds without the
  mistake (a slip the proof does not need, section 6); a step that divides by
  something that can be zero expects `domain_error`.
- `review` marks a known gap: right, but not checked yet. When a gap
  closes, the entry fails until it is updated, so the file is also the list
  of what is left.
- Known limits are written next to their entries, for example two cases
  on one line ("If n is even, ...; if n is odd, ...": only the first `if`
  opens a case).

New checks should come with entries here: the corpus is the measure of how
much of a real solution the judge settles on its own.

## 4z. Reading proofs written in words

The first step of issue #35: the parser reads more of the usual wording,
with no model. Each phrase below becomes ordinary claims or structure, so
the checker decides them as always.

- **Induction without labels.** Inside an induction ("We use induction on
  $n$"), a line starting "For $n = 1$ ..." is the base case and a line
  starting "Assume ..." the inductive step, whose claim is the hypothesis.
  "..., which completes the induction" after the step's math closes the
  induction once the line is read.
- **New letters by equation.** "If $n$ is even, then $n = 2k$" introduces k
  like "Write $n = 2k$" (also after "write", "writing", "scriem"): the
  facts must give n ≡ 0 (mod 2).
- **Values that work.** "$x = 2$ and $x = 3$ work" ("satisfy", "is a
  solution", "verifică") puts each value into the hypotheses: a value that
  fails them is wrong, and nothing is added to the facts.
- **Restated facts.** "Since $p$ does not divide $a$" restates a hypothesis
  and checks as one (tactic `fact`).
- **Pigeonhole in words.** A number after "modulo" ("$4$ possible remainders
  modulo $4$") is a modulus, not a count of objects or boxes.
- **Operations are deductions.** "Taking square roots, ..." derives; only
  "taking $x = 2$" (math right after the verb) assumes.
- **WLOG** is accepted when the problem is symmetric up to rewriting:
  `max(a, b) >= (a + b)/2` is symmetric in a and b though `|a − b|` and
  `|b − a|` differ as text.

- **Remainders in words**, in English and Romanian, become congruences:
  "$n^2$ leaves remainder $1$ when divided by $8$" and "$n^2$ dă restul $1$
  la împărțirea cu $8$" read `(n^2) equiv 1 (mod 8)`; "the remainder of $n$
  modulo $8$ is $1$, $3$, $5$ or $7$" and "restul împărțirii lui $n$ la $8$
  este $1$, $3$, $5$ sau $7$" read `(n) equiv 1, 3, 5, 7 (mod 8)`. The
  residues must be numbers. Math that is the object of "of" or "lui" ("the
  square of $n$ leaves ...", "pătratul lui $n$ dă ...") is never read this
  way, since the remainder would be that of the square.
- **"In each case" after a list.** "În fiecare caz ..." / "In each case ..."
  right after a list of residues or an "or" refers to those cases: it closes
  nothing, and the claim after it is checked like any other. With no such
  list before it, it is still an error.
- **Romanian forms**: "fiind" / "being" as a copula ("$n$ fiind impar"),
  the genitive "conform principiului cutiei", and "la împărțirea cu $4$" as
  a modulus in a pigeonhole sentence.

The issue's ten problems, each correct, with a gap and with a false step,
are in the benchmark (4y, the "worded proofs" section), and again in
Romanian (the "Romanian proofs" section: 28 solutions, plus everyday
phrasings such as labelled cases, a system, a functional equation and the
AM-GM inequality, 41 in all). Every one gets the
verdict written there; the comments say why where it is not the obvious
one, and a known limit is marked: a false step whose refutation needs a
fact the proof never states (inside a contradiction block the facts
already conflict, so such a step stays in review rather than risk calling
a right step wrong).

- **Two cases on one line.** "If $n$ is even, ...; if $n$ is odd, ..."
  opens a case at each "if" (also "otherwise", "dacă", "altfel", and
  "and if", "iar dacă", "but if") that follows a ";" or ",". In "If A, B"
  with no "then" on the line, B is what follows from A, not a second
  condition.

## 4za. Minimal counterexample

```
Suppose not, and let $n$ be the smallest index with $a_n != 2^n - 1$.
Since $a_1 = 1 = 2^1 - 1$, we have $n >= 2$.
By minimality $a_(n - 1) = 2^(n - 1) - 1$.
Then $a_n = 2 a_(n - 1) + 1 = 2^n - 1$, a contradiction.
```

A contradiction block whose line says "smallest", "the least", "minimal"
or "cel mai mic" with a single name in math (`$n$`) is a minimal
counterexample on n. "Let $n$ be the smallest counterexample" (also
"fails", "contraexemplu", ...) opens the block on its own; a line that only
names n assumes the contrary of the goal, as "Assume the contrary" does.

It counts only when n is an integer, the goal is about n, and the block
assumes exactly that the goal fails at n. Then, inside the block:

- **By minimality.** For a value e at which a claim on the line shows the
  goal (`a_(n - 1)`, `2^(n - 1)`), the goal at e becomes a fact when the
  judge proves e < n, e is an integer, and every condition of the problem
  on n holds at e (`n - 1 >= 1`). "By minimality $a_(n + 1) = ...$" gets
  nothing (n + 1 is larger), and neither does n - 1 before n >= 2 is shown.
- **Base values.** A claim `n >= c` (or `n > c`) holds when the problem
  gives n >= lo and the goal holds at lo, ..., c - 1, since n is a
  counterexample: "since $a_1 = 1 = 2^1 - 1$, $n >= 2$".

The step's reason says what was used ("by minimality a(n - 1) = 2^(n - 1)
- 1, since n - 1 < n"; "the goal holds at n = 1, and n is a
counterexample"). The block's contradiction then proves the goal, as
in 4e: it is strong induction, written the other way round. The benchmark
has a recurrence, an inequality (2^n >= n + 1) and a Romanian version
correct, and two misuses (no base value; upward) that stay in review. Goals
that are not one statement about n ("every n >= 2 has a prime divisor")
cannot be written yet, so that proof stays in review.

## 4zb. Primes that exist

A goal `exists p in PP: p | n` asks for a prime. It is proved in one of two
ways.

**A named prime.** "Take $p = 7$. Then $p | 91$." The value must be shown
prime: a number is tested, an expression must be proved prime. With
p = 91 the property holds but 91 is not prime, so the goal is not reached;
with p = 3 the property is wrong. A definition's value is put in wherever
p is a modulus ("$p | 91$" with p = 7 is 7 | 91) and when the goal is
compared ("$7 | 91$" states the goal for p = 7).

**A described prime.** Some primes cannot be computed, only described:

```
Let $p$ be the smallest divisor of $n$ greater than $1$.
Suppose $p$ is not prime.
Then $p = a b$ with $1 < a < p$.
So $a | n$, which contradicts the minimality of $p$.
Hence $p$ is prime and $p | n$.
```

- **The description.** "Let $p$ be the smallest divisor of $n$ greater
  than $1$" (also "least divisor", "smallest factor", "cel mai mic divizor
  al lui") gives p | n and p > 1, and p exists when the judge proves n > 1
  (n is then such a divisor); otherwise the step goes to review.
- **Minimality.** A claim about d | n with 1 < d < p shown gets the fact
  that d does not divide n ("by the minimality of p, a does not divide n").
- **Not prime.** In a branch where p >= 2 is not prime, "$p = a b$" with new
  a, b introduces integers with 1 < a, b < p, and each p | X known there
  gives a | X and b | X.
- **Prime.** "p is prime" for a described p is a claim, not a
  declaration: it holds when proved (here by the contradiction) and goes
  to review otherwise, since the smallest divisor is prime only by an
  argument.
- **The witness.** A described p counts as the witness once it is shown
  prime at the root: `"witnesses": "p (the smallest divisor of n greater
  than 1)"`.

Two parser changes help such proofs. "Suppose …" (also "assume",
"presupunem") opens a contradiction block when a later line states the
contradiction and the supposition says something to refute (a relation or
a property such as "is not prime", not a bare name). Romanian puts the
negation first: "$p$ nu este prim" reads `p notin PP`. A congruence next
to its negation, also modulo a variable, is a contradiction.

The benchmark has both proofs (English and Romanian), the version without
the primality argument (review), one where n may be 1 (review), and named
witnesses (7, then 91 and 3). The minimal-counterexample proof that argues
about "n has no prime divisor" is section 4zc.

## 4zc. "No prime divisor"

```
Suppose some $n >= 2$ has no prime divisor and take the smallest such $n$.
Then $n$ is not prime, so $n = a b$ with $1 < a < n$.
By minimality $a$ has a prime divisor $p$, and $p$ divides $n$, a contradiction.
```

The goal `exists p in PP: p | n` proved by a minimal counterexample. "$n$
has no prime divisor" (also "has no prime factor", "nu are niciun divizor
prim") as the assumption of a contradiction block is kept as such, beside
any condition on the same math (`n >= 2`). Inside the block:

- **n is not prime**: a prime divides itself ("n has no prime divisor, and
  a prime divides itself"); with n >= 2, "$n = a b$" then gives new
  integers (4zb).
- **By minimality**, "$a$ has a prime divisor $p$" (also "are un divizor
  prim") reads p | a with p a new prime, when the block is minimal on n
  and the judge proves a < n and the problem's conditions on n at a.
  "By minimality $n$ has a prime divisor" gets nothing.
- **The contradiction** is a prime p with p | n (or n shown prime).

The block then proves "n has a prime divisor", which is the goal: it is
reached with no witness to name (`"witnesses": "by contradiction"`). The
block never concludes the negation of its side condition (n < 2). Without
p | n the contradiction is not shown, and the proof stays in review.

"Are" is English "are" and Romanian "has": a prime property is not read
from "is a prime factor of", "are un divizor prim".

## 5. Problem setup

New fields on proof problems, set under **Checking** on the problem's admin
page (or through the admin API):

| Field | Example | Meaning |
|---|---|---|
| `proof_spec.variables` | `["x"]` | Free variables the proof may use. Empty: those of the hypotheses and goal. Others need `Let …` |
| `proof_spec.hypotheses` | `["x^2 - 5x + 6 = 0"]` | Facts given by the problem. May use instance parameters, which are constants everywhere |
| `proof_spec.goal` | `"x = 2 or x = 3"` | An equation, a disjunction of equations, a congruence or divisibility claim (`"6 | n^3 - n"`), an inequality (`"a^2 + b^2 >= 2ab"`), `A != B`, or a membership (`"sqrt(2) notin QQ"`) |
| `proof_spec.domain` | `"integer"` | `integer`: every problem variable is an integer (number theory). Default `real` |
| `proof_spec.max_terms` | 4 | Inequalities: most products or squares in one step's certificate (section 4c). 0 = no limit |
| `proof_spec.functions` | `["f"]` | Functions and sequences the problem uses, as single letters: `f(x)`, `a_n` (section 4d) |
| `proof_spec.forall` | `["x", "y"]` | Variables the hypotheses hold for every value of (section 4f) |
| `proof_spec.forall_where` | `["x != 0"]` | Conditions on those variables; a substitution must satisfy them |
| `proof_spec.complex` | `["a", "b", "c"]` | Complex numbers (points), for the complex-number method (section 4l) |
| `proof_spec.minimize`, `proof_spec.maximize` | `"x^2 - 2x + 3"` | "Find the minimum (maximum) of E": the bound and its point of equality are checked (section 4r) |
| `proof_spec.find` | `["x"]` | "Find all" problems: the unknown; the goal is left empty and the proof's answer is checked both ways (section 4o) |
| `proof_scoring` | `milestones` / `strict` | See section 6 |
| `proof_max_step` | 40 | Step-size limit (section 4) |

### Reading the goal from the statement

A proof problem without `proof_spec` is checked against the claim its
statement asks for, when the judge can read it (`engine-cpp/src/
proof_infer.cpp`, `halmosd infer-spec < STATEMENT`). Otherwise the proof goes
to a person, as before.

| Statement | Reading |
|---|---|
| Prove that $sqrt(2)$ is irrational. | goal `(sqrt(2)) notin QQ` |
| Let $a, b, c$ be positive real numbers such that $abc = 1$. Prove that $a + b + c >= 3$. | hypotheses `abc = 1`, `a > 0`, `b > 0`, `c > 0`; goal `a + b + c >= 3` |
| Fie $a, b, c > 0$ cu $abc = 1$. Arătați că $a + b + c >= 3$. | the same |
| Prove that for every positive integer $n$, $1 + 2 + ... + n = n(n+1)/2$. | hypothesis `n >= 1`, integer domain |
| Prove that if $x > 0$, then $x + 1/x >= 2$. | hypothesis `x > 0` |
| Show that $n^3 - n$ is divisible by $6$ for every integer $n$. | goal `(6) \| (n^3 - n)`, integer domain |
| Prove that there exist integers $a, b$ such that $a^2 + b^2 = 5$. | goal `exists a, b in ZZ: a^2 + b^2 = 5` (section 4h) |

The rules:
- The statement asks for exactly one claim, after one of "prove that",
  "show that", "aratati ca", "demonstrati ca" (and their variants). Math
  after "for", "where", "with", "for all" and the like, and an "if …, then"
  part, are conditions: hypotheses, not the goal.
- Math before the claim is hypotheses. Sentences after it may only declare
  variables ("Here $x$ is real"); a fact there (a hint) stops the reading.
- "positive", "nonnegative", "nonzero", "natural" give each variable the
  sentence declares `> 0` (`>= 1` for integers), `>= 0` or `!= 0`.
  Variables called integers or naturals are integers: the integer domain
  when every variable is one, otherwise `n in ZZ` / `n in NN` hypotheses.
  A sentence that declares both integers and reals is not read. A claim
  about divisibility with no variable called real is over the integers.
- "there exist(s)", "there is", "există" right after "prove that" make an
  existence goal: the numbers named before "such that" (with their kind)
  and the one property after it.
- Not read, and so graded by a person: statements with several parts,
  "find", "determine", "compute", other existence statements, uniqueness,
  "infinitely many",
  primes, functions, sequences, polynomials, geometry, sets, limits,
  extrema, and math using max, min, floor and the like (trigonometric and
  logarithmic statements are read, sections 4i and 4j).

The report carries the reading as `spec_from_statement` (goal, hypotheses,
domain), and the submission page shows it above the lines. A setup made on
the admin page always wins over the reading.

**Milestones** reuse `problem_checkpoints`: on proof problems `master_expr`
holds an equation, a congruence or an inequality and `points` its value. Contestants do not see them, and
they cannot be submitted as checkpoints. A milestone is reached by a
verified **derived** step that states it, compared as written. One side may
be a nonzero constant multiple of the other in zero form, or both sides
agree as functions; either way term order and sides don't matter.
Restatements earn nothing.

Avoid milestones that are a hypothesis rearranged: anyone who derives the
hypothesis again in one step reaches them. Milestones are checked per
contestant instance.

## 6. Verdicts and scoring

The goal is **reached** when the proof itself states it: a verified step
(not a hypothesis) whose equation matches the goal or one of its disjuncts.
Alternatively, every branch of an exhaustive split states it. It is not
enough that the engine could derive the goal from what was written.

Grading follows the conventions of the Romanian national olympiad (ONM):
points come from the marking scheme (barem, here the milestones), a step
that rests on an error earns nothing, a part of the proof that does not
rest on it keeps its credit, and a correct proof loses points only for
what the grading rules name.

| Outcome | Verdict code | Score under `milestones` | Score under `strict` |
|---|---|---|---|
| Every step sound, goal reached | `halmos` | 7 | 7 |
| Goal reached soundly, with deductions under the grading rules (below) | `partial` | 7 minus the deductions, at least the milestones | the same, but a wrong step scores 0 |
| Every step sound, goal not reached | `unproven_goal`; `partial` if milestones were reached | milestones reached | milestones reached |
| A wrong step, and the goal needs it (or is not reached) | `wrong_answer`; `partial` if it keeps points | sound milestones | 0 |
| The same with a division by a possible zero | `domain_error`; `partial` if it keeps points | sound milestones | 0 |
| A syntax error or unknown variable | `parse_error`; `partial` if it keeps points | milestones before it | 0 |
| A step sent to review | no verdict: status `review` | decided by the reviewer | decided by the reviewer |

### Cascade: what rests on a wrong step

A wrong step does not end the check. What it states becomes a **tainted**
fact, and every later step is checked twice when tainted facts are in
scope: once as usual, and once with them set aside. A step that passes only
with them is `invalid` ("rests on line 3, which does not hold (wrong or
circular), so it does not count"); its statements are tainted in turn, so
the taint follows every chain of reasoning built on the error. A step that
passes without them, within the same step-size limits, keeps its status and
its credit. Identities and rational forms need no facts, so they never
depend on anything.

- A step that follows from the tainted facts alone carries the error over:
  it is `invalid`, not a second error. A step that is false on its own (a
  counterexample from the sound facts) and does not follow from the error
  is `wrong` in its own right.
- Independent means derivable from the sound facts the way a step of the
  proof would be: within the step limits and without a gap. "$9 | n$
  (false), hence $3 | n$" is invalid even though Euclid's lemma could give
  $3 | n$ from $3 | n^2$: the proof never takes that route.
- Only a statement the judge proves true can be a `gap`. A false one is
  `wrong` (with a counterexample) and cascades like any error.

- A contradiction found while tainted facts are in scope does not make
  later claims hold vacuously once those facts are set aside.
- A contradiction block or an induction with a tainted fact among its own
  steps proves nothing: its conclusion is `invalid`.
- The goal counts only when sound steps state it.
- Milestones count from sound steps anywhere in the proof, not only before
  the first problem.
- After a step sent to review, the check goes on and treats it as accepted,
  so the reviewer also sees later errors. A syntax error still stops it.

### Grading rules

The judge carries one set of grading rules, written after how olympiad
juries mark a proof (the ONM barem conventions, and the IMO's practice of
marking the argument, not the presentation). They apply to every problem;
there is nothing to configure per problem beyond strict scoring. The rules
live in `engine-cpp/src/rules.cpp`, `halmosd rules` prints them as JSON, and
every report names the version it used (`"rules": "olympiad/1"`).

| Rule (`id`) | Action | When it applies |
|---|---|---|
| `barem` | score | An incomplete proof scores the milestones its sound steps reach, at most 6 |
| `complete` | score | A proof whose sound steps state the goal scores 7, less the deductions below, never less than its milestones |
| `strict` | score | On a problem marked strict, any wrong step scores 0 |
| `wrong_needed` | invalidate | A false step invalidates every later step that needs it (the cascade above) |
| `independent` | accept | Steps that hold without the wrong one keep their status and points |
| `circular` | invalidate | Assuming the goal, or using it as known: steps that need it do not count; an announcement nothing uses costs nothing |
| `slip` | −1 each, at most 2 | A false step nothing on the way to the goal needs, in a proof that still reaches it |
| `division_slip` | −1 each, at most 2 with slips | Dividing by a possible zero where the goal does not need the result |
| `lemma_gap` | −2, once per lemma | "$a^2$ is even, so $a$ is even" with no reason: Euclid's lemma (section 4b) |
| `missing_base_case` | −1 | The inductive step is right and the base case is true, but the proof never checks it |
| `attainment` | −2, once | A minimum or maximum whose bound is proved but whose point of equality is never given |
| `unexplained_inequality` | −1 each, at most 2 | A true inequality step whose certificate needs more products or squares than allowed, with no named inequality. The goal itself in one such step is not a proof and goes to review |
| `wlog` | accept | Assuming an order of variables ($a >= b$, $a >= b >= c$) when swapping each adjacent pair maps the hypotheses and the goal to themselves; otherwise it is an assumption the problem does not give |
| `named_result` | accept | "By AM-GM" allows a step twice as large; "since 2 is prime" or "by Euclid's lemma" justifies passing a divisibility to the base |
| `irrelevant` | accept | Correct statements the proof does not need cost nothing |
| `appeal` | accept | A reviewer may accept a flagged line: a step in review counts as verified, a gap loses its deduction |
| `unverified` | review | A step no tactic verifies and no counterexample refutes |
| `step_too_large` | review | A true identity that rewrites more than the problem's step limit at once |
| `unsupported_assumption` | review | Assuming something that does not follow and is not a symmetric order |
| `contradiction_not_shown` | review | A contradiction block whose facts do not visibly conflict |
| `incomplete_cases` | review | A case split that leaves values out |

A **gap** is not an **error**, as at the olympiad. A `gap` step states
something true without its reason: the jury takes points for the missing
reason, and the rest of the proof may build on it, so nothing after it is
invalidated (its reason says so: "A gap, not an error: later steps may use
it (-2 points)"). An error (`wrong`, `circular`) is false or unfounded, and
the cascade removes everything that rests on it. In submission 141, lines
12 and 17 are gaps; lines 14 to 21 build on them and stay verified.

The report lists the deductions with the rule that made each:
`"deductions": [{"line": 12, "kind": "lemma_gap", "title": "A known lemma used without its reason", "points": 2}]`.
The score is 7 minus the deductions, never below the milestone points the
proof shows, and never below 0. Submission 141 (√2 irrational, with "so $a$
must also be even" and no reason) scores 5.

Milestone points are capped at 6, so only a complete proof scores 7. The
existing rule (`halmos` = 7, `partial` = 1–6, everything else 0) is
unchanged.

Judged proofs keep the report in `verdicts.details`; proofs in review keep it
in the new `proof_reports` table. `GET /api/v1/submissions/{id}` returns
either as `details`:

For the three-line proof "Atunci $(x - 2)(x - 3) = 0$. / Cazul 1: $x - 2 = 0$,
deci $x = 2$. / Cazul 2: $x - 3 = 0$, deci $x = 4$." (verdict `partial`, 3
points: the goal is never stated, so only the milestone counts):

```json
{
  "engine": "proof/1",
  "scoring": "milestones",
  "steps": [
    {"line": 1, "col": 9, "math": "(x - 2)(x - 3) = 0", "status": "ok",
     "tactic": "rewrite", "from": [0], "size": 7},
    {"line": 2, "col": 11, "math": "x - 2 = 0", "status": "case"},
    {"line": 2, "col": 29, "math": "x = 2", "status": "ok",
     "tactic": "rewrite", "from": [2], "size": 2},
    {"line": 3, "col": 11, "math": "x - 3 = 0", "status": "case"},
    {"line": 3, "col": 29, "math": "x = 4", "status": "wrong",
     "witness": {"x": "3"}, "lhs": "3", "rhs": "4"}
  ],
  "first_issue": {"line": 3, "kind": "wrong"},
  "milestones": [{"ordinal": 1, "line": 2, "points": 3}],
  "deductions": [],
  "rules": "olympiad/1",
  "goal": {"reached": false},
  "evaluations": 3758
}
```

### Review

The admin panel's **Review** section lists proofs with status `review`,
oldest first. A reviewer (setter or admin) opens one and sees the proof (or
its photos) and the engine's per-line report, with flagged lines highlighted
and the milestones found so far. They then either:

- **accept flagged lines**: the judge re-checks the proof, treating steps on
  those lines as verified (tactic `accepted`), or
- **grade directly**: a verdict and score, with an optional note to the
  contestant. The judge still writes its report, and the grade replaces its
  verdict.

Each decision is a row in `proof_reviews` (`POST /api/v1/admin/reviews/{id}`).
Accepted lines accumulate. The judge applies the latest decision on every
later attempt, so a rejudge keeps a reviewer's grade, and verdicts are still
written only by the judge. The report then carries
`"review": {"by", "verdict", "score", "note"}`, which the submission page
shows. Admins can rejudge single submissions, a selection, or every
submission of a problem, for example after fixing its proof spec.

**Hints.** A proof sent to review carries `hints` in its report, worked out
by the judge with no model, and the review page shows them in a
**Suggestions** panel:

- per line to review, the rule it most likely falls under and what to do:
  a true step that only rewrites too much at once (`step_too_large`:
  suggest accepting), an assumption the problem does not give
  (`unsupported_assumption`: suggest rejecting), a contradiction not shown,
  cases that miss values, a step nothing decides (`unverified`: read it),
  or a reading of the optional model it could not confirm (`reader_doubt`,
  docs/proof-reader.md);
- what the judge gives if the reviewer **accepts** those lines
  (`if_accepted`, the same as ticking them) and if they **reject** them
  (`if_rejected`: the steps count as wrong, so what needs them falls too,
  `ProofCheckIn::rejected_lines`).

Each outcome is one button ("Accept lines 3, 5 → HALMOS 7/7", "Reject →
partial 4/7"); rejecting records that grade with a note naming the lines.
Nothing changes until the reviewer chooses.

## 7. Worked example

Problem: hypothesis `x^2 - 5x + 6 = 0`, goal `x = 2 or x = 3`, milestone 1
`x = 2` (finding one root) worth 3 points, scoring `milestones`.

```
Fie $x$ cu $x^2 - 5x + 6 = 0$.                  ASSUME: declaration; restated hypothesis (rewrite)
Atunci $(x - 2)(x - 3) = 0$.                    DERIVE: rewrite of the hypothesis
Cazul 1: $x - 2 = 0$, deci $x = 2$.             CASE; DERIVE: rewrite; milestone 1 (3 pts)
Cazul 2: $x - 3 = 0$, deci $x = 3$.             CASE; DERIVE: rewrite
În ambele cazuri $x = 2$ sau $x = 3$.           CLOSE; DERIVE: zero product; states the goal
```

Verdict `halmos`, 7 points.

If line 4 instead said `deci $x = 4$`, the counterexample search finds
`x = 3`: it satisfies the branch fact `x - 3 = 0` and gives `3 ≠ 4`. The
verdict is Wrong Answer on line 4, stored as `partial` with 3 points
(milestone 1, line 3) because the problem uses `milestones`. Under `strict`
it would be `wrong_answer` with 0 points.

Try it without a database:

```bash
printf '%s\n' 'Atunci $(x - 2)(x - 3) = 0$.' 'Deci $x = 2$ sau $x = 3$.' \
  | halmosd check-proof '{"hypotheses":["x^2 - 5x + 6 = 0"],"goal":"x = 2 or x = 3"}'
```

## 8. Where it lives

| Piece | Location |
|---|---|
| Grammar: relations, chains, `frac`, `or` | `engine-cpp/src/expr.{h,cpp}`; `frac`, `dot`, `times` mirrored in `frontend/src/mathexpr.ts` |
| Lexer and proof graph | `engine-cpp/src/proof_parse.{h,cpp}` |
| Cascade, counterexamples, step size, scoring | `engine-cpp/src/proof_check.{h,cpp}`, reusing `equiv`, `field`, `ted` |
| Inequalities: exact polynomials and LP | `engine-cpp/src/poly.{h,cpp}`, `lp.{h,cpp}`, `rat.h` |
| Roots, functions, sums, ellipses, memberships | `engine-cpp/src/expr.{h,cpp}` (grammar, F_p values, exact values) |
| Contradiction blocks, induction, universal hypotheses, rational forms | `engine-cpp/src/proof_parse.cpp` (blocks), `proof_check.cpp` (checks) |
| Second prime | `field.h` (`P2`); `expr_eval_mod` evaluates in any prime field |
| Judge dispatch | `judge.cpp`: `SUB_PROOF` → `judge_proof`; `db.cpp` loads the proof spec and milestones and records reviews |
| Schema | migration `003_proof_engine.sql`: verdict codes `unproven_goal`, `domain_error`; status `review`; `problems.proof_spec`, `proof_scoring`, `proof_max_step`; table `proof_reports` |
| API | proof fields on admin problem endpoints; typed proofs on problems with a spec are queued for the judge, others go straight to `review`; contestants see `auto_checked` but not milestones |
| UI | `pages/admin/`: problem editor with proof setup and milestones, Review queue and review screen; `components/ProofReport.tsx` on the submission page; a format guide with EN and RO examples next to the proof box |

## 9. Delivery plan

1. **Parse** (done). Grammar extensions, lexer, chain unrolling, proof graph,
   `halmosd parse-proof`.
2. **Judge** (done). Cascade, second prime, counterexample search, step size,
   verdicts and scoring policies, migration 003, proof claiming,
   `halmosd check-proof`.
3. **Product** (done). Admin proof setup and milestones, per-line report,
   Review queue with accept and grade (migration 004), format guide.
   Browser tests.

Each step is one pull request and ships with tests.
