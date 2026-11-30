import { useMemo, useState } from "react";
import { Link } from "react-router-dom";

import type { Verdict } from "@/api";
import { Panel, Status, useApi } from "@/components/common";
import { Button } from "@/components/ui/button";
import { VERDICT_LABEL } from "@/format";
import { cn } from "@/lib/utils";

import { HINT_RULE, PageHeader, Stat, TABLE } from "./shared";

// GET /admin/judge-stats (backend/internal/api/judge_stats.go).
interface Count {
  key: string;
  count: number;
}

interface Day {
  day: string;
  auto: number;
  reviewed: number;
  waiting: number;
  pending: number;
}

interface ProblemRow {
  slug: string;
  title: string;
  proofs: number;
  auto: number;
  reviewed: number;
  waiting: number;
}

interface JudgeStats {
  days: number;
  totals: {
    submitted: number;
    auto: number;
    reviewed: number;
    waiting: number;
    pending: number;
  };
  timing: {
    median_cpu_ms: number | null;
    p95_cpu_ms: number | null;
    median_wait_s: number | null;
  };
  reader: { tried: number; helped: number; lines: number };
  reviews: {
    accepted: number;
    graded: number;
    median_wait_h: number | null;
    ever_sent: number;
  };
  daily: Day[];
  verdicts: Count[];
  review_rules: Count[];
  step_status: Count[];
  tactics: Count[];
  deductions: Count[];
  top_problems: ProblemRow[];
  generated_at: string;
  engine_version: string | null;
}

const RANGES = [
  { days: 7, label: "7 days" },
  { days: 30, label: "30 days" },
  { days: 90, label: "90 days" },
  { days: 0, label: "All time" },
];

// The three day-by-day series (categorical slots 1-3, index.css).
const SERIES = [
  { key: "auto", label: "Decided by the judge", color: "var(--chart-1)" },
  {
    key: "reviewed",
    label: "Decided with a reviewer",
    color: "var(--chart-2)",
  },
  { key: "open", label: "Not decided yet", color: "var(--chart-3)" },
] as const;

const STEP_LABEL: Record<string, string> = {
  ok: "Verified",
  case: "Case or assumption",
  note: "Note (no claim to check)",
  gap: "Gap (true, reason missing)",
  wrong: "Wrong",
  domain: "Divides by something that can be 0",
  review: "Sent to review",
  parse: "Not understood",
  unchecked: "Not checked",
  invalid: "Rests on a wrong step",
  circular: "Circular",
};

const TACTIC_LABEL: Record<string, string> = {
  identity: "Identity",
  rewrite: "Rewrite of one fact",
  combination: "Combination of facts",
  multiply: "Fact times an expression",
  divide: "Fact divided by an expression",
  zero_product: "Zero product",
  fact: "Restated fact",
  cases: "By cases",
  contradiction: "Contradiction",
  accepted: "Accepted by a reviewer",
  residues: "Remainders",
  write_as: "New letter (write n = 2k + 1)",
  sum: "Positivity certificate",
  product: "Product bound",
  squares: "Sum of squares",
  induction: "Induction",
  instance: "Hypothesis at a value",
  closure: "Closure (integers, rationals)",
  known: "Known result",
  rational: "Rational numbers",
  telescoping: "Telescoping sum",
  roots: "Roots",
  modulo: "Modulo a variable",
  numeric: "Numeric check",
};

const DEDUCTION_LABEL: Record<string, string> = {
  slip: "Slip the proof does not need",
  division_slip: "Division slip",
  lemma_gap: "Lemma used without its reason",
  missing_base_case: "Missing base case",
  attainment: "No point of equality",
  wlog: "Unjustified WLOG",
};

function pretty(key: string, names: Record<string, string>): string {
  const s = names[key] ?? key.replaceAll("_", " ");
  return s.charAt(0).toUpperCase() + s.slice(1);
}

function pct(part: number, whole: number): string {
  return whole > 0 ? `${Math.round((100 * part) / whole)}%` : "–";
}

function verdictColor(v: string): string {
  if (v === "halmos") {
    return "var(--ok)";
  }
  if (v === "partial") {
    return "var(--warn)";
  }
  if (v === "wrong_answer" || v === "domain_error" || v === "plagiarism") {
    return "var(--bad)";
  }
  return "var(--muted-foreground)";
}

