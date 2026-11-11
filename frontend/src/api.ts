// Typed client for the halmos.gg API (backend/internal/api). Requests are
// same-origin, so the HttpOnly session cookie travels automatically.

export class ApiError extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    message: string,
  ) {
    super(message);
  }
}

async function request<T>(
  method: string,
  path: string,
  body?: unknown,
): Promise<T> {
  // FormData (proof photos) goes as multipart; the browser sets the boundary.
  const isForm = body instanceof FormData;
  const res = await fetch(`/api/v1${path}`, {
    method,
    headers:
      body === undefined || isForm
        ? {}
        : { "Content-Type": "application/json" },
    body: body === undefined ? undefined : isForm ? body : JSON.stringify(body),
  });
  if (res.status === 204) {
    return undefined as T;
  }
  const data = await res.json().catch(() => null);
  if (!res.ok) {
    const err = data?.error ?? {};
    throw new ApiError(
      res.status,
      err.code ?? "http_error",
      err.message ?? `request failed (${res.status})`,
    );
  }
  return data as T;
}

// --------------------------------------------------------------- cache
//
// GET responses are kept per path for the session. A page shows what is
// cached at once and refreshes in the background (useApi), so going back
// or following a hovered link never shows a spinner. Concurrent requests
// for one path share a single fetch. The cache is cleared when the session
// changes, since many responses depend on who is asking.

const cache = new Map<string, unknown>();
const inflight = new Map<string, Promise<unknown>>();
let generation = 0;

export function cached<T>(path: string): T | undefined {
  return cache.get(path) as T | undefined;
}

// getFresh fetches path into the cache. A forced fetch (a reload after a
// change) does not join a request that started before the change.
export function getFresh<T>(path: string, force = false): Promise<T> {
  const pending = inflight.get(path);
  if (pending && !force) {
    return pending as Promise<T>;
  }
  const gen = generation;
  const p = request<T>("GET", path)
    .then((d) => {
      if (gen === generation) {
        cache.set(path, d);
      }
      return d;
    })
    .finally(() => {
      if (inflight.get(path) === p) {
        inflight.delete(path);
      }
    });
  inflight.set(path, p);
  return p;
}

// prefetch warms the cache; failures are left for the page to report.
export function prefetch(path: string): void {
  if (!cache.has(path) && !inflight.has(path)) {
    getFresh(path).catch(() => {});
  }
}

export function clearCache(): void {
  generation++;
  cache.clear();
  inflight.clear();
}

export const api = {
  get: <T>(path: string) => request<T>("GET", path),
  post: <T>(path: string, body?: unknown) => request<T>("POST", path, body),
  put: <T>(path: string, body?: unknown) => request<T>("PUT", path, body),
  del: <T>(path: string) => request<T>("DELETE", path),
};

export type Role = "member" | "setter" | "admin";

export interface User {
  id: number;
  handle: string;
  email: string;
  role: Role;
  tier: "free" | "black";
  rating: number;
}

export interface ProblemSummary {
  slug: string;
  title: string;
  kind: "numeric" | "expression" | "proof";
  difficulty: number | null;
  tags: string[];
  solvers: number;
}

export interface Checkpoint {
  ordinal: number;
  label: string;
  prompt_typst: string;
  points: number;
  variables: string[];
  master_expr?: string;
}

export interface Problem {
  slug: string;
  title: string;
  statement_typst: string;
  kind: ProblemSummary["kind"];
  difficulty: number | null;
  tags: string[];
  template_version: number;
  accepts_answer: boolean;
  practice_open: boolean;
  checkpoints: Checkpoint[];
  instance?: { id: number; params: Record<string, number> };
  // Staff only.
  param_schema?: Record<string, unknown>;
  solver_key?: string | null;
  is_public?: boolean;
  time_limit_ms?: number;
  proof_spec?: ProofSpec;
  proof_scoring?: "milestones" | "strict";
  proof_max_step?: number;
  // Proof problems: whether typed proofs are checked automatically.
  auto_checked?: boolean;
}

export type ContestStatus = "upcoming" | "running" | "ended";

export interface Contest {
  id: number;
  slug: string;
  title: string;
  description_typst?: string;
  starts_at: string;
  ends_at: string;
  freeze_at: string | null;
  wrong_penalty_seconds: number;
  is_rated: boolean;
  is_published: boolean;
  status: ContestStatus;
  ratings_applied: boolean;
  registrants: number;
  registered?: boolean;
  problems?: ContestProblem[];
}

