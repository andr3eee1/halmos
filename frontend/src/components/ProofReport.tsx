// The engine's per-line report on a typed proof (docs/proof-engine.md):
// every source line numbered, with the worst status of its steps, the
// reason for anything flagged, counterexamples and milestones. In review
// mode (`accept`), flagged lines get a checkbox so staff can accept them.

import {
  AlertTriangle,
  Check,
  Circle,
  CircleSlash,
  Eye,
  GitBranch,
  Minus,
  Unlink,
  X,
  type LucideIcon,
} from "lucide-react";
import { useMemo } from "react";

import type { ProofReport as Report, ProofStep, ProofStepStatus } from "@/api";
import { Tex } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Checkbox } from "@/components/ui/checkbox";
import { VERDICT_LABEL } from "@/format";
import { cn } from "@/lib/utils";
import { renderInline, typstMathToLatex, useKatexReady } from "@/typst";

export const STATUS: Record<
  ProofStepStatus,
  { icon: LucideIcon; label: string; tone: string; rank: number }
> = {
  wrong: { icon: X, label: "Wrong", tone: "text-bad", rank: 7 },
  domain: {
    icon: AlertTriangle,
    label: "Domain error",
    tone: "text-bad",
    rank: 6,
  },
  invalid: {
    icon: Unlink,
    label: "Needs a wrong step",
    tone: "text-bad",
    rank: 5.5,
  },
  parse: { icon: CircleSlash, label: "Parse error", tone: "text-bad", rank: 5 },
  gap: {
    icon: AlertTriangle,
    label: "Unjustified",
    tone: "text-warn",
    rank: 4.5,
  },
  circular: {
    icon: Unlink,
    label: "Circular",
    tone: "text-bad",
    rank: 6.5,
  },
  review: { icon: Eye, label: "Needs review", tone: "text-warn", rank: 4 },
  unchecked: {
    icon: Circle,
    label: "Not checked",
    tone: "text-muted-foreground",
    rank: 3,
  },
  ok: { icon: Check, label: "Verified", tone: "text-ok", rank: 2 },
  case: {
    icon: GitBranch,
    label: "Assumed",
    tone: "text-muted-foreground",
    rank: 1,
  },
  note: { icon: Minus, label: "Note", tone: "text-muted-foreground", rank: 0 },
};

function lines(from: number[] | undefined): string {
  const xs = (from ?? []).map((n) =>
    n === 0 ? "the hypotheses" : `line ${n}`,
  );
  if (xs.length <= 1) {
    return xs[0] ?? "";
  }
  return `${xs.slice(0, -1).join(", ")} and ${xs[xs.length - 1]}`;
}

// How a verified step was justified, in words.
export function tacticText(s: ProofStep): string {
  const src = lines(s.from);
  switch (s.tactic) {
    case "identity":
      return "identity";
    case "telescoping":
      return "a known sum: each term is the difference of the closed form";
    case "numeric":
      return "a comparison of numbers, computed";
    case "modulo":
      return src
        ? `algebra modulo a variable, with ${src}`
        : "algebra modulo a variable";
    case "roots":
      return src
        ? `roots removed (powers, squaring), with ${src}`
        : "roots removed (powers, squaring)";
    case "rewrite":
      return `rewrites ${src}`;
    case "combination":
      return `combines ${src}`;
    case "multiply":
      return `multiplies ${src}`;
    case "divide":
      return `divides ${src}`;
    case "zero_product":
      return `zero product from ${src}`;
    case "fact":
      return `restates ${src}`;
    case "cases":
      return "holds in every case";
    case "contradiction":
      return s.reason ?? "impossible case";
    case "accepted":
      return "accepted by a reviewer";
    case "residues":
      return `checked on every residue mod ${s.mod}`;
    case "write_as":
      return s.reason ?? "writes it with a new integer";
    case "sum":
      return src ? `adds up ${src}` : "a positive constant";
    case "product":
      return `multiplies ${src}`;
    case "squares":
      return src ? `squares, with ${src}` : "a sum of squares";
    case "induction":
      return `by induction: ${s.reason ?? ""}`;
    case "instance":
      return s.reason ?? "an instance of the hypothesis";
    case "closure":
      return "built from integers or rationals";
    case "known":
      return "a known irrational";
    case "rational":
      return s.reason ?? "a fraction of integers";
    default:
      return s.reason ?? "";
  }
}

