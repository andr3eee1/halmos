import type { ReactNode } from "react";
import { Link, useParams } from "react-router-dom";
import { apiPath } from "@/paths";

import type { Profile, RatingChange } from "@/api";
import {
  Panel,
  Qed,
  RatingChart,
  Status,
  UserAvatar,
  useApi,
} from "@/components/common";
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from "@/components/ui/table";
import { formatDateTime, ratingTier, signed } from "@/format";
import { cn } from "@/lib/utils";

function Stat({
  label,
  value,
  className,
}: {
  label: ReactNode;
  value: ReactNode;
  className?: string;
}) {
  return (
    <div className="px-5 py-3">
      <dt className="text-muted-foreground text-xs">{label}</dt>
      <dd className={cn("mt-1 font-mono text-xl font-semibold", className)}>
        {value}
      </dd>
    </div>
  );
}

export function ProfilePage() {
  const { handle = "" } = useParams();
  const loaded = useApi<{ user: Profile; rating_history: RatingChange[] }>(
    apiPath.user(handle),
  );
  if (!loaded.data) {
    return <Status loaded={loaded} />;
  }
  const { user, rating_history: history } = loaded.data;
  const tier = ratingTier(user.rating);

  return (
    <>
      <section className="flex flex-wrap items-center justify-between gap-6 border-b pb-8">
        <div className="flex items-center gap-4">
          <UserAvatar
            handle={user.handle}
            rating={user.rating}
            className="size-14 [&>span]:text-lg"
          />
          <div>
            <h1 className="font-serif text-4xl font-medium tracking-tight">
              {user.handle}
            </h1>
            <div className={cn("mt-1 text-sm font-medium", tier.className)}>
              {tier.name}
              {user.display_name && (
                <span className="text-muted-foreground font-normal">
                  {" "}
                  · {user.display_name}
                </span>
              )}
            </div>
          </div>
        </div>
        <dl className="flex divide-x rounded-md border">
          <Stat label="Rating" value={user.rating} className={tier.className} />
          <Stat
            label="Peak"
            value={user.max_rating}
            className={ratingTier(user.max_rating).className}
          />
          <Stat label="Contests" value={user.rated_contests} />
          <Stat
            label={
              <>
                HALMOS <Qed />
              </>
            }
            value={user.halmos_count}
          />
        </dl>
      </section>

      <Panel
        title="Rating"
        actions={
          <span className="text-muted-foreground text-xs">
            joined {formatDateTime(user.joined_at)}
          </span>
        }
      >
        <RatingChart history={history} />
      </Panel>

      {history.length > 0 && (
        <Panel title="Contest history" bodyClassName="p-0">
          <Table>
            <TableHeader>
              <TableRow className="bg-muted/30 hover:bg-muted/30">
                <TableHead className="px-5">Contest</TableHead>
                <TableHead className="text-right">Rank</TableHead>
                <TableHead className="text-right">Change</TableHead>
                <TableHead className="text-right">Rating</TableHead>
                <TableHead className="px-5 text-right">Date</TableHead>
              </TableRow>
            </TableHeader>
            <TableBody>
              {[...history].reverse().map((h) => (
                <TableRow key={h.contest}>
                  <TableCell className="px-5">
                    <Link
                      to={`/contests/${h.contest}/standings`}
                      className="font-medium hover:underline"
                    >
                      {h.title}
                    </Link>
                  </TableCell>
                  <TableCell className="text-right font-mono tabular-nums">
                    {h.rank}
                  </TableCell>
                  <TableCell
                    className={cn(
                      "text-right font-mono tabular-nums",
                      h.delta >= 0 ? "text-ok" : "text-bad",
                    )}
                  >
                    {signed(h.delta)}
                  </TableCell>
                  <TableCell
                    className={cn(
                      "text-right font-mono tabular-nums",
                      ratingTier(h.new_rating).className,
                    )}
                  >
                    {h.new_rating}
                  </TableCell>
                  <TableCell className="text-muted-foreground px-5 text-right text-xs">
                    {formatDateTime(h.at)}
                  </TableCell>
                </TableRow>
              ))}
            </TableBody>
          </Table>
        </Panel>
      )}
    </>
  );
}
