import { Link } from "react-router-dom";

import type { Contest, LeaderboardEntry } from "@/api";
import {
  Countdown,
  Empty,
  Panel,
  Qed,
  Rank,
  Tex,
  UserAvatar,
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
import { formatDateTime } from "@/format";

// A worked example of what the judge does, rendered from real components.
function VerdictDemo() {
  return (
    <div className="bg-card rounded-md border">
      <div className="text-muted-foreground border-b px-4 py-2.5 font-mono text-xs">
        checkpoint 1 · sum of squares
      </div>
      <div className="space-y-3 px-4 py-4">
        <div className="text-muted-foreground text-xs">Reference</div>
        <div className="text-base">
          <Tex latex="\sum_{k=1}^{n} k^{2}" />
        </div>
        <div className="text-muted-foreground text-xs">Submitted</div>
        <code className="block font-mono text-sm">(2n^3 + 3n^2 + n)/6</code>
        <div className="bg-muted/40 rounded-md px-3 py-2 text-base">
          <Tex latex="\frac{2n^{3} + 3n^{2} + n}{6}" />
        </div>
        <div className="flex items-center justify-between border-t pt-3 text-xs">
          <span className="text-muted-foreground">
            equal at 24 random points of F<sub>p</sub>
          </span>
          <Badge variant="outline" className="v-halmos gap-1.5">
            HALMOS <Qed />
          </Badge>
        </div>
      </div>
    </div>
  );
}

export function HomePage() {
  const contests = useApi<{ contests: Contest[] }>("/contests");
  const top = useApi<{ users: LeaderboardEntry[] }>("/leaderboard?limit=10");
  const live = (contests.data?.contests ?? []).filter(
    (c) => c.status !== "ended",
  );
  const users = top.data?.users ?? [];

  return (
    <div className="flex flex-col gap-10">
      <section className="grid gap-10 border-b pb-12 md:grid-cols-[1.35fr_1fr] md:items-center">
        <div>
          <p className="text-muted-foreground mb-5 font-mono text-xs tracking-widest uppercase">
            Competitive mathematics
          </p>
          <h1 className="font-serif text-5xl leading-[1.05] font-medium tracking-tight md:text-6xl">
            Mathematics, judged to the last <Qed />
          </h1>
          <p className="text-muted-foreground mt-6 max-w-xl text-[15px] leading-relaxed">
            Every contestant gets their own parameters. Closed forms are checked
            for equivalence over a finite field in milliseconds, and rated
            rounds feed an Elo-MMR ladder. A perfect 7/7 is a{" "}
            <span className="text-foreground font-medium">HALMOS</span>.
          </p>
          <div className="mt-8 flex gap-3">
            <Button asChild>
              <Link to="/contests">Enter a contest</Link>
            </Button>
            <Button asChild variant="outline">
              <Link to="/problems">Practise problems</Link>
            </Button>
          </div>
        </div>
        <VerdictDemo />
      </section>

      <div className="grid items-start gap-6 md:grid-cols-2">
        <Panel
          title="Running and upcoming"
          actions={
            <Link
              to="/contests"
              className="text-muted-foreground hover:text-foreground"
            >
              All contests
            </Link>
          }
          bodyClassName="p-0"
        >
          {live.length === 0 ? (
            <div className="px-5">
              <Empty>No contests scheduled right now.</Empty>
            </div>
          ) : (
            <Table>
              <TableBody>
                {live.map((c) => (
                  <TableRow key={c.slug}>
                    <TableCell className="px-5">
                      <Link
                        to={`/contests/${c.slug}`}
                        className="font-medium hover:underline"
                      >
                        {c.title}
                      </Link>
                      {c.is_rated && (
                        <Badge
                          variant="outline"
                          className="text-muted-foreground ml-2 font-normal"
                        >
                          rated
                        </Badge>
                      )}
                    </TableCell>
                    <TableCell className="px-5 text-right">
                      {c.status === "running" ? (
                        <Countdown target={c.ends_at} label="ends in" />
                      ) : (
                        <span className="text-muted-foreground">
                          {formatDateTime(c.starts_at)}
                        </span>
                      )}
                    </TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          )}
        </Panel>

        <Panel
          title="Top rated"
          actions={
            <Link
              to="/leaderboard"
              className="text-muted-foreground hover:text-foreground"
            >
              Leaderboard
            </Link>
          }
          bodyClassName="p-0"
        >
          {users.length === 0 ? (
            <div className="px-5">
              <Empty>No rated contests yet.</Empty>
            </div>
          ) : (
            <Table>
              <TableHeader>
                <TableRow className="bg-muted/30 hover:bg-muted/30">
                  <TableHead className="w-12 px-5">#</TableHead>
                  <TableHead>Contestant</TableHead>
                  <TableHead className="px-5 text-right">Rating</TableHead>
                </TableRow>
              </TableHeader>
              <TableBody>
                {users.map((u) => (
                  <TableRow key={u.handle}>
                    <TableCell className="px-5">
                      <Rank rank={u.rank} />
                    </TableCell>
                    <TableCell>
                      <div className="flex items-center gap-3">
                        <UserAvatar handle={u.handle} rating={u.rating} />
                        <UserLink handle={u.handle} rating={u.rating} />
                      </div>
                    </TableCell>
                    <TableCell className="px-5 text-right font-mono tabular-nums">
                      {u.rating}
                    </TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          )}
        </Panel>
      </div>
    </div>
  );
}
