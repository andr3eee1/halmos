import { useState } from "react";
import { Link, useParams } from "react-router-dom";

import { api, type Contest } from "../api";
import { useAuth } from "../auth";
import {
  Countdown,
  ErrorText,
  Panel,
  Status,
  Typst,
  useApi,
} from "../components";
import { formatDateTime, formatDuration } from "../format";

export function ContestPage() {
  const { slug = "" } = useParams();
  const { user } = useAuth();
  const loaded = useApi<{ contest: Contest }>(`/contests/${slug}`);
  const [error, setError] = useState<unknown>(null);
  const [busy, setBusy] = useState(false);
  const c = loaded.data?.contest;

  async function toggleRegistration() {
    setBusy(true);
    setError(null);
    try {
      if (c?.registered) {
        await api.del(`/contests/${slug}/register`);
      } else {
        await api.post(`/contests/${slug}/register`);
      }
      loaded.reload();
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }

  if (!c) {
    return <Status loaded={loaded} />;
  }
  const length =
    (new Date(c.ends_at).getTime() - new Date(c.starts_at).getTime()) / 1000;

  return (
    <>
      <section className="contest-head panel">
        <div>
          <span className={`status-pill ${c.status}`}>{c.status}</span>
          <h1>{c.title}</h1>
          <div className="muted small">
            {formatDateTime(c.starts_at)} · {formatDuration(length)} ·{" "}
            {c.registrants} registered
            {c.is_rated && " · rated"}
            {c.freeze_at && (
              <> · scoreboard freezes {formatDateTime(c.freeze_at)}</>
            )}
          </div>
        </div>
        <div className="contest-actions">
          {c.status === "upcoming" && (
            <Countdown
              target={c.starts_at}
              label="Starts in"
              onElapsed={loaded.reload}
            />
          )}
          {c.status === "running" && (
            <Countdown
              target={c.ends_at}
              label="Ends in"
              onElapsed={loaded.reload}
            />
          )}
          {c.status === "ended" && <span className="tag">ended</span>}
          {user && c.status !== "ended" && (
            <button
              className={c.registered ? "secondary" : ""}
              onClick={toggleRegistration}
              disabled={busy || (c.registered && c.status === "running")}
            >
              {c.registered ? "Registered ✓" : "Register"}
            </button>
          )}
          {!user && c.status !== "ended" && (
            <Link to="/login" className="button">
              Sign in to register
            </Link>
          )}
          <Link to={`/contests/${slug}/standings`} className="button secondary">
            Standings
          </Link>
        </div>
        <ErrorText error={error} />
      </section>

      {c.description_typst && (
        <Panel>
          <Typst source={c.description_typst} />
        </Panel>
      )}

      <Panel title="Problems">
        {!c.problems ? (
          <div className="muted pad">
            The problems are revealed when the contest starts.
          </div>
        ) : c.problems.length === 0 ? (
          <div className="muted pad">No problems yet.</div>
        ) : (
          <table className="table">
            <thead>
              <tr>
                <th>#</th>
                <th>Problem</th>
                <th>Kind</th>
                <th className="num">Points</th>
              </tr>
            </thead>
            <tbody>
              {c.problems.map((p) => (
                <tr key={p.label}>
                  <td className="label">{p.label}</td>
                  <td>
                    <Link to={`/problems/${p.slug}?contest=${slug}`}>
                      {p.title}
                    </Link>
                  </td>
                  <td className="muted">{p.kind}</td>
                  <td className="num">{p.points}</td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </Panel>
    </>
  );
}
