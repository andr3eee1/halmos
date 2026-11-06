import { Plus, Search } from "lucide-react";
import { useState } from "react";
import { Link, useNavigate } from "react-router-dom";

import type { AdminProblemRow } from "@/api";
import { Empty, Panel, Status, useApi } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";

import { KindBadge, PageHeader, TABLE, ago } from "./shared";

export function AdminProblemsPage() {
  const [q, setQ] = useState("");
  const navigate = useNavigate();
  const loaded = useApi<{ problems: AdminProblemRow[] }>(
    `/admin/problems?q=${encodeURIComponent(q.trim())}`,
  );
  const list = loaded.data?.problems ?? [];
  return (
    <>
      <PageHeader
        title="Problems"
        description="Every problem, public or private. Open one to edit it, its checking and its checkpoints."
        actions={
          <Button asChild size="sm">
            <Link to="/admin/problems/new">
              <Plus /> New problem
            </Link>
          </Button>
        }
      />
      <div className="relative max-w-sm">
        <Search className="text-muted-foreground absolute top-2.5 left-3 size-4" />
        <Input
          className="pl-9"
          placeholder="Search by title or slug"
          aria-label="Search problems"
          value={q}
          onChange={(e) => setQ(e.target.value)}
        />
      </div>
      <Panel bodyClassName="p-0">
        <Status loaded={loaded} />
        {loaded.data && list.length === 0 ? (
          <div className="px-5">
            <Empty>No problems match.</Empty>
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  <th>Problem</th>
                  <th>Kind</th>
                  <th>Checking</th>
                  <th className="text-right">Rating</th>
                  <th className="text-right">Submissions</th>
                  <th className="text-right">Solved by</th>
                  <th className="text-right">Updated</th>
                </tr>
              </thead>
              <tbody>
                {list.map((p) => (
                  <tr
                    key={p.slug}
                    className="hover:bg-muted/40 cursor-pointer"
                    onClick={() => navigate(`/admin/problems/${p.slug}`)}
                  >
                    <td>
                      <Link
                        to={`/admin/problems/${p.slug}`}
                        className="font-medium hover:underline"
                        onClick={(e) => e.stopPropagation()}
                      >
                        {p.title}
                      </Link>
                      <div className="text-muted-foreground font-mono text-xs">
                        {p.slug}
                        {!p.is_public && (
                          <Badge
                            variant="outline"
                            className="ml-2 font-sans font-normal"
                          >
                            private
                          </Badge>
                        )}
                      </div>
                    </td>
                    <td>
                      <KindBadge kind={p.kind} />
                    </td>
                    <td className="text-muted-foreground text-xs">
                      {p.kind === "proof"
                        ? p.auto_checked
                          ? `automatic · ${p.checkpoints} milestones`
                          : "by reviewers"
                        : p.kind === "numeric"
                          ? `solver${p.checkpoints ? ` · ${p.checkpoints} checkpoints` : ""}`
                          : `${p.checkpoints} checkpoints`}
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {p.difficulty ?? "—"}
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {p.submissions}
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {p.solvers}
                    </td>
                    <td className="text-muted-foreground text-right">
                      {ago(p.updated_at)}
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
