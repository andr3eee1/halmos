import { Link, useParams } from "react-router-dom";

import type { Profile, RatingChange } from "../api";
import { Avatar, Panel, Qed, RatingChart, Status, useApi } from "../components";
import { formatDateTime, ratingTier, signed } from "../format";

export function ProfilePage() {
  const { handle = "" } = useParams();
  const loaded = useApi<{ user: Profile; rating_history: RatingChange[] }>(
    `/users/${handle}`,
  );
  if (!loaded.data) {
    return <Status loaded={loaded} />;
  }
  const { user, rating_history: history } = loaded.data;
  const tier = ratingTier(user.rating);

  return (
    <>
      <section className="panel profile-head">
        <div className="profile-id">
          <Avatar handle={user.handle} rating={user.rating} />
          <div>
            <h1 className={tier.className}>{user.handle}</h1>
            <div className={`tier-name ${tier.className}`}>{tier.name}</div>
            {user.display_name && (
              <div className="muted">{user.display_name}</div>
            )}
          </div>
        </div>
        <dl className="stats">
          <div>
            <dt>Rating</dt>
            <dd className={tier.className}>{user.rating}</dd>
          </div>
          <div>
            <dt>Peak</dt>
            <dd className={ratingTier(user.max_rating).className}>
              {user.max_rating}
            </dd>
          </div>
          <div>
            <dt>Contests</dt>
            <dd>{user.rated_contests}</dd>
          </div>
          <div>
            <dt>
              HALMOS <Qed />
            </dt>
            <dd>{user.halmos_count}</dd>
          </div>
          <div>
            <dt>Joined</dt>
            <dd className="small">{formatDateTime(user.joined_at)}</dd>
          </div>
        </dl>
      </section>

      <Panel title="Rating">
        <RatingChart history={history} />
      </Panel>

      {history.length > 0 && (
        <Panel title="Contest history">
          <table className="table">
            <thead>
              <tr>
                <th>Contest</th>
                <th className="num">Rank</th>
                <th className="num">Change</th>
                <th className="num">Rating</th>
                <th className="right">Date</th>
              </tr>
            </thead>
            <tbody>
              {[...history].reverse().map((h) => (
                <tr key={h.contest}>
                  <td>
                    <Link to={`/contests/${h.contest}/standings`}>
                      {h.title}
                    </Link>
                  </td>
                  <td className="num">{h.rank}</td>
                  <td className={`num ${h.delta >= 0 ? "pos" : "neg"}`}>
                    {signed(h.delta)}
                  </td>
                  <td className={`num ${ratingTier(h.new_rating).className}`}>
                    {h.new_rating}
                  </td>
                  <td className="muted small right">{formatDateTime(h.at)}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </Panel>
      )}
    </>
  );
}