export interface ContestProblem {
  label: string;
  points: number;
  slug: string;
  title: string;
  kind: ProblemSummary["kind"];
}

export interface Cell {
  score7: number;
  points: number;
  wrong: number;
  solved_at?: number;
}

export interface StandingsRow {
  rank: number;
  user_id: number;
  handle: string;
  score: number;
  penalty: number;
  solved: number;
  cells: Record<string, Cell>;
}

export interface Standings {
  contest: string;
  view: "live" | "public";
  frozen: boolean;
  final: boolean;
  total: number;
  rows: StandingsRow[];
}

export type Verdict =
  | "halmos"
  | "partial"
  | "wrong_answer"
  | "parse_error"
  | "time_limit"
  | "plagiarism"
  | "judge_error"
  | "unproven_goal"
  | "domain_error";

export interface SubmissionPhoto {
  ordinal: number;
  url: string;
  width: number;
  height: number;
  byte_size: number;
}

export interface Submission {
  id: number;
  handle: string;
  problem: string;
  contest: string | null;
  checkpoint: number | null;
  kind: "answer" | "checkpoint" | "proof";
  payload?: string;
  status: "queued" | "judging" | "judged" | "review";
  verdict: Verdict | null;
  score: number | null;
  attempt: number;
  created_at: string;
  judged_at: string | null;
  details?: Record<string, unknown>;
  photos?: SubmissionPhoto[];
  reviews?: ProofReview[];
}

export interface Profile {
  handle: string;
  display_name: string | null;
  country_code: string | null;
  rating: number;
  max_rating: number;
  rated_contests: number;
  halmos_count: number;
  joined_at: string;
}

export interface RatingChange {
  contest: string;
  title: string;
  rank: number;
  old_rating: number;
  new_rating: number;
  delta: number;
  at: string;
}

export interface LeaderboardEntry {
  rank: number;
  handle: string;
  country_code: string | null;
  rating: number;
  max_rating: number;
  rated_contests: number;
}

export interface PlagiarismReport {
  id: number;
  problem: string;
  submission_a: number;
  handle_a: string;
  submission_b: number;
  handle_b: string;
  tree_edit_distance: number;
  similarity: number;
  status: "flagged" | "confirmed" | "dismissed";
  created_at: string;
}

// ------------------------------------------------------------ proofs

export type ProofStepStatus =
  | "ok"
  | "case"
  | "note"
  | "wrong"
  | "domain"
  | "review"
  | "parse"
  | "unchecked"
  | "invalid" // needs a wrong step, so it does not count
  | "gap" // true, but used without its reason: a rule takes points
  | "circular"; // assumes or uses what is to be proved

export interface ProofStep {
  line: number;
  col: number;
  math: string;
  status: ProofStepStatus;
  tactic?: string;
  from?: number[];
  size?: number;
  mod?: number;
  cert?: string; // inequalities: the identity that proves the step
  terms?: number;
  link?: string;
  witness?: Record<string, string>;
  lhs?: string;
  rhs?: string;
  reason?: string;
  needs?: number; // invalid: the wrong step it needs
  // The optional reader translated this line (docs/proof-reader.md).
  via?: "reader";
  original?: string;
}

// Points off under a built-in grading rule (docs/proof-engine.md, section 6;
// engine-cpp/src/rules.cpp).
export interface ProofDeduction {
  line: number;
  kind: string; // the rule's id, e.g. "lemma_gap"
  title: string;
  points: number;
}

