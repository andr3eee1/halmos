import { useRef } from "react";
import { Link, useParams, useSearchParams } from "react-router-dom";

import type { Cell, Contest, Standings } from "@/api";
import { isStaff, useAuth } from "@/auth";
import {
  Empty,
  Panel,
  Qed,
  Rank,
  Status,
  UserLink,
  useApi,
} from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from "@/components/ui/table";
import { useLiveEvents } from "@/events";
import { formatDuration } from "@/format";
import { cn } from "@/lib/utils";

function CellView({ cell }: { cell?: Cell }) {
  if (!cell) {
    return <TableCell className="cell" />;
  }
  if (cell.score7 === 7) {
    return (
      <TableCell className="cell solved" title={`${cell.points} points`}>
        <Qed />
        {cell.wrong > 0 && <sup className="ml-0.5">+{cell.wrong}</sup>}
        <div className="text-muted-foreground text-[11px]">
          {formatDuration(cell.solved_at ?? 0)}
        </div>
      </TableCell>
    );
  }
  if (cell.score7 > 0) {
    return (
      <TableCell className="cell partial" title={`${cell.points} points`}>
        {cell.score7}/7
        {cell.wrong > 0 && (
          <div className="text-muted-foreground text-[11px]">−{cell.wrong}</div>
        )}
      </TableCell>
    );
  }
  return <TableCell className="cell wrong">−{cell.wrong}</TableCell>;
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
  useStandingsChanged(contest.data?.contest.id, () => {
    if (timer.current === undefined) {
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
          {c ? (
            <Link to={`/contests/${slug}`} className="hover:underline">
              {c.title}
            </Link>
          ) : (
            slug
          )}{" "}
          <span className="text-muted-foreground font-normal">standings</span>
        </>
      }
      actions={
        <>
          {s?.final && (
            <Badge variant="outline" className="font-normal">
              final
            </Badge>
          )}
          {s?.frozen && (
            <Badge variant="outline" className="text-amber-400">
              frozen
            </Badge>
          )}
          {isStaff(user) && (
            <Button
              variant="ghost"
              size="sm"
              onClick={() => setQuery(live ? {} : { view: "live" })}
            >
              {live ? "Public view" : "Live view (staff)"}
            </Button>
          )}
        </>
      }
      bodyClassName="p-0"
    >
      <div className="px-5">
        <Status loaded={board} />
        {s && s.rows.length === 0 && <Empty>No judged submissions yet.</Empty>}
      </div>
      {s && s.rows.length > 0 && (
        <Table className="standings">
          <TableHeader>
            <TableRow className="bg-muted/30 hover:bg-muted/30">
              <TableHead className="w-14 px-5">#</TableHead>
              <TableHead>Contestant</TableHead>
              <TableHead className="w-20 text-right">Score</TableHead>
              <TableHead className="w-24 text-right">Penalty</TableHead>
              {problems.map((p) => (
                <TableHead
                  key={p.label}
                  className="text-center"
                  title={p.title}
                >
                  <Link
                    to={`/problems/${p.slug}?contest=${slug}`}
                    className="font-mono font-semibold hover:underline"
                  >
                    {p.label}
                  </Link>
                  <div className="text-muted-foreground font-mono text-[11px] font-normal">
                    {p.points}
                  </div>
                </TableHead>
              ))}
            </TableRow>
          </TableHeader>
          <TableBody>
            {s.rows.map((r) => (
              <TableRow
                key={r.user_id}
                className={cn(r.handle === user?.handle && "me")}
              >
                <TableCell className="px-5">
                  <Rank rank={r.rank} />
                </TableCell>
                <TableCell>
                  <UserLink handle={r.handle} />
                </TableCell>
                <TableCell className="num strong text-right font-mono font-semibold tabular-nums">
                  {r.score}
                </TableCell>
                <TableCell className="text-muted-foreground text-right font-mono tabular-nums">
                  {formatDuration(r.penalty)}
                </TableCell>
                {problems.map((p) => (
                  <CellView key={p.label} cell={r.cells[p.label]} />
                ))}
              </TableRow>
            ))}
          </TableBody>
        </Table>
      )}
    </Panel>
  );
}

// Runs `fn` whenever the scoreboard of `contestId` changes.
function useStandingsChanged(contestId: number | undefined, fn: () => void) {
  useLiveEvents((e) => {
    if (e.type === "standings" && e.contest_id === contestId) {
      fn();
    }
  });
}