function Witness({ s }: { s: ProofStep }) {
  const point = Object.entries(s.witness ?? {})
    .map(
      ([k, v]) => `${k} = ${v.replace(/^(-?\d+)\/(\d+)$/, "\\tfrac{$1}{$2}")}`,
    )
    .join(",\\ ");
  return (
    <span>
      Fails at <Tex latex={point} />
      {s.lhs !== undefined && (
        <>
          : the left side is <span className="font-mono">{s.lhs}</span>, the
          right side <span className="font-mono">{s.rhs}</span>
        </>
      )}
      .
    </span>
  );
}

function StepNote({ s }: { s: ProofStep }) {
  const flagged = [
    "wrong",
    "domain",
    "review",
    "parse",
    "invalid",
    "gap",
  ].includes(s.status);
  return (
    <div
      className={cn(
        "flex flex-wrap items-baseline gap-x-2 text-xs",
        flagged ? STATUS[s.status].tone : "text-muted-foreground",
      )}
    >
      <span className="font-medium">{STATUS[s.status].label}</span>
      <span className="text-muted-foreground">
        <Tex latex={typstMathToLatex(s.math)} />
      </span>
      {s.status === "ok" && <span>· {tacticText(s)}</span>}
      {s.link && (
        <span>
          · link{" "}
          <span className="text-foreground font-mono">
            {s.link.replace(/\s+/g, " ")}
          </span>
        </span>
      )}
      {s.cert && (
        <span className="basis-full break-words">
          Certificate{" "}
          <span className="text-foreground font-mono">{s.cert}</span>
        </span>
      )}
      {s.witness && (
        <span className="text-foreground basis-full">
          <Witness s={s} />
        </span>
      )}
      {s.reason && s.status !== "ok" && (
        <span className="basis-full">{s.reason}</span>
      )}
      {s.via === "reader" && (
        <span className="basis-full">
          Read by the model from "{s.original}", then checked
        </span>
      )}
    </div>
  );
}

// What the checker said of a translation it did not accept.
function rejectedText(c: { status: string; witness?: string }): string {
  if (c.status === "wrong") {
    return c.witness ? "false (for example " + c.witness + ")" : "false";
  }
  if (c.status === "ok") {
    return "true, but it does not help the proof";
  }
  return "it could not be checked";
}

