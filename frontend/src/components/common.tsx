// Shared building blocks, composed from the Watermelon UI primitives in
// components/ui (button, badge, card, table, avatar, input, textarea, tabs).

import { useEffect, useMemo, useState, type ReactNode } from "react";
import { Link } from "react-router-dom";

import {
  ApiError,
  cached,
  getFresh,
  type RatingChange,
  type Submission,
} from "@/api";
import { Avatar, AvatarFallback } from "@/components/ui/avatar";
import { Badge } from "@/components/ui/badge";
import {
  Card,
  CardAction,
  CardContent,
  CardHeader,
  CardTitle,
} from "@/components/ui/card";
import { formatCountdown, ratingTier, TIERS, VERDICT_LABEL } from "@/format";
import { cn } from "@/lib/utils";
import { previewExpression } from "@/mathexpr";
import { renderMath, renderTypst, useKatexReady } from "@/typst";

// ----------------------------------------------------------- data hook

export interface Loaded<T> {
  data: T | null;
  error: Error | null;
  loading: boolean;
  reload: () => void;
}

// useApi GETs `path` (skipped when null). What the cache already holds shows
// at once and is refreshed in the background; reloads keep the current data
// on screen, so live refreshes never flash a spinner.
export function useApi<T>(path: string | null): Loaded<T> {
  const [state, setState] = useState<{ path: string | null; data: T | null }>(
    () => ({
      path,
      data: path === null ? null : (cached<T>(path) ?? null),
    }),
  );
  const [error, setError] = useState<Error | null>(null);
  const [loading, setLoading] = useState(path !== null);
  const [nonce, setNonce] = useState(0);
  // A new path starts from its own cached data, never the previous page's.
  let data = state.data;
  if (state.path !== path) {
    data = path === null ? null : (cached<T>(path) ?? null);
    setState({ path, data });
  }

  useEffect(() => {
    if (path === null) {
      setLoading(false);
      return;
    }
    let live = true;
    setLoading(true);
    getFresh<T>(path, nonce > 0)
      .then((d) => {
        if (live) {
          setState({ path, data: d });
          setError(null);
        }
      })
      .catch((e) => {
        if (live) {
          setError(e);
        }
      })
      .finally(() => {
        if (live) {
          setLoading(false);
        }
      });
    return () => {
      live = false;
    };
  }, [path, nonce]);

  return { data, error, loading, reload: () => setNonce((n) => n + 1) };
}

export function Status({ loaded }: { loaded: Loaded<unknown> }) {
  if (loaded.error) {
    const notFound =
      loaded.error instanceof ApiError && loaded.error.status === 404;
    return (
      <div className="rounded-md border border-bad/30 bg-bad/5 px-4 py-3 text-sm text-bad">
        {notFound ? "Not found." : loaded.error.message}
      </div>
    );
  }
  if (loaded.loading && loaded.data === null) {
    return <div className="text-muted-foreground py-3 text-sm">Loading…</div>;
  }
  return null;
}

export function ErrorText({ error }: { error: unknown }) {
  if (!error) {
    return null;
  }
  const msg = error instanceof Error ? error.message : String(error);
  return <div className="text-sm text-bad">{msg}</div>;
}

export function Empty({ children }: { children: ReactNode }) {
  return <div className="text-muted-foreground py-6 text-sm">{children}</div>;
}

// --------------------------------------------------------------- math

export function Typst({ source }: { source: string }) {
  const ready = useKatexReady();
  const html = useMemo(() => renderTypst(source), [source, ready]);
  return <div className="typst" dangerouslySetInnerHTML={{ __html: html }} />;
}

export function Tex({
  latex,
  display = false,
}: {
  latex: string;
  display?: boolean;
}) {
  const ready = useKatexReady();
  const html = useMemo(
    () => renderMath(latex, display),
    [latex, display, ready],
  );
  return <span dangerouslySetInnerHTML={{ __html: html }} />;
}

// ExpressionPreview typesets what the contestant is typing and flags
// syntax errors and undeclared variables before they submit.
export function ExpressionPreview({
  source,
  allowed,
}: {
  source: string;
  allowed?: string[];
}) {
  const p = useMemo(() => previewExpression(source), [source]);
  const box =
    "preview bg-muted/40 min-h-11 rounded-md border border-dashed px-3 py-2";
  if (source.trim() === "") {
    return (
      <div className={cn(box, "text-muted-foreground text-sm")}>
        Preview appears here
      </div>
    );
  }
  if (p.error) {
    return (
      <div className={cn(box, "text-sm text-bad")}>
        {p.error} at column {(p.pos ?? 0) + 1}
      </div>
    );
  }
  const unknown = allowed
    ? p.variables.filter((v) => !allowed.includes(v))
    : [];
  return (
    <div className={cn(box, "overflow-x-auto text-base")}>
      <Tex latex={p.latex!} />
      {unknown.length > 0 && (
        <div className="mt-1 text-xs text-warn">
          Unknown variable{unknown.length > 1 ? "s" : ""}: {unknown.join(", ")}
          {allowed!.length > 0 && <> (allowed: {allowed!.join(", ")})</>}
        </div>
      )}
    </div>
  );
}

// ------------------------------------------------------------ widgets

// Qed draws the Halmos tombstone (∎) as a solid square, so it looks the same
// in every font.
export function Qed() {
  return <span className="qed" role="img" aria-label="Q.E.D." />;
}

