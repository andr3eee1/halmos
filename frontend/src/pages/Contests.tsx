import { Link } from "react-router-dom";

import type { Contest } from "../api";
import { Countdown, Panel, Status, useApi } from "../components";
import { formatDateTime, formatDuration } from "../format";

function length(c: Contest): string {
  const secs =
    (new Date(c.ends_at).getTime() - new Date(c.starts_at).getTime()) / 1000;
  return formatDuration(secs);
}

function ContestTable({
  contests,
  past,
}: {
  contests: Contest[];
  past?: boolean;
}) {
  return (
    <table className="table">
      <thead>
        <tr>
          <th>Contest</th>
          <th>Start</th>
          <th className="num">Length</th>
          <th className="num">Registered</th>
          <th className="right">{past ? "" : "Status"}</th>
        </tr>
      </thead>
      <tbody>
        {contests.map((c) => (
          <tr key={c.slug}>
            <td>
              <Link to={`/contests/${c.slug}`}>{c.title}</Link>
              {c.is_rated && <span className="tag">rated</span>}
              {!c.is_published && <span className="tag warn">draft</span>}
            </td>
            <td className="muted">{formatDateTime(c.starts_at)}</td>
            <td className="num">{length(c)}</td>
            <td className="num">{c.registrants}</td>
            <td className="right">
              {c.status === "running" && (
                <span className="nowrap">
                  <span className="live-dot" />
                  <Countdown target={c.ends_at} label="ends in" />
                </span>
              )}
              {c.status === "upcoming" && (
                <Countdown target={c.starts_at} label="starts in" />
              )}
              {c.status === "ended" && (
                <Link to={`/contests/${c.slug}/standings`}>Standings</Link>
              )}
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

export function ContestsPage() {
  const loaded = useApi<{ contests: Contest[] }>("/contests");
  const all = loaded.data?.contests ?? [];
  const active = all
    .filter((c) => c.status !== "ended")
    .sort((a, b) => a.starts_at.localeCompare(b.starts_at));
  const past = all.filter((c) => c.status === "ended");

  return (
    <>
      <Status loaded={loaded} />
      <Panel title="Running and upcoming">
        {active.length === 0 ? (
          <div className="muted pad">Nothing scheduled.</div>
        ) : (
          <ContestTable contests={active} />
        )}
      </Panel>
      <Panel title="Past contests">
        {past.length === 0 ? (
          <div className="muted pad">No past contests.</div>
        ) : (
          <ContestTable contests={past} past />
        )}
      </Panel>
    </>
  );
}
