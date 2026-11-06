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