function duration(ms: number | null): string {
  if (ms === null) {
    return "–";
  }
  if (ms < 1000) {
    return `${ms < 10 ? ms.toFixed(1) : Math.round(ms)} ms`;
  }
  return `${(ms / 1000).toFixed(1)} s`;
}

function waitText(s: number | null): string {
  if (s === null) {
    return "–";
  }
  if (s < 90) {
    return `${Math.round(s)} s`;
  }
  if (s < 5400) {
    return `${Math.round(s / 60)} min`;
  }
  return `${(s / 3600).toFixed(1)} h`;
}

// The window's days, oldest first, with days that had no proofs filled in.
function fillDays(daily: Day[], days: number): Day[] {
  if (days === 0 || days > 120) {
    return daily;
  }
  const byDay = new Map(daily.map((d) => [d.day, d]));
  const out: Day[] = [];
  const today = new Date();
  for (let i = days - 1; i >= 0; i--) {
    const d = new Date(
      Date.UTC(
        today.getUTCFullYear(),
        today.getUTCMonth(),
        today.getUTCDate() - i,
      ),
    );
    const key = d.toISOString().slice(0, 10);
    out.push(
      byDay.get(key) ?? {
        day: key,
        auto: 0,
        reviewed: 0,
        waiting: 0,
        pending: 0,
      },
    );
  }
  return out;
}

function shortDay(day: string): string {
  const d = new Date(`${day}T00:00:00Z`);
  return d.toLocaleDateString(undefined, {
    month: "short",
    day: "numeric",
    timeZone: "UTC",
  });
}