// The engine's report on a proof (docs/proof-engine.md, section 6), found
// in Submission.details for proofs.
export interface ProofReport {
  engine: "proof/1";
  scoring?: "milestones" | "strict";
  steps?: ProofStep[];
  first_issue?: {
    line: number;
    kind: string;
    col?: number;
    reason?: string;
  } | null;
  milestones?: { ordinal: number; line: number; points: number }[];
  goal?: {
    reached: boolean;
    // "Find all": the proof's answer and whether every value satisfies the
    // conditions.
    answer?: string;
    answers_checked?: boolean;
    // Minimum or maximum: whether the point of equality was shown.
    attained?: boolean;
    reason?: string;
  };
  deductions?: ProofDeduction[];
  // The optional reader (docs/proof-reader.md): lines it tried, read, and
  // the translations the checker did not accept (a hint, not a verdict).
  reader?: {
    tried: number;
    read: number;
    rejected?: {
      line: number;
      claims: { math: string; status: string; witness?: string }[];
    }[];
  };
  // For a proof sent to review: what each line to review likely is, and
  // what accepting or rejecting those lines would give.
  hints?: {
    lines: {
      line: number;
      rule: string;
      suggest: "accept" | "reject" | "check";
      why: string;
    }[];
    if_accepted: { verdict: string; score: number } | null;
    if_rejected: { verdict: string; score: number } | null;
  };
  rules?: string; // version of the grading rules, e.g. "olympiad/1"
  // The problem has no proof setup: the claim was read from its statement.
  spec_from_statement?: {
    find?: string[];
    minimize?: string;
    maximize?: string;
    goal: string;
    hypotheses: string[];
    domain: "integer" | "real";
  };
  reason?: string;
  error?: string;
  review?: { by: string; verdict: Verdict; score: number; note: string };
  // The parse tree; only staff get it.
  graph?: ProofGraph;
}

// The proof as the parser read it (engine-cpp/src/proof_parse.cpp).
// Expressions are S-expressions: "(+ (^ a 2) 1)".
export type ProofGraphStatement =
  | { kind: "expr"; expr: string }
  | { kind: "mem"; expr: string; set: string; negated: boolean }
  | { kind: "decl"; vars: string[]; set: string | null }
  | {
      kind: "chain";
      any: {
        terms: string[];
        links: [number, number, string][];
        closure: [number, number, string] | null;
        modulus?: string;
        member?: string;
      }[];
    };

export interface ProofGraph {
  branches: {
    id: number;
    parent: number | null;
    depth: number;
    group: number | null;
    line: number;
    kind: number; // 0 case, 1 contradiction, 2 base case, 3 inductive step
    label: string;
  }[];
  groups: {
    id: number;
    kind: number; // 0 cases, 1 contradiction, 2 induction
    parent: number;
    branches: number[];
    close_line: number | null;
  }[];
  claims: {
    line: number;
    col: number;
    role: "assume" | "case" | "derive";
    branch: number;
    arrow: boolean;
    marker?: boolean;
    math: string;
    cite: string | null;
    statement: ProofGraphStatement;
  }[];
  qed_line: number | null;
  errors: { line: number; col: number; message: string }[];
}

export interface ProofReview {
  by: string | null;
  accepted_lines: number[];
  verdict: Verdict | null;
  score: number | null;
  note: string;
  created_at: string;
}

export interface ProofSpec {
  variables: string[];
  hypotheses: string[];
  goal: string;
  domain?: "integer" | "real";
  max_terms?: number;
  // Functions and sequences (single letters), the variables the hypotheses
  // hold for all values of, and conditions on them.
  functions?: string[];
  forall?: string[];
  forall_where?: string[];
  // Complex numbers: conj(z) is the conjugate, i the imaginary unit.
  complex?: string[];
  // Synthetic geometry: capital letters are points of the plane.
  geometry?: boolean;
  // "Find all x such that ...": the unknowns; the goal is then empty.
  find?: string[];
  // "Find the minimum (maximum) of E": the expression.
  minimize?: string;
  maximize?: string;
}

// ------------------------------------------------------------ admin

export interface AdminOverview {
  queued: number;
  judging: number;
  review: number;
  flagged: number;
  submissions_24h: number;
  accepted_24h: number;
  problems: number;
  public_problems: number;
  auto_checked: number;
  running_contests: number;
  upcoming_contests: number;
  users: number;
  new_users_7d: number;
}

export interface AdminProblemRow {
  slug: string;
  title: string;
  kind: ProblemSummary["kind"];
  difficulty: number | null;
  is_public: boolean;
  auto_checked: boolean;
  checkpoints: number;
  submissions: number;
  solvers: number;
  updated_at: string;
}

export interface AdminSubmissionRow {
  id: number;
  handle: string;
  problem: string;
  problem_title: string;
  contest: string | null;
  kind: Submission["kind"];
  status: Submission["status"];
  verdict: Verdict | null;
  score: number | null;
  attempt: number;
  created_at: string;
  judged_at: string | null;
}

export interface AdminUserRow {
  handle: string;
  email: string;
  role: Role;
  rating: number;
  banned: boolean;
  submissions: number;
  created_at: string;
}
