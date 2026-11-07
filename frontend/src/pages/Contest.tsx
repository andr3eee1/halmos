import { useState } from "react";
import { Link, useParams } from "react-router-dom";
import { apiPath } from "@/paths";

import { api, type Contest } from "@/api";
import { useAuth } from "@/auth";
import {
  Countdown,
  Empty,
  ErrorText,
  Panel,
  Status,
  Typst,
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
import { formatDateTime, formatDuration } from "@/format";
import { StatusBadge } from "@/pages/Contests";

export function ContestPage() {
  const { slug = "" } = useParams();
  const { user } = useAuth();
  const loaded = useApi<{ contest: Contest }>(apiPath.contest(slug));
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
      <section className="flex flex-wrap items-end justify-between gap-6 border-b pb-8">
        <div>
          <StatusBadge status={c.status} />
          <h1 className="mt-3 font-serif text-4xl font-medium tracking-tight">
            {c.title}
          </h1>
          <p className="text-muted-foreground mt-2 text-sm">
            {formatDateTime(c.starts_at)} · {formatDuration(length)} ·{" "}
            {c.registrants} registered
            {c.is_rated && " · rated"}
            {c.freeze_at && (
              <> · scoreboard freezes {formatDateTime(c.freeze_at)}</>
            )}
          </p>
        </div>
        <div className="flex flex-wrap items-center gap-3">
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
          {user && c.status !== "ended" && (
            <Button
              variant={c.registered ? "outline" : "default"}
              onClick={toggleRegistration}
              disabled={busy || (c.registered && c.status === "running")}
            >
              {c.registered ? "Registered ✓" : "Register"}
            </Button>
          )}
          {!user && c.status !== "ended" && (
            <Button asChild>
              <Link to="/login">Sign in to register</Link>
            </Button>
          )}
          <Button asChild variant="outline">
            <Link to={`/contests/${slug}/standings`}>Standings</Link>
          </Button>
        </div>
        <ErrorText error={error} />
      </section>

      {c.description_typst && (
        <Panel>
          <Typst source={c.description_typst} />
        </Panel>
      )}

      <Panel title="Problems" bodyClassName="p-0">
        {!c.problems ? (
          <div className="px-5">
            <Empty>The problems are revealed when the contest starts.</Empty>
          </div>
        ) : c.problems.length === 0 ? (
          <div className="px-5">
            <Empty>No problems yet.</Empty>
          </div>
        ) : (
          <Table>
            <TableHeader>
              <TableRow className="bg-muted/30 hover:bg-muted/30">
                <TableHead className="w-14 px-5">#</TableHead>
                <TableHead>Problem</TableHead>
                <TableHead>Kind</TableHead>
                <TableHead className="px-5 text-right">Points</TableHead>
              </TableRow>
            </TableHeader>
            <TableBody>
              {c.problems.map((p) => (
                <TableRow key={p.label}>
                  <TableCell className="px-5 font-mono font-semibold">
                    {p.label}
                  </TableCell>
                  <TableCell>
                    <Link
                      to={`/problems/${p.slug}?contest=${slug}`}
                      className="font-medium hover:underline"
                    >
                      {p.title}
                    </Link>
                  </TableCell>
                  <TableCell className="text-muted-foreground">
                    {p.kind}
                  </TableCell>
                  <TableCell className="px-5 text-right font-mono tabular-nums">
                    {p.points}
                  </TableCell>
                </TableRow>
              ))}
            </TableBody>
          </Table>
        )}
      </Panel>
    </>
  );
}
