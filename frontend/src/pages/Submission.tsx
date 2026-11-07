import { Link, useParams } from "react-router-dom";
import { apiPath } from "@/paths";

import type { ProofReport as Report, Submission } from "@/api";
import { isStaff, useAuth } from "@/auth";
import { Panel, Status, Tex, VerdictBadge, useApi } from "@/components/common";
import { ProofReport } from "@/components/ProofReport";
import { Button } from "@/components/ui/button";
import { useLiveEvents } from "@/events";
import { formatDateTime } from "@/format";
import { previewExpression } from "@/mathexpr";

function Details({ s }: { s: Submission }) {
  const d = s.details ?? {};
  if (typeof d.error === "string") {
    const pos = typeof d.position === "number" ? d.position : null;
    return (
      <div className="grid gap-2">
        <p className="text-sm text-bad">{d.error}</p>
        {pos !== null && s.payload && (
          <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-sm">
            {s.payload}
            {"\n"}
            <span className="text-bad">{" ".repeat(pos)}^</span>
          </pre>
        )}
      </div>
    );
  }
  if (d.witness && typeof d.witness === "object") {
    const point = Object.entries(d.witness as Record<string, number>)
      .map(([k, v]) => `${k} = ${v}`)
      .join(",\\ ");
    return (
      <div className="grid gap-3 text-sm">
        <p>
          Your expression differs from the reference at{" "}
          <Tex latex={point || "\\text{the constant}"} />, values mod{" "}
          {String(d.modulus ?? "p")}:
        </p>
        <dl className="grid w-fit grid-cols-[auto_auto] gap-x-6 gap-y-1 font-mono">
          <dt className="text-muted-foreground">expected</dt>
          <dd>{String(d.expected)}</dd>
          <dt className="text-muted-foreground">yours</dt>
          <dd className="text-bad">{String(d.got)}</dd>
        </dl>
      </div>
    );
  }
  if (typeof d.trials === "number" && s.verdict === "halmos") {
    return (
      <p className="text-muted-foreground text-sm">
        Equivalent at {d.trials} random points over F<sub>p</sub>, p = 10⁹+7.
      </p>
    );
  }
  return null;
}

export function SubmissionPage() {
  const { id = "" } = useParams();
  const { user } = useAuth();
  const loaded = useApi<{ submission: Submission }>(apiPath.submission(id));
  useLiveEvents((e) => {
    if (e.type === "verdict" && String(e.submission_id) === id) {
      loaded.reload();
    }
  });
  const s = loaded.data?.submission;
  if (!s) {
    return <Status loaded={loaded} />;
  }
  const photos = s.photos ?? [];
  // Photo-only proofs carry a placeholder payload; show the photos instead.
  const photoOnly =
    photos.length > 0 && /^\[\d+ photos? attached\]$/.test(s.payload ?? "");
  const preview =
    s.kind === "checkpoint" && s.payload ? previewExpression(s.payload) : null;
  const problemHref = `/problems/${s.problem}${s.contest ? `?contest=${s.contest}` : ""}`;
  // Proofs carry the engine's per-line report in details.
  const report =
    s.kind === "proof" && s.details?.engine === "proof/1"
      ? (s.details as unknown as Report)
      : null;

  return (
    <Panel
      title={`Submission #${s.id}`}
      actions={
        <>
          {isStaff(user) && s.kind === "proof" && (
            <Button asChild variant="outline" size="sm">
              <Link to={`/admin/review/${s.id}`}>Review</Link>
            </Button>
          )}
          <VerdictBadge s={s} />
        </>
      }
    >
      <div className="grid gap-6">
        <dl className="grid grid-cols-[110px_1fr] gap-x-4 gap-y-1.5 text-sm">
          <dt className="text-muted-foreground">Problem</dt>
          <dd>
            <Link to={problemHref} className="font-medium hover:underline">
              {s.problem}
            </Link>
            {s.checkpoint !== null && (
              <span className="text-muted-foreground">
                {" "}
                · checkpoint {s.checkpoint}
              </span>
            )}
          </dd>
          {s.contest && (
            <>
              <dt className="text-muted-foreground">Contest</dt>
              <dd>
                <Link to={`/contests/${s.contest}`} className="hover:underline">
                  {s.contest}
                </Link>
              </dd>
            </>
          )}
          <dt className="text-muted-foreground">Author</dt>
          <dd>{s.handle}</dd>
          <dt className="text-muted-foreground">Submitted</dt>
          <dd>{formatDateTime(s.created_at)}</dd>
          {s.judged_at && (
            <>
              <dt className="text-muted-foreground">Judged</dt>
              <dd>
                {formatDateTime(s.judged_at)} · attempt {s.attempt}
              </dd>
            </>
          )}
        </dl>
        <div className="grid gap-2">
          {preview?.latex && (
            <div className="bg-muted/40 overflow-x-auto rounded-md border px-4 py-3 text-lg">
              <Tex latex={preview.latex} display />
            </div>
          )}
          {report?.steps && s.payload ? (
            <ProofReport source={s.payload} report={report} />
          ) : (
            !photoOnly && (
              <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-sm whitespace-pre-wrap">
                {s.payload}
              </pre>
            )
          )}
          {report && !report.steps && (
            <ProofReport source={s.payload ?? ""} report={report} />
          )}
          {photos.length > 0 && (
            <ul
              className="photos grid gap-3 sm:grid-cols-2"
              aria-label="Photos of the proof"
            >
              {photos.map((p) => (
                <li key={p.ordinal} className="grid gap-1">
                  <a href={p.url} target="_blank" rel="noreferrer">
                    <img
                      src={p.url}
                      alt={`Page ${p.ordinal} of the proof`}
                      width={p.width}
                      height={p.height}
                      loading="lazy"
                      className="h-auto w-full rounded-md border"
                    />
                  </a>
                  <span className="text-muted-foreground text-xs">
                    Page {p.ordinal} of {photos.length}
                  </span>
                </li>
              ))}
            </ul>
          )}
        </div>
        <Details s={s} />
      </div>
    </Panel>
  );
}
