import { Link } from "react-router-dom";
import { apiPath } from "@/paths";

import type { Contest } from "@/api";
import { Countdown, Empty, Panel, Status, useApi } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import {
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableHeader,
  TableRow,
} from "@/components/ui/table";
import { formatDateTime, formatDuration } from "@/format";

function length(c: Contest): string {
  const secs =
    (new Date(c.ends_at).getTime() - new Date(c.starts_at).getTime()) / 1000;
  return formatDuration(secs);
}

export function StatusBadge({ status }: { status: Contest["status"] }) {
  if (status === "running") {
    return (
      <Badge variant="outline" className="gap-1.5 text-ok">
        <span className="size-1.5 rounded-full bg-ok" />
        Running
      </Badge>
    );
  }
  return (
    <Badge variant="outline" className="text-muted-foreground font-normal">
      {status === "upcoming" ? "Upcoming" : "Ended"}
    </Badge>
  );
}

function ContestTable({ contests }: { contests: Contest[] }) {
  return (
    <Table>
      <TableHeader>
        <TableRow className="bg-muted/30 hover:bg-muted/30">
          <TableHead className="px-5">Contest</TableHead>
          <TableHead>Status</TableHead>
          <TableHead>Start</TableHead>
          <TableHead className="text-right">Length</TableHead>
          <TableHead className="text-right">Registered</TableHead>
          <TableHead className="px-5 text-right" />
        </TableRow>
      </TableHeader>
      <TableBody>
        {contests.map((c) => (
          <TableRow key={c.slug}>
            <TableCell className="px-5">
              <Link
                to={`/contests/${c.slug}`}
                className="font-medium hover:underline"
              >
                {c.title}
              </Link>
              {c.is_rated && (
                <span className="text-muted-foreground ml-2 text-xs">
                  rated
                </span>
              )}
              {!c.is_published && (
                <Badge variant="outline" className="ml-2 text-warn">
                  draft
                </Badge>
              )}
            </TableCell>
            <TableCell>
              <StatusBadge status={c.status} />
            </TableCell>
            <TableCell className="text-muted-foreground">
              {formatDateTime(c.starts_at)}
            </TableCell>
            <TableCell className="text-right font-mono tabular-nums">
              {length(c)}
            </TableCell>
            <TableCell className="text-right font-mono tabular-nums">
              {c.registrants}
            </TableCell>
            <TableCell className="px-5 text-right">
              {c.status === "running" && (
                <Countdown target={c.ends_at} label="ends in" />
              )}
              {c.status === "upcoming" && (
                <Countdown target={c.starts_at} label="starts in" />
              )}
              {c.status === "ended" && (
                <Link
                  to={`/contests/${c.slug}/standings`}
                  className="text-muted-foreground hover:text-foreground"
                >
                  Standings
                </Link>
              )}
            </TableCell>
          </TableRow>
        ))}
      </TableBody>
    </Table>
  );
}

export function ContestsPage() {
  const loaded = useApi<{ contests: Contest[] }>(apiPath.contests());
  const all = loaded.data?.contests ?? [];
  const active = all
    .filter((c) => c.status !== "ended")
    .sort((a, b) => a.starts_at.localeCompare(b.starts_at));
  const past = all.filter((c) => c.status === "ended");

  return (
    <>
      <Status loaded={loaded} />
      <Panel title="Running and upcoming" bodyClassName="p-0">
        {active.length === 0 ? (
          <div className="px-5">
            <Empty>Nothing scheduled.</Empty>
          </div>
        ) : (
          <ContestTable contests={active} />
        )}
      </Panel>
      <Panel title="Past contests" bodyClassName="p-0">
        {past.length === 0 ? (
          <div className="px-5">
            <Empty>No past contests.</Empty>
          </div>
        ) : (
          <ContestTable contests={past} />
        )}
      </Panel>
    </>
  );
}
