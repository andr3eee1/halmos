import { Plus } from "lucide-react";
import { Link } from "react-router-dom";

import type { AdminOverview, Verdict } from "@/api";
import { Panel, Status, VerdictBadge, useApi } from "@/components/common";
import { Button } from "@/components/ui/button";

import { PageHeader, Stat, TABLE, ago } from "./shared";

interface Recent {
  id: number;
  handle: string;
  problem: string;
  kind: "answer" | "checkpoint" | "proof";
  status: "queued" | "judging" | "judged" | "review";
  verdict: Verdict | null;
  score: number | null;
  created_at: string;
}

export function AdminOverviewPage() {
  const loaded = useApi<{ overview: AdminOverview; recent: Recent[] }>(
    "/admin/overview",
  );
  const o = loaded.data?.overview;
  return (
    <>
      <PageHeader
        title="Overview"
        description="What needs attention, and what happened today."
        actions={
          <>
            <Button asChild variant="outline" size="sm">
              <Link to="/admin/contests/new">
                <Plus /> New contest
              </Link>
            </Button>
            <Button asChild size="sm">
              <Link to="/admin/problems/new">
                <Plus /> New problem
              </Link>
            </Button>
          </>
        }
      />
      <Status loaded={loaded} />
      {o && (
        <>
          <div className="grid gap-3 sm:grid-cols-2 xl:grid-cols-4">
            <Stat
              label="Awaiting review"
              value={o.review}
              hint="proofs the judge could not settle"
              to="/admin/review"
              tone={o.review > 0 ? "warn" : undefined}
            />
            <Stat
              label="Judge queue"
              value={o.queued + o.judging}
              hint={`${o.queued} queued · ${o.judging} judging`}
              to="/admin/submissions?status=queued"
            />
            <Stat
              label="Plagiarism flags"
              value={o.flagged}
              hint="similar answers to check"
              to="/admin/plagiarism"
              tone={o.flagged > 0 ? "bad" : undefined}
            />
            <Stat
              label="Submissions, 24 h"
              value={o.submissions_24h}
              hint={`${o.accepted_24h} HALMOS`}
              to="/admin/submissions"
            />
            <Stat
              label="Problems"
              value={o.problems}
              hint={`${o.public_problems} public · ${o.auto_checked} auto-checked proofs`}
              to="/admin/problems"
            />
            <Stat
              label="Contests"
              value={o.running_contests}
              hint={`running now · ${o.upcoming_contests} upcoming`}
              to="/admin/contests"
            />
            <Stat
              label="Users"
              value={o.users}
              hint={`${o.new_users_7d} joined this week`}
            />
          </div>

          <Panel
            title="Latest submissions"
            actions={
              <Link
                to="/admin/submissions"
                className="text-muted-foreground hover:text-foreground"
              >
                All submissions
              </Link>
            }
            bodyClassName="p-0"
          >
            <div className="overflow-x-auto">
              <table className={TABLE}>
                <thead>
                  <tr>
                    <th className="w-16">#</th>
                    <th>Contestant</th>
                    <th>Problem</th>
                    <th>Verdict</th>
                    <th className="text-right">When</th>
                  </tr>
                </thead>
                <tbody>
                  {loaded.data!.recent.map((s) => (
                    <tr key={s.id}>
                      <td className="font-mono">
                        <Link
                          to={`/submissions/${s.id}`}
                          className="hover:underline"
                        >
                          {s.id}
                        </Link>
                      </td>
                      <td>{s.handle}</td>
                      <td className="font-mono text-xs">{s.problem}</td>
                      <td>
                        <VerdictBadge s={s} />
                      </td>
                      <td className="text-muted-foreground text-right">
                        {ago(s.created_at)}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </Panel>
        </>
      )}
    </>
  );
}
