import { Link, useSearchParams } from "react-router-dom";

import type { ProblemSummary } from "@/api";
import { Empty, Panel, Status, useApi } from "@/components/common";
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

export function ProblemsPage() {
  const [params, setParams] = useSearchParams();
  const tag = params.get("tag") ?? "";
  const loaded = useApi<{ problems: ProblemSummary[] }>(
    `/problems?limit=100${tag ? `&tag=${encodeURIComponent(tag)}` : ""}`,
  );
  const problems = loaded.data?.problems ?? [];

  return (
    <Panel
      title="Problems"
      actions={
        tag && (
          <Button variant="ghost" size="sm" onClick={() => setParams({})}>
            Clear “{tag}”
          </Button>
        )
      }
      bodyClassName="p-0"
    >
      <div className="px-5">
        <Status loaded={loaded} />
        {loaded.data && problems.length === 0 && (
          <Empty>No public problems yet.</Empty>
        )}
      </div>
      {problems.length > 0 && (
        <Table>
          <TableHeader>
            <TableRow className="bg-muted/30 hover:bg-muted/30">
              <TableHead className="px-5">Problem</TableHead>
              <TableHead>Kind</TableHead>
              <TableHead>Tags</TableHead>
              <TableHead className="text-right">Difficulty</TableHead>
              <TableHead className="px-5 text-right">Solvers</TableHead>
            </TableRow>
          </TableHeader>
          <TableBody>
            {problems.map((p) => (
              <TableRow key={p.slug}>
                <TableCell className="px-5">
                  <Link
                    to={`/problems/${p.slug}`}
                    className="font-medium hover:underline"
                  >
                    {p.title}
                  </Link>
                </TableCell>
                <TableCell className="text-muted-foreground">
                  {p.kind}
                </TableCell>
                <TableCell>
                  <div className="flex flex-wrap gap-1.5">
                    {p.tags.map((t) => (
                      <button key={t} onClick={() => setParams({ tag: t })}>
                        <Badge
                          variant="outline"
                          className="text-muted-foreground hover:text-foreground font-normal"
                        >
                          {t}
                        </Badge>
                      </button>
                    ))}
                  </div>
                </TableCell>
                <TableCell className="text-right font-mono tabular-nums">
                  {p.difficulty ?? "–"}
                </TableCell>
                <TableCell className="px-5 text-right font-mono tabular-nums">
                  {p.solvers}
                </TableCell>
              </TableRow>
            ))}
          </TableBody>
        </Table>
      )}
    </Panel>
  );
}
