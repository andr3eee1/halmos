import { Link, useSearchParams } from "react-router-dom";

import type { ProblemSummary } from "../api";
import { Panel, Status, useApi } from "../components";

export function ProblemsPage() {
  const [params, setParams] = useSearchParams();
  const tag = params.get("tag") ?? "";
  const loaded = useApi<{ problems: ProblemSummary[] }>(
    `/problems?limit=100${tag ? `&tag=${encodeURIComponent(tag)}` : ""}`,
  );
  const problems = loaded.data?.problems ?? [];

  return (
    <Panel
      title="Problems"
      actions={
        tag && (
          <button className="link" onClick={() => setParams({})}>
            Clear tag “{tag}”
          </button>
        )
      }
    >
      <Status loaded={loaded} />
      {loaded.data && problems.length === 0 && (
        <div className="muted pad">No public problems yet.</div>
      )}
      {problems.length > 0 && (
        <table className="table">
          <thead>
            <tr>
              <th>Problem</th>
              <th>Kind</th>
              <th>Tags</th>
              <th className="num">Difficulty</th>
              <th className="num">Solvers</th>
            </tr>
          </thead>
          <tbody>
            {problems.map((p) => (
              <tr key={p.slug}>
                <td>
                  <Link to={`/problems/${p.slug}`}>{p.title}</Link>
                </td>
                <td className="muted">{p.kind}</td>
                <td>
                  {p.tags.map((t) => (
                    <button
                      key={t}
                      className="tag"
                      onClick={() => setParams({ tag: t })}
                    >
                      {t}
                    </button>
                  ))}
                </td>
                <td className="num">{p.difficulty ?? "–"}</td>
                <td className="num">{p.solvers}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </Panel>
  );
}