export function JudgeStatsPage() {
  const [days, setDays] = useState(30);
  const loaded = useApi<JudgeStats>(`/admin/judge-stats?days=${days}`);
  const s = loaded.data;
  const t = s?.totals;
  const decided = t ? t.auto + t.reviewed : 0;
  const settled = t ? t.auto + t.reviewed + t.waiting : 0;
  return (
    <>
      <PageHeader
        title="Judge statistics"
        description="How the proof judge does on the proofs students send."
        actions={
          <div
            role="group"
            aria-label="Time range"
            className="flex flex-wrap gap-1"
          >
            {RANGES.map((r) => (
              <Button
                key={r.days}
                size="sm"
                variant={days === r.days ? "default" : "outline"}
                aria-pressed={days === r.days}
                onClick={() => setDays(r.days)}
              >
                {r.label}
              </Button>
            ))}
          </div>
        }
      />
      <Status loaded={loaded} />
      {s && t && (
        <div className="grid grid-cols-[minmax(0,1fr)] gap-6">
          <div className="grid gap-3 sm:grid-cols-2 xl:grid-cols-5">
            <Stat
              label="Proofs sent"
              value={t.submitted}
              hint={
                t.pending > 0
                  ? `${t.pending} still being judged`
                  : days === 0
                    ? "all time"
                    : `last ${days} days`
              }
            />
            <Stat
              label="Decided by the judge"
              value={pct(t.auto, settled)}
              hint={`${t.auto} alone · ${t.reviewed} with a reviewer · ${t.waiting} waiting`}
            />
            <Stat
              label="Waiting in review"
              value={t.waiting}
              hint="proofs a person should look at"
              to="/admin/review"
              tone={t.waiting > 0 ? "warn" : undefined}
            />
            <Stat
              label="Judge time"
              value={duration(s.timing.median_cpu_ms)}
              hint={`median CPU · 95% under ${duration(s.timing.p95_cpu_ms)}`}
            />
            <Stat
              label="Model reader"
              value={pct(s.reader.helped, s.reader.tried)}
              hint={`helped on ${s.reader.helped} of ${s.reader.tried} proofs · ${s.reader.lines} lines read`}
            />
          </div>

          <Panel title="Proofs per day">
            <DailyChart days={fillDays(s.daily, s.days)} />
          </Panel>

          <div className="grid grid-cols-[minmax(0,1fr)] gap-6 lg:grid-cols-[minmax(0,1fr)_minmax(0,1fr)]">
            <Panel title="Verdicts of judged proofs">
              <VerdictMix verdicts={s.verdicts} />
            </Panel>
            <Panel title="Why proofs went to review">
              {s.review_rules.length === 0 ? (
                <Empty>
                  {s.reviews.ever_sent === 0
                    ? "No proof went to review in this period."
                    : "The proofs sent to review carry no hints."}
                </Empty>
              ) : (
                <Bars
                  rows={s.review_rules.map((c) => ({
                    label: pretty(c.key, HINT_RULE),
                    value: c.count,
                  }))}
                />
              )}
              <p className="text-muted-foreground mt-4 text-xs">
                {s.reviews.ever_sent} proof
                {s.reviews.ever_sent === 1 ? "" : "s"} sent to review ·{" "}
                {s.reviews.accepted} line acceptance
                {s.reviews.accepted === 1 ? "" : "s"} · {s.reviews.graded}{" "}
                graded by hand · first decision after{" "}
                {s.reviews.median_wait_h === null
                  ? "–"
                  : waitText(s.reviews.median_wait_h * 3600)}{" "}
                (median)
              </p>
            </Panel>
          </div>

          <div className="grid grid-cols-[minmax(0,1fr)] gap-6 lg:grid-cols-[minmax(0,1fr)_minmax(0,1fr)]">
            <Panel title="Steps, by outcome">
              <Bars
                rows={s.step_status.map((c) => ({
                  label: pretty(c.key, STEP_LABEL),
                  value: c.count,
                }))}
              />
            </Panel>
            <Panel title="How verified steps were proved">
              <Bars
                rows={s.tactics.map((c) => ({
                  label: pretty(c.key, TACTIC_LABEL),
                  value: c.count,
                }))}
              />
            </Panel>
          </div>

          <div className="grid grid-cols-[minmax(0,1fr)] gap-6 lg:grid-cols-[minmax(0,1fr)_minmax(0,1fr)]">
            <Panel title="Points taken off, by rule">
              {s.deductions.length === 0 ? (
                <Empty>No points were taken off in this period.</Empty>
              ) : (
                <Bars
                  unit=" pt"
                  rows={s.deductions.map((c) => ({
                    label: pretty(c.key, DEDUCTION_LABEL),
                    value: c.count,
                  }))}
                />
              )}
            </Panel>
            <Panel title="Speed">
              <dl className="grid grid-cols-2 gap-4 text-sm">
                <Figure
                  label="Median judge time"
                  value={duration(s.timing.median_cpu_ms)}
                />
                <Figure
                  label="95th percentile"
                  value={duration(s.timing.p95_cpu_ms)}
                />
                <Figure
                  label="Sent to verdict"
                  value={waitText(s.timing.median_wait_s)}
                  hint="median, proofs the judge decided alone"
                />
                <Figure
                  label="Decided proofs"
                  value={String(decided)}
                  hint={`${pct(t.auto, decided)} without a person`}
                />
              </dl>
            </Panel>
          </div>

          <Panel title="Problems that need people most" bodyClassName="p-0">
            {s.top_problems.length === 0 ? (
              <div className="px-5 py-4">
                <Empty>No proofs in this period.</Empty>
              </div>
            ) : (
              <div className="overflow-x-auto">
                <table className={TABLE}>
                  <thead>
                    <tr>
                      <th>Problem</th>
                      <th className="text-right">Proofs</th>
                      <th>Decided by the judge</th>
                      <th className="text-right">With a reviewer</th>
                      <th className="text-right">Waiting</th>
                    </tr>
                  </thead>
                  <tbody>
                    {s.top_problems.map((p) => (
                      <tr key={p.slug}>
                        <td>
                          <Link
                            to={`/admin/problems/${p.slug}`}
                            className="hover:underline"
                          >
                            {p.title}
                          </Link>
                        </td>
                        <td className="text-right font-mono tabular-nums">
                          {p.proofs}
                        </td>
                        <td>
                          <Meter part={p.auto} whole={p.proofs} />
                        </td>
                        <td className="text-right font-mono tabular-nums">
                          {p.reviewed}
                        </td>
                        <td
                          className={cn(
                            "text-right font-mono tabular-nums",
                            p.waiting > 0 && "text-warn",
                          )}
                        >
                          {p.waiting}
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </Panel>

          <p className="text-muted-foreground text-xs">
            Proofs counted by the day they were sent.
            {s.engine_version && <> Engine {s.engine_version}.</>} Updated{" "}
            {new Date(s.generated_at).toLocaleTimeString()}.
          </p>
        </div>
      )}
    </>
  );
}

function Empty({ children }: { children: React.ReactNode }) {
  return <p className="text-muted-foreground text-sm">{children}</p>;
}

function Figure({
  label,
  value,
  hint,
}: {
  label: string;
  value: string;
  hint?: string;
}) {
  return (
    <div>
      <dt className="text-muted-foreground text-xs">{label}</dt>
      <dd className="mt-1 font-mono text-xl tabular-nums">{value}</dd>
      {hint && <dd className="text-muted-foreground mt-0.5 text-xs">{hint}</dd>}
    </div>
  );
}

// A share as a thin bar with its percentage.
function Meter({ part, whole }: { part: number; whole: number }) {
  const w = whole > 0 ? (100 * part) / whole : 0;
  return (
    <div className="flex items-center gap-2">
      <div className="bg-muted h-1.5 w-24 overflow-hidden rounded-full">
        <div
          className="h-full rounded-full"
          style={{ width: `${w}%`, background: "var(--chart-1)" }}
        />
      </div>
      <span className="font-mono text-xs tabular-nums">{pct(part, whole)}</span>
    </div>
  );
}

// Horizontal bars, each against the largest; the value is printed.
function Bars({
  rows,
  unit = "",
}: {
  rows: { label: string; value: number }[];
  unit?: string;
}) {
  if (rows.length === 0) {
    return <Empty>Nothing in this period.</Empty>;
  }
  const max = Math.max(1, ...rows.map((r) => r.value));
  return (
    <ul className="grid gap-2">
      {rows.map((r) => (
        <li
          key={r.label}
          className="grid grid-cols-[minmax(0,13rem)_1fr_auto] items-center gap-3 text-sm"
          title={`${r.label}: ${r.value}${unit}`}
        >
          <span className="text-muted-foreground leading-tight">{r.label}</span>
          <span className="bg-muted/60 h-2 overflow-hidden rounded-full">
            <span
              className="block h-full rounded-full"
              style={{
                width: `${(100 * r.value) / max}%`,
                background: "var(--chart-1)",
              }}
            />
          </span>
          <span className="font-mono text-xs tabular-nums">
            {r.value}
            {unit}
          </span>
        </li>
      ))}
    </ul>
  );
}

// One bar split by verdict, with a legend that carries the counts.
function VerdictMix({ verdicts }: { verdicts: Count[] }) {
  const total = verdicts.reduce((a, v) => a + v.count, 0);
  if (total === 0) {
    return <Empty>No judged proofs in this period.</Empty>;
  }
  return (
    <>
      <div
        className="flex h-4 gap-0.5 overflow-hidden rounded"
        role="img"
        aria-label={verdicts
          .map((v) => `${VERDICT_LABEL[v.key as Verdict] ?? v.key} ${v.count}`)
          .join(", ")}
      >
        {verdicts.map((v) => (
          <div
            key={v.key}
            style={{
              width: `${(100 * v.count) / total}%`,
              background: verdictColor(v.key),
            }}
            title={`${VERDICT_LABEL[v.key as Verdict] ?? v.key}: ${v.count} (${pct(v.count, total)})`}
          />
        ))}
      </div>
      <ul className="mt-4 grid gap-1.5 text-sm sm:grid-cols-2">
        {verdicts.map((v) => (
          <li key={v.key} className="flex items-center gap-2">
            <span
              className="size-2.5 shrink-0 rounded-sm"
              style={{ background: verdictColor(v.key) }}
            />
            <span>{VERDICT_LABEL[v.key as Verdict] ?? v.key}</span>
            <span className="text-muted-foreground ml-auto font-mono text-xs tabular-nums">
              {v.count} · {pct(v.count, total)}
            </span>
          </li>
        ))}
      </ul>
    </>
  );
}

// Stacked columns per day: decided alone, with a reviewer, not yet. A
// tooltip follows the hovered day; the same numbers are in a table below.
function DailyChart({ days }: { days: Day[] }) {
  const [hover, setHover] = useState<number | null>(null);
  const rows = useMemo(
    () =>
      days.map((d) => ({
        day: d.day,
        auto: d.auto,
        reviewed: d.reviewed,
        open: d.waiting + d.pending,
      })),
    [days],
  );
  const max = Math.max(1, ...rows.map((r) => r.auto + r.reviewed + r.open));
  const total = rows.reduce((a, r) => a + r.auto + r.reviewed + r.open, 0);
  if (rows.length === 0 || total === 0) {
    return <Empty>No proofs in this period.</Empty>;
  }
  const W = 720;
  const H = 180;
  const left = 28;
  const bottom = 22;
  const top = 8; // room for the top tick label
  const plotW = W - left;
  const plotH = H - bottom - top;
  const step = plotW / rows.length;
  const bar = Math.max(2, Math.min(28, step * 0.7));
  const y = (v: number) => top + plotH - (v / max) * plotH;
  const ticks = max <= 4 ? [0, max] : [0, Math.round(max / 2), max];
  const labelEvery = Math.max(1, Math.ceil(rows.length / 8));
  const h = hover === null ? null : rows[hover];
  return (
    <div>
      <ul className="mb-3 flex flex-wrap gap-x-5 gap-y-1 text-sm">
        {SERIES.map((sr) => (
          <li key={sr.key} className="flex items-center gap-2">
            <span
              className="size-2.5 rounded-sm"
              style={{ background: sr.color }}
            />
            {sr.label}
          </li>
        ))}
      </ul>
      <div className="relative">
        <svg
          viewBox={`0 0 ${W} ${H}`}
          className="h-auto w-full"
          role="img"
          aria-label="Proofs per day, split by who decided them"
          onMouseLeave={() => setHover(null)}
        >
          {ticks.map((tk) => (
            <g key={tk}>
              <line
                x1={left}
                x2={W}
                y1={y(tk)}
                y2={y(tk)}
                stroke="var(--border)"
                strokeWidth={1}
              />
              <text
                x={left - 6}
                y={y(tk) + 4}
                textAnchor="end"
                fontSize={10}
                fill="var(--muted-foreground)"
              >
                {tk}
              </text>
            </g>
          ))}
          {rows.map((r, i) => {
            const cx = left + step * i + step / 2;
            let acc = 0;
            const segs = SERIES.map((sr) => {
              const v = r[sr.key];
              const y0 = y(acc);
              acc += v;
              const y1 = y(acc);
              return { key: sr.key, color: sr.color, y: y1, h: y0 - y1 };
            }).filter((sg) => sg.h > 0);
            return (
              <g key={r.day}>
                {segs.map((sg, k) => (
                  <rect
                    key={sg.key}
                    x={cx - bar / 2}
                    y={sg.y}
                    width={bar}
                    height={Math.max(0, sg.h - (k < segs.length - 1 ? 2 : 0))}
                    rx={k === segs.length - 1 ? Math.min(3, bar / 3) : 0}
                    fill={sg.color}
                    opacity={hover === null || hover === i ? 1 : 0.45}
                  />
                ))}
                {i % labelEvery === 0 && (
                  <text
                    x={cx}
                    y={H - 6}
                    textAnchor="middle"
                    fontSize={10}
                    fill="var(--muted-foreground)"
                  >
                    {shortDay(r.day)}
                  </text>
                )}
                <rect
                  x={left + step * i}
                  y={0}
                  width={step}
                  height={plotH + top}
                  fill="transparent"
                  onMouseEnter={() => setHover(i)}
                  onFocus={() => setHover(i)}
                />
              </g>
            );
          })}
        </svg>
        {h && hover !== null && (
          <div
            className="bg-popover text-popover-foreground pointer-events-none absolute top-0 z-10 rounded-md border px-3 py-2 text-xs shadow-md"
            style={{
              left: `${((left + step * hover + step / 2) / W) * 100}%`,
              transform: "translateX(-50%)",
            }}
          >
            <div className="mb-1 font-medium">{shortDay(h.day)}</div>
            {SERIES.map((sr) => (
              <div key={sr.key} className="flex items-center gap-2">
                <span
                  className="size-2 rounded-sm"
                  style={{ background: sr.color }}
                />
                <span className="text-muted-foreground">{sr.label}</span>
                <span className="ml-auto pl-3 font-mono tabular-nums">
                  {h[sr.key]}
                </span>
              </div>
            ))}
          </div>
        )}
      </div>
      <details className="mt-3 text-sm">
        <summary className="text-muted-foreground cursor-pointer text-xs">
          Show as a table
        </summary>
        <div className="mt-2 max-h-64 overflow-auto">
          <table className={TABLE}>
            <thead>
              <tr>
                <th>Day</th>
                {SERIES.map((sr) => (
                  <th key={sr.key} className="text-right">
                    {sr.label}
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {rows
                .filter((r) => r.auto + r.reviewed + r.open > 0)
                .map((r) => (
                  <tr key={r.day}>
                    <td>{shortDay(r.day)}</td>
                    {SERIES.map((sr) => (
                      <td
                        key={sr.key}
                        className="text-right font-mono tabular-nums"
                      >
                        {r[sr.key]}
                      </td>
                    ))}
                  </tr>
                ))}
            </tbody>
          </table>
        </div>
      </details>
    </div>
  );
}
