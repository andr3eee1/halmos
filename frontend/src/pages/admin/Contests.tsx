import { Plus } from "lucide-react";
import { Link, useNavigate } from "react-router-dom";

import type { Contest } from "@/api";
import { Empty, Panel, Status, useApi } from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { formatDateTime } from "@/format";
import { cn } from "@/lib/utils";

import { PageHeader, TABLE } from "./shared";

export function ContestStatusBadge({ c }: { c: Contest }) {
  return (
    <Badge
      variant="outline"
      className={cn(
        "font-normal",
        c.status === "running" && "text-ok",
        c.status === "ended" && "text-muted-foreground",
      )}
    >
      {c.status}
    </Badge>
  );
}

export function AdminContestsPage() {
  const navigate = useNavigate();
  const loaded = useApi<{ contests: Contest[] }>("/contests");
  const list = loaded.data?.contests ?? [];
  return (
    <>
      <PageHeader
        title="Contests"
        description="Published and draft contests. Open one to edit its schedule and problem set."
        actions={
          <Button asChild size="sm">
            <Link to="/admin/contests/new">
              <Plus /> New contest
            </Link>
          </Button>
        }
      />
      <Panel bodyClassName="p-0">
        <Status loaded={loaded} />
        {loaded.data && list.length === 0 ? (
          <div className="px-5">
            <Empty>No contests yet.</Empty>
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  <th>Contest</th>
                  <th>Status</th>
                  <th>Starts</th>
                  <th>Ends</th>
                  <th className="text-right">Registered</th>
                </tr>
              </thead>
              <tbody>
                {list.map((c) => (
                  <tr
                    key={c.slug}
                    className="hover:bg-muted/40 cursor-pointer"
                    onClick={() => navigate(`/admin/contests/${c.slug}`)}
                  >
                    <td>
                      <Link
                        to={`/admin/contests/${c.slug}`}
                        className="font-medium hover:underline"
                        onClick={(e) => e.stopPropagation()}
                      >
                        {c.title}
                      </Link>
                      <div className="text-muted-foreground flex flex-wrap items-center gap-2 font-mono text-xs">
                        {c.slug}
                        {!c.is_published && (
                          <Badge
                            variant="outline"
                            className="font-sans font-normal"
                          >
                            draft
                          </Badge>
                        )}
                        {c.is_rated && (
                          <Badge
                            variant="outline"
                            className="font-sans font-normal"
                          >
                            rated
                          </Badge>
                        )}
                      </div>
                    </td>
                    <td>
                      <ContestStatusBadge c={c} />
                    </td>
                    <td className="text-muted-foreground whitespace-nowrap">
                      {formatDateTime(c.starts_at)}
                    </td>
                    <td className="text-muted-foreground whitespace-nowrap">
                      {formatDateTime(c.ends_at)}
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {c.registrants}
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
