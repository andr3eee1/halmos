import { useRef } from "react";
import { Link, useParams, useSearchParams } from "react-router-dom";

import type { Cell, Contest, Standings } from "../api";
import { isStaff, useAuth } from "../auth";
import { Panel, Qed, RankBadge, Status, UserLink, useApi } from "../components";
import { useLiveEvents } from "../events";
import { formatDuration } from "../format";

function CellView({ cell }: { cell?: Cell }) {
  if (!cell) {
    return <td className="cell" />;
  }
  if (cell.score7 === 7) {
    return (
      <td className="cell solved" title={`${cell.points} points`}>
        <Qed />
        {cell.wrong > 0 && <sup>+{cell.wrong}</sup>}
        <div className="cell-time">{formatDuration(cell.solved_at ?? 0)}</div>
      </td>
    );
  }
  if (cell.score7 > 0) {
    return (
      <td className="cell partial" title={`${cell.points} points`}>
        {cell.score7}/7
        {cell.wrong > 0 && <div className="cell-time">−{cell.wrong}</div>}
      </td>
    );
  }
  return <td className="cell wrong">−{cell.wrong}</td>;
}

export function StandingsPage() {
  const { slug = "" } = useParams();
  const { user } = useAuth();
  const [query, setQuery] = useSearchParams();
  const live = isStaff(user) && query.get("view") === "live";
  const contest = useApi<{ contest: Contest }>(`/contests/${slug}`);
  const board = useApi<Standings>(
    `/contests/${slug}/standings${live ? "?view=live" : ""}`,
  );

  // Coalesce bursts of verdicts into one refresh per second.
  const timer = useRef<number | undefined>(undefined);
  useLiveEvents((e) => {
    const id = contest.data?.contest.id;
    if (
      e.type === "standings" &&
      e.contest_id === id &&
      timer.current === undefined
    ) {
      timer.current = window.setTimeout(() => {
        timer.current = undefined;
        board.reload();
      }, 1000);
    }
  });

  const c = contest.data?.contest;
  const s = board.data;
  const problems = c?.problems ?? [];

  return (
    <Panel
      title={
        <>
          {c ? <Link to={`/contests/${slug}`}>{c.title}</Link> : slug} ·
          standings
        </>
      }
      actions={
        <>
          {s?.final && <span className="tag">final</span>}
          {s?.frozen && <span className="tag warn">frozen</span>}
          {isStaff(user) && (
            <button
              className="link"
              onClick={() => setQuery(live ? {} : { view: "live" })}
            >
              {live ? "Public view" : "Live view (staff)"}
            </button>
          )}
        </>
      }
    >
      <Status loaded={board} />
      {s && s.rows.length === 0 && (
        <div className="muted pad">No judged submissions yet.</div>
      )}
      {s && s.rows.length > 0 && (
        <div className="scroll-x">
          <table className="table standings">
            <thead>
              <tr>
                <th className="num">#</th>
                <th>Contestant</th>
                <th className="num">Score</th>
                <th className="num">Penalty</th>
                {problems.map((p) => (
                  <th key={p.label} className="cell" title={p.title}>
                    <Link to={`/problems/${p.slug}?contest=${slug}`}>
                      {p.label}
                    </Link>
                    <div className="cell-time">{p.points}</div>
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {s.rows.map((r) => (
                <tr
                  key={r.user_id}
                  className={r.handle === user?.handle ? "me" : ""}
                >
                  <td className="num">
                    <RankBadge rank={r.rank} />
                  </td>
                  <td>
                    <UserLink handle={r.handle} />
                  </td>
                  <td className="num strong">{r.score}</td>
                  <td className="num muted">{formatDuration(r.penalty)}</td>
                  {problems.map((p) => (
                    <CellView key={p.label} cell={r.cells[p.label]} />
                  ))}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </Panel>
  );
}
