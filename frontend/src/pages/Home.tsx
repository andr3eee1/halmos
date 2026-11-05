import { Link } from "react-router-dom";

import type { Contest, LeaderboardEntry } from "../api";
import {
  Avatar,
  Countdown,
  Panel,
  Qed,
  RankBadge,
  UserLink,
  useApi,
} from "../components";
import { formatDateTime } from "../format";

export function HomePage() {
  const contests = useApi<{ contests: Contest[] }>("/contests");
  const top = useApi<{ users: LeaderboardEntry[] }>("/leaderboard?limit=10");
  const live = (contests.data?.contests ?? []).filter(
    (c) => c.status !== "ended",
  );

  return (
    <div className="home">
      <section className="hero">
        <div className="eyebrow">
          <span className="dot" />
          {live.length > 0
            ? `${live.length} contest${live.length > 1 ? "s" : ""} open now`
            : "Rated contests, every week"}
        </div>
        <h1>
          Mathematics, judged to the{" "}
          <span className="nowrap">
            <em>last</em>
            <Qed />
          </span>
        </h1>
        <p className="muted">
          Personalised problems, instant verdicts on closed forms, and rated
          contests. A perfect 7/7 is a <b>HALMOS</b>.
        </p>
        <div className="hero-actions">
          <Link to="/contests" className="button">
            Enter a contest
          </Link>
          <Link to="/problems" className="button secondary">
            Practise problems
          </Link>
        </div>
        <div className="features">
          <div className="feature">
            <b>Your own instance</b>
            <span>
              Every contestant gets unique parameters, so answers cannot be
              shared.
            </span>
          </div>
          <div className="feature">
            <b>Instant closed-form verdicts</b>
            <span>
              Expressions are checked for equivalence over a finite field in
              milliseconds.
            </span>
          </div>
          <div className="feature">
            <b>Elo-MMR ratings</b>
            <span>
              Rated rounds move you from Lemma to Halmos, one proof at a time.
            </span>
          </div>
        </div>
      </section>

      <div className="grid-2">
        <Panel
          title="Running and upcoming"
          actions={<Link to="/contests">All contests</Link>}
        >
          {live.length === 0 ? (
            <div className="muted pad">No contests scheduled right now.</div>
          ) : (
            <table className="table">
              <tbody>
                {live.map((c) => (
                  <tr key={c.slug}>
                    <td>
                      <Link to={`/contests/${c.slug}`}>{c.title}</Link>
                      {c.is_rated && <span className="tag">rated</span>}
                    </td>
                    <td className="right">
                      {c.status === "running" ? (
                        <Countdown target={c.ends_at} label="ends in" />
                      ) : (
                        <span className="muted">
                          {formatDateTime(c.starts_at)}
                        </span>
                      )}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
        </Panel>

        <Panel
          title="Top rated"
          actions={<Link to="/leaderboard">Leaderboard</Link>}
        >
          {(top.data?.users ?? []).length === 0 ? (
            <div className="muted pad">No rated contests yet.</div>
          ) : (
            <table className="table">
              <tbody>
                {top.data!.users.map((u) => (
                  <tr key={u.handle}>
                    <td>
                      <RankBadge rank={u.rank} />
                    </td>
                    <td>
                      <Avatar handle={u.handle} rating={u.rating} />
                      <UserLink handle={u.handle} rating={u.rating} />
                    </td>
                    <td className="num">{u.rating}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
        </Panel>
      </div>
    </div>
  );
}
