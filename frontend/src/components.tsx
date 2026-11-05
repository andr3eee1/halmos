import { useEffect, useMemo, useState, type ReactNode } from "react";
import { Link } from "react-router-dom";

import { api, ApiError, type RatingChange, type Submission } from "./api";
import { formatCountdown, ratingTier, TIERS, VERDICT_LABEL } from "./format";
import { previewExpression } from "./mathexpr";
import { renderMath, renderTypst } from "./typst";

// ----------------------------------------------------------- data hook

export interface Loaded<T> {
  data: T | null;
  error: Error | null;
  loading: boolean;
  reload: () => void;
}

// useApi GETs `path` (skipped when null). Reloads keep the previous data on
// screen, so live refreshes do not flash a spinner.
export function useApi<T>(path: string | null): Loaded<T> {
  const [data, setData] = useState<T | null>(null);
  const [error, setError] = useState<Error | null>(null);
  const [loading, setLoading] = useState(path !== null);
  const [nonce, setNonce] = useState(0);

  useEffect(() => {
    if (path === null) {
      setLoading(false);
      return;
    }
    let live = true;
    setLoading(true);
    api
      .get<T>(path)
      .then((d) => {
        if (live) {
          setData(d);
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
      <div className="notice error">
        {notFound ? "Not found." : loaded.error.message}
      </div>
    );
  }
  if (loaded.loading && loaded.data === null) {
    return <div className="muted pad">Loading…</div>;
  }
  return null;
}

export function ErrorText({ error }: { error: unknown }) {
  if (!error) {
    return null;
  }
  const msg = error instanceof Error ? error.message : String(error);
  return <div className="form-error">{msg}</div>;
}

// --------------------------------------------------------------- math

export function Typst({ source }: { source: string }) {
  const html = useMemo(() => renderTypst(source), [source]);
  return <div className="typst" dangerouslySetInnerHTML={{ __html: html }} />;
}

export function Tex({
  latex,
  display = false,
}: {
  latex: string;
  display?: boolean;
}) {
  const html = useMemo(() => renderMath(latex, display), [latex, display]);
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
  if (source.trim() === "") {
    return <div className="preview muted">Preview appears here</div>;
  }
  if (p.error) {
    return (
      <div className="preview error">
        {p.error} at column {(p.pos ?? 0) + 1}
      </div>
    );
  }
  const unknown = allowed
    ? p.variables.filter((v) => !allowed.includes(v))
    : [];
  return (
    <div className="preview">
      <Tex latex={p.latex!} />
      {unknown.length > 0 && (
        <div className="warn">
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
    <span className="countdown">
      {label} <b className="mono">{formatCountdown(left)}</b>
    </span>
  );
}

export function VerdictBadge({
  s,
}: {
  s: Pick<Submission, "status" | "verdict" | "score">;
}) {
  if (s.status !== "judged" || !s.verdict) {
    return <span className="verdict pending">Judging…</span>;
  }
  return (
    <span className={`verdict v-${s.verdict}`}>
      {VERDICT_LABEL[s.verdict]}
      {s.verdict === "halmos" && <Qed />}
      {s.verdict === "partial" && ` ${s.score}/7`}
    </span>
  );
}

// Avatar shows a handle's initial in its rating-tier colour.
export function Avatar({ handle, rating }: { handle: string; rating: number }) {
  return (
    <span
      className={`avatar ${ratingTier(rating).className}`}
      aria-hidden="true"
    >
      <span>{handle.slice(0, 1).toUpperCase()}</span>
    </span>
  );
}

// RankBadge highlights the podium.
export function RankBadge({ rank }: { rank: number }) {
  return <span className={`rank-badge${rank <= 3 ? " top" : ""}`}>{rank}</span>;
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
    <Link to={`/users/${handle}`} className={`handle ${cls}`}>
      {handle}
    </Link>
  );
}

export function Panel({
  title,
  actions,
  children,
}: {
  title?: ReactNode;
  actions?: ReactNode;
  children: ReactNode;
}) {
  return (
    <section className="panel">
      {(title || actions) && (
        <header className="panel-head">
          <h2>{title}</h2>
          <div className="panel-actions">{actions}</div>
        </header>
      )}
      <div className="panel-body">{children}</div>
    </section>
  );
}

// RatingChart draws rating history over the tier bands.
export function RatingChart({ history }: { history: RatingChange[] }) {
  if (history.length === 0) {
    return <div className="muted pad">No rated contests yet.</div>;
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
        <circle key={i} cx={x(i)} cy={y(v)} r={3.5} className="dot">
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
