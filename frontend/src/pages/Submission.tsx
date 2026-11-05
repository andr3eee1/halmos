import { Link, useParams } from "react-router-dom";

import type { Submission } from "@/api";
import {
  Panel,
  Status,
  Tex,
  VerdictBadge,
  useApi,
} from "@/components/common";
import { useLiveEvents } from "@/events";
import { formatDateTime } from "@/format";
import { previewExpression } from "@/mathexpr";

function Details({ s }: { s: Submission }) {
  const d = s.details ?? {};
  if (typeof d.error === "string") {
    const pos = typeof d.position === "number" ? d.position : null;
    return (
      <div className="grid gap-2">
        <p className="text-sm text-red-400">{d.error}</p>
        {pos !== null && s.payload && (
          <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-sm">
            {s.payload}
            {"\n"}
            <span className="text-red-400">{" ".repeat(pos)}^</span>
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
          <dd className="text-red-400">{String(d.got)}</dd>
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
  const loaded = useApi<{ submission: Submission }>(`/submissions/${id}`);
  useLiveEvents((e) => {
    if (e.type === "verdict" && String(e.submission_id) === id) {
      loaded.reload();
    }
  });
  const s = loaded.data?.submission;
  if (!s) {
    return <Status loaded={loaded} />;
  }
  const preview =
    s.kind === "checkpoint" && s.payload ? previewExpression(s.payload) : null;
  const problemHref = `/problems/${s.problem}${s.contest ? `?contest=${s.contest}` : ""}`;

  return (
    <Panel title={`Submission #${s.id}`} actions={<VerdictBadge s={s} />}>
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
          <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-sm whitespace-pre-wrap">
            {s.payload}
          </pre>
        </div>
        <Details s={s} />
      </div>
    </Panel>
  );
}
