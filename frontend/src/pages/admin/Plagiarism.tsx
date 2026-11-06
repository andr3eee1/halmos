import { Check } from "lucide-react";
import { Link, Navigate } from "react-router-dom";

import { api, type PlagiarismReport } from "@/api";
import { useAuth } from "@/auth";
import { Panel, Status, useApi } from "@/components/common";
import { Button } from "@/components/ui/button";

import { PageHeader, Result, TABLE, ago, useAction } from "./shared";

export function PlagiarismPage() {
  const { user } = useAuth();
  const admin = user?.role === "admin";
  const reports = useApi<{ reports: PlagiarismReport[] }>(
    admin ? "/admin/plagiarism" : null,
  );
  const action = useAction();
  if (!admin) {
    return <Navigate to="/admin" replace />;
  }
  const list = reports.data?.reports ?? [];

  async function decide(
    r: PlagiarismReport,
    status: "confirmed" | "dismissed",
  ) {
    await action.run(async () => {
      await api.post(`/admin/plagiarism/${r.id}`, { status });
      reports.reload();
      return `Report ${r.id} ${status}.`;
    });
  }

  return (
    <>
      <PageHeader
        title="Plagiarism"
        description="Pairs of closed forms whose expression trees are nearly identical. Compare both submissions before deciding."
      />
      <Result action={action} />
      <Panel bodyClassName="p-0">
        <Status loaded={reports} />
        {reports.data && list.length === 0 ? (
          <div className="flex items-center gap-2 px-5 py-6 text-sm">
            <Check className="text-ok size-4" /> Nothing flagged.
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  <th>Problem</th>
                  <th>Pair</th>
                  <th className="text-right">Edit distance</th>
                  <th className="text-right">Similarity</th>
                  <th className="text-right">Flagged</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {list.map((r) => (
                  <tr key={r.id}>
                    <td className="font-mono text-xs">{r.problem}</td>
                    <td>
                      <Link
                        to={`/submissions/${r.submission_a}`}
                        className="hover:underline"
                      >
                        {r.handle_a} #{r.submission_a}
                      </Link>
                      <span className="text-muted-foreground mx-2">↔</span>
                      <Link
                        to={`/submissions/${r.submission_b}`}
                        className="hover:underline"
                      >
                        {r.handle_b} #{r.submission_b}
                      </Link>
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {r.tree_edit_distance}
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {(r.similarity * 100).toFixed(0)}%
                    </td>
                    <td className="text-muted-foreground text-right">
                      {ago(r.created_at)}
                    </td>
                    <td className="text-right whitespace-nowrap">
                      <Button
                        variant="ghost"
                        size="sm"
                        className="text-bad"
                        onClick={() => decide(r, "confirmed")}
                        disabled={action.busy}
                      >
                        Confirm
                      </Button>
                      <Button
                        variant="ghost"
                        size="sm"
                        onClick={() => decide(r, "dismissed")}
                        disabled={action.busy}
                      >
                        Dismiss
                      </Button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </Panel>
    </>
  );
}
