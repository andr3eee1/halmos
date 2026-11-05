import { useSearchParams } from "react-router-dom";

import type { LeaderboardEntry } from "../api";
import {
  Avatar,
  Panel,
  RankBadge,
  Status,
  UserLink,
  useApi,
} from "../components";
import { ratingTier } from "../format";

const PAGE = 50;

export function LeaderboardPage() {
  const [params, setParams] = useSearchParams();
  const page = Math.max(0, Number(params.get("page") ?? 0) || 0);
  const loaded = useApi<{ users: LeaderboardEntry[] }>(
    `/leaderboard?limit=${PAGE}&offset=${page * PAGE}`,
  );
  const users = loaded.data?.users ?? [];

  return (
    <Panel
      title="Leaderboard"
      actions={
        <div className="pager">
          <button
            className="link"
            disabled={page === 0}
            onClick={() => setParams({ page: String(page - 1) })}
          >
            ← Prev
          </button>
          <button
            className="link"
            disabled={users.length < PAGE}
            onClick={() => setParams({ page: String(page + 1) })}
          >
            Next →
          </button>
        </div>
      }
    >
      <Status loaded={loaded} />
      {loaded.data && users.length === 0 && (
        <div className="muted pad">Nobody is rated yet.</div>
      )}
      {users.length > 0 && (
        <table className="table">
          <thead>
            <tr>
              <th className="num">#</th>
              <th>Handle</th>
              <th>Tier</th>
              <th className="num">Rating</th>
              <th className="num">Peak</th>
              <th className="num">Contests</th>
            </tr>
          </thead>
          <tbody>
            {users.map((u) => {
              const tier = ratingTier(u.rating);
              return (
                <tr key={u.handle}>
                  <td>
                    <RankBadge rank={u.rank} />
                  </td>
                  <td>
                    <Avatar handle={u.handle} rating={u.rating} />
                    <UserLink handle={u.handle} rating={u.rating} />
                    {u.country_code && (
                      <span className="muted small"> {u.country_code}</span>
                    )}
                  </td>
                  <td className={tier.className}>{tier.name}</td>
                  <td className="num">{u.rating}</td>
                  <td className="num muted">{u.max_rating}</td>
                  <td className="num">{u.rated_contests}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      )}
    </Panel>
  );
}
