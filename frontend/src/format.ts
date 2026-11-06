// Display helpers: durations, dates, rating tiers and verdict labels.

import type { Verdict } from "./api";

// 3725 -> "1:02:05", 65 -> "1:05"
export function formatDuration(totalSeconds: number): string {
  const s = Math.max(0, Math.floor(totalSeconds));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const sec = s % 60;
  const pad = (n: number) => String(n).padStart(2, "0");
  return h > 0 ? `${h}:${pad(m)}:${pad(sec)}` : `${m}:${pad(sec)}`;
}

// Countdown wording, e.g. "2d 3h", "4:05:09".
export function formatCountdown(ms: number): string {
  const s = Math.max(0, Math.floor(ms / 1000));
  const days = Math.floor(s / 86400);
  if (days >= 1) {
    return `${days}d ${Math.floor((s % 86400) / 3600)}h`;
  }
  return formatDuration(s);
}

export function formatDateTime(iso: string): string {
  return new Date(iso).toLocaleString(undefined, {
    year: "numeric",
    month: "short",
    day: "numeric",
    hour: "2-digit",
    minute: "2-digit",
  });
}

export interface Tier {
  name: string;
  className: string;
  min: number;
}

// Rating tiers, named after the steps of a mathematical argument.
export const TIERS: Tier[] = [
  { name: "Halmos", className: "tier-halmos", min: 2400 },
  { name: "Axiom", className: "tier-axiom", min: 2100 },
  { name: "Theorem", className: "tier-theorem", min: 1900 },
  { name: "Proposition", className: "tier-proposition", min: 1600 },
  { name: "Corollary", className: "tier-corollary", min: 1400 },
  { name: "Conjecture", className: "tier-conjecture", min: 1200 },
  { name: "Lemma", className: "tier-lemma", min: -Infinity },
];

export function ratingTier(rating: number): Tier {
  return TIERS.find((t) => rating >= t.min)!;
}

export const VERDICT_LABEL: Record<Verdict, string> = {
  halmos: "HALMOS",
  partial: "Partial",
  wrong_answer: "Wrong answer",
  parse_error: "Parse error",
  time_limit: "Time limit",
  plagiarism: "Plagiarism",
  judge_error: "Judge error",
  unproven_goal: "Unproven goal",
  domain_error: "Domain error",
};

export function signed(n: number): string {
  return n > 0 ? `+${n}` : String(n);
}
