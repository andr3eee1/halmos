import { useSearchParams } from "react-router-dom";
import { apiPath, LEADERBOARD_PAGE } from "@/paths";

import type { LeaderboardEntry } from "@/api";
import {
  Empty,
  Panel,
  Rank,
  Status,
  UserAvatar,
  UserLink,
  useApi,
} from "@/components/common";
import { Button } from "@/components/ui/button";
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from "@/components/ui/table";
import { ratingTier } from "@/format";

const PAGE = LEADERBOARD_PAGE;

export function LeaderboardPage() {
  const [params, setParams] = useSearchParams();
  const page = Math.max(0, Number(params.get("page") ?? 0) || 0);
  const loaded = useApi<{ users: LeaderboardEntry[] }>(
    apiPath.leaderboard(page),
  );
  const users = loaded.data?.users ?? [];

  return (
    <Panel
      title="Leaderboard"
      actions={
        <div className="flex gap-2">
          <Button
            variant="outline"
            size="sm"
            disabled={page === 0}
            onClick={() => setParams({ page: String(page - 1) })}
          >
            Previous
          </Button>
          <Button
            variant="outline"
            size="sm"
            disabled={users.length < PAGE}
            onClick={() => setParams({ page: String(page + 1) })}
          >
            Next
          </Button>
        </div>
      }
      bodyClassName="p-0"
    >
      <div className="px-5">
        <Status loaded={loaded} />
        {loaded.data && users.length === 0 && (
          <Empty>Nobody is rated yet.</Empty>
        )}
      </div>
      {users.length > 0 && (
        <Table>
          <TableHeader>
            <TableRow className="bg-muted/30 hover:bg-muted/30">
              <TableHead className="w-14 px-5">#</TableHead>
              <TableHead>Contestant</TableHead>
              <TableHead>Tier</TableHead>
              <TableHead className="text-right">Rating</TableHead>
              <TableHead className="text-right">Peak</TableHead>
              <TableHead className="px-5 text-right">Contests</TableHead>
            </TableRow>
          </TableHeader>
          <TableBody>
            {users.map((u) => {
              const tier = ratingTier(u.rating);
              return (
                <TableRow key={u.handle}>
                  <TableCell className="px-5">
                    <Rank rank={u.rank} />
                  </TableCell>
                  <TableCell>
                    <div className="flex items-center gap-3">
                      <UserAvatar handle={u.handle} rating={u.rating} />
                      <div>
                        <UserLink handle={u.handle} rating={u.rating} />
                        {u.country_code && (
                          <div className="text-muted-foreground text-xs">
                            {u.country_code}
                          </div>
                        )}
                      </div>
                    </div>
                  </TableCell>
                  <TableCell className={tier.className}>{tier.name}</TableCell>
                  <TableCell className="text-right font-mono font-semibold tabular-nums">
                    {u.rating}
                  </TableCell>
                  <TableCell className="text-muted-foreground text-right font-mono tabular-nums">
                    {u.max_rating}
                  </TableCell>
                  <TableCell className="px-5 text-right font-mono tabular-nums">
                    {u.rated_contests}
                  </TableCell>
                </TableRow>
              );
            })}
          </TableBody>
        </Table>
      )}
    </Panel>
  );
}
