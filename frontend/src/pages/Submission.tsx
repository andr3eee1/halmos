import { Link, useParams } from "react-router-dom";

import type { Submission } from "../api";
import { Panel, Status, Tex, VerdictBadge, useApi } from "../components";
import { useLiveEvents } from "../events";
import { formatDateTime } from "../format";
import { previewExpression } from "../mathexpr";

function Details({ s }: { s: Submission }) {
  const d = s.details ?? {};
  if (typeof d.error === "string") {
    const pos = typeof d.position === "number" ? d.position : null;
    return (
      <div className="details">
        <div className="form-error">{d.error}</div>
        {pos !== null && s.payload && (
          <pre className="caret">
            {s.payload}
            {"\n"}
            {" ".repeat(pos)}^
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
      <div className="details">
        <p>
          Your expression differs from the reference at{" "}
          <Tex latex={point || "\\text{the constant}"} /> (values mod{" "}
          {String(d.modulus ?? "p")}):
        </p>
        <table className="table compact narrow">
          <tbody>
            <tr>
              <td className="muted">expected</td>
              <td className="num">{String(d.expected)}</td>
            </tr>
            <tr>
              <td className="muted">yours</td>
              <td className="num">{String(d.got)}</td>
            </tr>
          </tbody>
        </table>
      </div>
    );
  }
  if (typeof d.trials === "number" && s.verdict === "halmos") {
    return (
      <div className="details muted">
        Equivalent at {d.trials} random points over F<sub>p</sub>, p = 10⁹+7.
      </div>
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

  return (
    <Panel title={`Submission #${s.id}`} actions={<VerdictBadge s={s} />}>
      <dl className="kv">
        <dt>Problem</dt>
        <dd>
          <Link
            to={`/problems/${s.problem}${s.contest ? `?contest=${s.contest}` : ""}`}
          >
            {s.problem}
          </Link>
          {s.checkpoint !== null && <> · checkpoint {s.checkpoint}</>}
        </dd>
        {s.contest && (
          <>
            <dt>Contest</dt>
            <dd>
              <Link to={`/contests/${s.contest}`}>{s.contest}</Link>
            </dd>
          </>
        )}
        <dt>Author</dt>
        <dd>{s.handle}</dd>
        <dt>Submitted</dt>
        <dd>{formatDateTime(s.created_at)}</dd>
        {s.judged_at && (
          <>
            <dt>Judged</dt>
            <dd>
              {formatDateTime(s.judged_at)} · attempt {s.attempt}
            </dd>
          </>
        )}
      </dl>
      {preview?.latex && (
        <div className="preview">
          <Tex latex={preview.latex} display />
        </div>
      )}
      <pre className="payload">{s.payload}</pre>
      <Details s={s} />
    </Panel>
  );
}