export function ProofReport({
  source,
  report,
  accept,
}: {
  source: string;
  report: Report;
  accept?: { lines: Set<number>; toggle: (line: number) => void };
}) {
  useKatexReady(); // redraw the lines once KaTeX has loaded
  const byLine = useMemo(() => {
    const m = new Map<number, ProofStep[]>();
    for (const s of report.steps ?? []) {
      m.set(s.line, [...(m.get(s.line) ?? []), s]);
    }
    return m;
  }, [report]);
  // Translations of the reader the checker did not accept, by line.
  const rejected = new Map<
    number,
    { math: string; status: string; witness?: string }[]
  >();
  for (const r of report.reader?.rejected ?? []) {
    rejected.set(r.line, r.claims);
  }
  const miles = new Map<number, number>();
  for (const m of report.milestones ?? []) {
    miles.set(m.line, (miles.get(m.line) ?? 0) + m.points);
  }
  // Points off per line. A gap (a true step used without its reason) is
  // amber like its status; a slip (a false step) is red.
  const offs = new Map<
    number,
    { points: number; titles: string[]; gap: boolean }
  >();
  for (const d of report.deductions ?? []) {
    const o = offs.get(d.line) ?? { points: 0, titles: [], gap: true };
    o.points += d.points;
    o.titles.push(`${d.title} (−${d.points})`);
    o.gap = o.gap && d.kind !== "slip" && d.kind !== "division_slip";
    offs.set(d.line, o);
  }
  const off = (report.deductions ?? []).reduce((a, d) => a + d.points, 0);
  const issue = report.first_issue ?? null;
  const points = (report.milestones ?? []).reduce((a, m) => a + m.points, 0);
  const text = source.replace(/\r\n?/g, "\n").split("\n");
  while (text.length > 0 && text[text.length - 1].trim() === "") {
    text.pop();
  }

  if (!report.steps) {
    return (
      <div className="proof-report text-muted-foreground text-sm">
        {!report.review &&
          (report.error ?? report.reason ?? "No automatic report.")}
        {report.review && <ReviewNote r={report.review} />}
      </div>
    );
  }

  return (
    <div className="proof-report grid gap-4">
      <div className="flex flex-wrap items-center gap-2 text-xs">
        <Badge
          variant="outline"
          className={cn(
            "font-normal",
            report.goal?.reached ? "text-ok" : "text-muted-foreground",
          )}
        >
          {report.goal?.reached ? "Goal reached" : "Goal not reached"}
        </Badge>
        {issue && (
          <Badge
            variant="outline"
            className={cn(
              "font-normal",
              issue.kind === "review" ? "text-warn" : "text-bad",
            )}
          >
            First issue on line {issue.line}
          </Badge>
        )}
        {(report.milestones ?? []).length > 0 && (
          <Badge variant="outline" className="font-normal">
            {report.milestones!.length} milestone
            {report.milestones!.length > 1 ? "s" : ""} · {points} pts
          </Badge>
        )}
        {off > 0 && (
          <Badge variant="outline" className="text-bad font-normal">
            Grading rules · −{off} pts
          </Badge>
        )}
        <span className="text-muted-foreground">
          {report.scoring === "strict" ? "Strict scoring" : "Milestone scoring"}
        </span>
      </div>

      {report.goal?.answer !== undefined && (
        <p className="text-sm">
          Answer:{" "}
          {report.goal.answer ? (
            <Tex latex={typstMathToLatex(report.goal.answer)} />
          ) : (
            "none stated"
          )}
          {report.goal.attained !== undefined ? (
            <span
              className={cn(
                "ml-2 text-xs",
                report.goal.attained ? "text-ok" : "text-warn",
              )}
            >
              {report.goal.attained
                ? "attained at the point of equality"
                : (report.goal.reason ?? "no point of equality shown")}
            </span>
          ) : (
            <span
              className={cn(
                "ml-2 text-xs",
                report.goal.answers_checked ? "text-ok" : "text-bad",
              )}
            >
              {report.goal.answers_checked
                ? "every value satisfies the conditions"
                : (report.goal.reason ?? "not every value is a solution")}
            </span>
          )}
        </p>
      )}

      {report.spec_from_statement && (
        <p className="text-muted-foreground text-xs">
          {report.spec_from_statement.minimize ||
          report.spec_from_statement.maximize ? (
            <>
              Read from the statement: the{" "}
              {report.spec_from_statement.minimize ? "minimum" : "maximum"} of{" "}
              <Tex
                latex={typstMathToLatex(
                  report.spec_from_statement.minimize ??
                    report.spec_from_statement.maximize ??
                    "",
                )}
              />
            </>
          ) : report.spec_from_statement.find?.length ? (
            <>
              Read from the statement: find every{" "}
              {report.spec_from_statement.find.join(", ")}
            </>
          ) : (
            <>
              Goal read from the statement:{" "}
              <Tex latex={typstMathToLatex(report.spec_from_statement.goal)} />
            </>
          )}
          {report.spec_from_statement.hypotheses.length > 0 && (
            <>
              , given{" "}
              {report.spec_from_statement.hypotheses.map((h, i) => (
                <span key={i}>
                  {i > 0 && ", "}
                  <Tex latex={typstMathToLatex(h)} />
                </span>
              ))}
            </>
          )}
          {report.spec_from_statement.domain === "integer" &&
            ", over the integers"}
          .
        </p>
      )}

      {issue?.kind === "parse" && issue.reason && (
        <p className="text-sm text-bad">
          Line {issue.line}
          {issue.col ? `, column ${issue.col}` : ""}: {issue.reason}
        </p>
      )}

      <ol className="divide-y rounded-md border">
        {text.map((raw, i) => {
          const n = i + 1;
          const steps = byLine.get(n) ?? [];
          const worst = steps.reduce<ProofStep | null>(
            (w, s) =>
              !w || STATUS[s.status].rank > STATUS[w.status].rank ? s : w,
            null,
          );
          // A line whose words were read and not accepted is unchecked in
          // part: amber, not the green of the steps that did check.
          const unread =
            rejected.has(n) &&
            (!worst || worst.status === "ok" || worst.status === "note");
          const meta = unread
            ? STATUS.review
            : worst
              ? STATUS[worst.status]
              : null;
          const Icon = meta?.icon;
          const flagged = steps.some((s) =>
            [
              "wrong",
              "domain",
              "review",
              "parse",
              "invalid",
              "gap",
              "circular",
            ].includes(s.status),
          );
          // Staff may accept a step to review, or waive a gap on appeal.
          const reviewable = steps.some(
            (s) => s.status === "review" || s.status === "gap",
          );
          return (
            <li
              key={n}
              data-line={n}
              data-status={worst?.status ?? "prose"}
              className={cn(
                "grid grid-cols-[2.25rem_1.25rem_1fr_auto] items-start gap-x-2 px-2 py-2",
                issue?.line === n &&
                  (issue.kind === "review" ? "bg-warn/5" : "bg-bad/5"),
              )}
            >
              <span className="text-muted-foreground pt-0.5 text-right font-mono text-xs tabular-nums">
                {n}
              </span>
              <span className={cn("pt-0.5", meta?.tone)}>
                {Icon && <Icon className="size-4" aria-label={meta!.label} />}
              </span>
              <div className="grid min-w-0 gap-1">
                <div
                  className={cn(
                    "text-sm break-words",
                    steps.length === 0 && "text-muted-foreground",
                  )}
                  dangerouslySetInnerHTML={{
                    __html: raw.trim() === "" ? "&nbsp;" : renderInline(raw),
                  }}
                />
                {steps
                  .filter((s) => flagged || s.status === "ok")
                  .map((s, k) => (
                    <StepNote key={k} s={s} />
                  ))}
                {rejected.has(n) && (
                  <div className="text-warn text-xs">
                    {rejected.get(n)!.map((c, k) => (
                      <span key={k} className="block">
                        The model read this as{" "}
                        <span
                          dangerouslySetInnerHTML={{
                            __html: renderInline("$" + c.math + "$"),
                          }}
                        />
                        : {rejectedText(c)}. Not accepted, so this part of the
                        line is unchecked.
                      </span>
                    ))}
                  </div>
                )}
              </div>
              <div className="flex items-center gap-2 pt-0.5">
                {miles.has(n) && (
                  <Badge variant="outline" className="text-ok font-normal">
                    +{miles.get(n)}
                  </Badge>
                )}
                {offs.has(n) && (
                  <Badge
                    variant="outline"
                    className={cn(
                      "font-normal",
                      offs.get(n)!.gap ? "text-warn" : "text-bad",
                    )}
                    title={offs.get(n)!.titles.join("; ")}
                  >
                    −{offs.get(n)!.points}
                  </Badge>
                )}
                {accept && reviewable && (
                  <label className="flex items-center gap-1.5 text-xs">
                    <Checkbox
                      checked={accept.lines.has(n)}
                      onCheckedChange={() => accept.toggle(n)}
                      aria-label={`Accept line ${n}`}
                    />
                    Accept
                  </label>
                )}
              </div>
            </li>
          );
        })}
      </ol>
      {report.review && <ReviewNote r={report.review} />}
    </div>
  );
}

function ReviewNote({ r }: { r: NonNullable<Report["review"]> }) {
  return (
    <div className="bg-muted/30 mt-2 grid gap-1 rounded-md border px-4 py-3 text-sm">
      <div>
        Graded by <span className="font-medium">{r.by || "staff"}</span>:{" "}
        {VERDICT_LABEL[r.verdict]} · {r.score}/7
      </div>
      {r.note && <p className="text-muted-foreground">{r.note}</p>}
    </div>
  );
}
