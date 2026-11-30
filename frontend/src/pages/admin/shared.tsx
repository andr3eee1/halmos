// Building blocks shared by the admin pages.

import { useState, type ReactNode, type SelectHTMLAttributes } from "react";
import { Link } from "react-router-dom";

import type { ProblemSummary } from "@/api";
import { ErrorText } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { cn } from "@/lib/utils";

// Runs an async action, tracking busy/error/success for a form or button.
export function useAction() {
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<unknown>(null);
  const [done, setDone] = useState("");
  async function run(fn: () => Promise<string>) {
    setBusy(true);
    setError(null);
    setDone("");
    try {
      setDone(await fn());
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }
  return { busy, error, done, run };
}

export type Action = ReturnType<typeof useAction>;

export function Result({ action }: { action: Action }) {
  return (
    <>
      <ErrorText error={action.error} />
      {action.done && (
        <div role="status" className="text-sm text-ok">
          {action.done}
        </div>
      )}
    </>
  );
}

export function Field({
  label,
  hint,
  children,
  className,
}: {
  label: string;
  hint?: ReactNode;
  children: ReactNode;
  className?: string;
}) {
  return (
    <label className={cn("grid content-start gap-1.5 text-sm", className)}>
      <span className="font-medium">{label}</span>
      {children}
      {hint && <span className="text-muted-foreground text-xs">{hint}</span>}
    </label>
  );
}

export function Select({
  className,
  ...props
}: SelectHTMLAttributes<HTMLSelectElement>) {
  return (
    <select
      className={cn(
        "border-input focus-visible:border-ring focus-visible:ring-ring/50 h-9 w-full rounded-md border bg-transparent px-3 text-sm shadow-xs outline-none focus-visible:ring-[3px] dark:bg-input/30",
        className,
      )}
      {...props}
    />
  );
}

export function PageHeader({
  title,
  description,
  actions,
}: {
  title: ReactNode;
  description?: ReactNode;
  actions?: ReactNode;
}) {
  return (
    <div className="flex flex-col gap-4 sm:flex-row sm:items-end sm:justify-between">
      <div>
        <h1 className="text-2xl font-semibold tracking-tight">{title}</h1>
        {description && (
          <p className="text-muted-foreground mt-1 text-sm">{description}</p>
        )}
      </div>
      {actions && <div className="flex flex-wrap gap-2">{actions}</div>}
    </div>
  );
}

export function KindBadge({ kind }: { kind: ProblemSummary["kind"] }) {
  return (
    <Badge variant="outline" className="text-muted-foreground font-normal">
      {kind}
    </Badge>
  );
}

// A count that links somewhere, for the overview.
export function Stat({
  label,
  value,
  hint,
  to,
  tone,
}: {
  label: string;
  value: ReactNode;
  hint?: ReactNode;
  to?: string;
  tone?: "warn" | "bad";
}) {
  const body = (
    <>
      <div className="text-muted-foreground text-xs font-medium tracking-wide uppercase">
        {label}
      </div>
      <div
        className={cn(
          "mt-2 font-mono text-3xl font-medium tabular-nums",
          tone === "warn" && "text-warn",
          tone === "bad" && "text-bad",
        )}
      >
        {value}
      </div>
      {hint && <div className="text-muted-foreground mt-1 text-xs">{hint}</div>}
    </>
  );
  const box = "bg-card block rounded-md border px-5 py-4";
  return to ? (
    <Link to={to} className={cn(box, "hover:bg-muted/40 transition-colors")}>
      {body}
    </Link>
  ) : (
    <div className={box}>{body}</div>
  );
}

// "3 min ago", "2 h ago", "5 d ago".
export function ago(iso: string): string {
  const s = Math.max(0, (Date.now() - new Date(iso).getTime()) / 1000);
  if (s < 60) {
    return "just now";
  }
  if (s < 3600) {
    return `${Math.floor(s / 60)} min ago`;
  }
  if (s < 86400) {
    return `${Math.floor(s / 3600)} h ago`;
  }
  return `${Math.floor(s / 86400)} d ago`;
}

export const TABLE =
  "w-full text-sm [&_td]:border-b [&_td]:px-3 [&_td]:py-2.5 [&_th]:border-b [&_th]:px-3 [&_th]:py-2 [&_th]:text-left [&_th]:text-xs [&_th]:font-medium [&_th]:text-muted-foreground [&_tr:last-child_td]:border-b-0";

// The judge's names for what a line to review likely is (proof_check.cpp,
// add_hints): the Review page's suggestions and the judge statistics.
export const HINT_RULE: Record<string, string> = {
  step_too_large: "Step too large",
  unsupported_assumption: "Assumption the problem does not give",
  contradiction_not_shown: "Contradiction not shown",
  incomplete_cases: "Cases that miss values",
  unverified: "Step the judge cannot check",
  reader_doubt: "Model reading not confirmed",
};