export function Countdown({
  target,
  label,
  onElapsed,
}: {
  target: string;
  label: string;
  onElapsed?: () => void;
}) {
  const end = useMemo(() => new Date(target).getTime(), [target]);
  const [now, setNow] = useState(Date.now());
  useEffect(() => {
    const t = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(t);
  }, []);
  const left = end - now;
  const elapsed = left <= 0;
  // Fires once, when the countdown crosses zero.
  useEffect(() => {
    if (elapsed && onElapsed) {
      onElapsed();
    }
  }, [elapsed]);
  return (
    <span className="text-muted-foreground text-sm whitespace-nowrap">
      {label}{" "}
      <span className="text-foreground font-mono tabular-nums">
        {formatCountdown(left)}
      </span>
    </span>
  );
}

export function VerdictBadge({
  s,
}: {
  s: Pick<Submission, "status" | "verdict" | "score"> & {
    kind?: Submission["kind"];
  };
}) {
  if (s.status !== "judged" || !s.verdict) {
    // Proofs are not graded automatically yet; they wait for a reviewer.
    return (
      <Badge variant="outline" className="text-muted-foreground font-normal">
        {s.kind === "proof" ? "Awaiting review" : "Judging…"}
      </Badge>
    );
  }
  return (
    <Badge
      variant="outline"
      className={cn("verdict gap-1.5 font-medium", `v-${s.verdict}`)}
    >
      {VERDICT_LABEL[s.verdict]}
      {s.verdict === "halmos" && <Qed />}
      {s.verdict === "partial" && ` ${s.score}/7`}
    </Badge>
  );
}

export function UserLink({
  handle,
  rating,
}: {
  handle: string;
  rating?: number;
}) {
  const cls = rating === undefined ? "" : ratingTier(rating).className;
  return (
    // A long handle ends in an ellipsis rather than widening its table (on
    // a phone, the whole page); the full handle is in the title.
    <Link
      to={`/users/${handle}`}
      title={handle}
      className={cn(
        "handle inline-block max-w-[11rem] truncate align-bottom font-medium hover:underline",
        cls,
      )}
    >
      {handle}
    </Link>
  );
}

// UserAvatar shows a handle's initials, tinted by rating tier.
export function UserAvatar({
  handle,
  rating,
  className,
}: {
  handle: string;
  rating: number;
  className?: string;
}) {
  return (
    <Avatar className={cn("size-7", className)}>
      <AvatarFallback
        className={cn(
          "bg-muted text-[11px] font-semibold",
          ratingTier(rating).className,
        )}
      >
        {handle.slice(0, 2).toUpperCase()}
      </AvatarFallback>
    </Avatar>
  );
}

export function Rank({ rank }: { rank: number }) {
  return (
    <span
      className={cn(
        "font-mono tabular-nums",
        rank <= 3 ? "text-foreground font-semibold" : "text-muted-foreground",
      )}
    >
      {rank}
    </span>
  );
}

// Panel is a Card with an optional title row and actions.
export function Panel({
  title,
  actions,
  children,
  className,
  bodyClassName,
}: {
  title?: ReactNode;
  actions?: ReactNode;
  children: ReactNode;
  className?: string;
  bodyClassName?: string;
}) {
  return (
    <Card className={cn("gap-0 rounded-md py-0 shadow-none", className)}>
      {(title || actions) && (
        <CardHeader className="flex items-center justify-between gap-4 border-b px-5 py-3.5 [.border-b]:pb-3.5">
          <CardTitle className="text-sm font-semibold">
            <h2>{title}</h2>
          </CardTitle>
          {actions && (
            <CardAction className="flex items-center gap-3 self-center text-sm">
              {actions}
            </CardAction>
          )}
        </CardHeader>
      )}
      <CardContent className={cn("px-5 py-4", bodyClassName)}>
        {children}
      </CardContent>
    </Card>
  );
}

// RatingChart draws rating history over the tier bands.
export function RatingChart({ history }: { history: RatingChange[] }) {
  if (history.length === 0) {
    return <Empty>No rated contests yet.</Empty>;
  }
  const W = 640;
  const H = 200;
  const pad = 28;
  const values = [1500, ...history.map((h) => h.new_rating)];
  const lo = Math.min(...values) - 100;
  const hi = Math.max(...values) + 100;
  const x = (i: number) =>
    pad + (i * (W - 2 * pad)) / Math.max(1, values.length - 1);
  const y = (r: number) => H - pad - ((r - lo) * (H - 2 * pad)) / (hi - lo);
  const bands = TIERS.slice()
    .reverse()
    .map((t, i, all) => {
      const top = i + 1 < all.length ? all[i + 1].min : Infinity;
      const from = Math.max(lo, t.min);
      const to = Math.min(hi, top);
      return to > from ? { t, from, to } : null;
    })
    .filter((b) => b !== null);
  const points = values.map((v, i) => `${x(i)},${y(v)}`).join(" ");
  return (
    <svg
      className="rating-chart"
      viewBox={`0 0 ${W} ${H}`}
      role="img"
      aria-label="Rating history"
    >
      {bands.map((b) => (
        <rect
          key={b!.t.name}
          className={`band ${b!.t.className}`}
          x={pad}
          width={W - 2 * pad}
          y={y(b!.to)}
          height={y(b!.from) - y(b!.to)}
        />
      ))}
      <polyline points={points} className="line" />
      {values.map((v, i) => (
        <circle key={i} cx={x(i)} cy={y(v)} r={3} className="dot">
          <title>
            {i === 0 ? `start ${v}` : `${history[i - 1].title}: ${v}`}
          </title>
        </circle>
      ))}
      <text x={pad} y={14} className="axis">
        {hi}
      </text>
      <text x={pad} y={H - 8} className="axis">
        {lo}
      </text>
    </svg>
  );
}
