import { RefreshCw, RotateCcw } from "lucide-react";
import { useEffect, useState } from "react";
import { Link, useSearchParams } from "react-router-dom";

import { api, type AdminSubmissionRow, type Verdict } from "@/api";
import { useAuth } from "@/auth";
import { Empty, Panel, Status, VerdictBadge } from "@/components/common";
import { Button } from "@/components/ui/button";
import { Checkbox } from "@/components/ui/checkbox";
import { Input } from "@/components/ui/input";
import { VERDICT_LABEL } from "@/format";

import { PageHeader, Result, Select, TABLE, ago, useAction } from "./shared";

const FILTERS = ["status", "verdict", "kind", "problem", "user", "contest"];

export function AdminSubmissionsPage() {
  const { user } = useAuth();
  const admin = user?.role === "admin";
  const [params, setParams] = useSearchParams();
  const [rows, setRows] = useState<AdminSubmissionRow[]>([]);
  const [next, setNext] = useState<number | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<Error | null>(null);
  const [selected, setSelected] = useState<Set<number>>(new Set());
  const [nonce, setNonce] = useState(0);
  const action = useAction();
  const query = FILTERS.map((k) => [k, params.get(k) ?? ""])
    .filter(([, v]) => v !== "")
    .map(([k, v]) => `${k}=${encodeURIComponent(v)}`)
    .join("&");

  async function load(before?: number) {
    setLoading(true);
    try {
      const r = await api.get<{
        submissions: AdminSubmissionRow[];
        next_before: number | null;
      }>(
        `/admin/submissions?limit=50${query ? `&${query}` : ""}${before ? `&before=${before}` : ""}`,
      );
      setRows((cur) => (before ? [...cur, ...r.submissions] : r.submissions));
      setNext(r.next_before);
      setError(null);
    } catch (e) {
      setError(e as Error);
    } finally {
      setLoading(false);
    }
  }

  useEffect(() => {
    setSelected(new Set());
    load();
  }, [query, nonce]);

  function setFilter(k: string, v: string) {
    const p = new URLSearchParams(params);
    if (v) {
      p.set(k, v);
    } else {
      p.delete(k);
    }
    setParams(p, { replace: true });
  }

  function toggle(id: number) {
    setSelected((cur) => {
      const s = new Set(cur);
      if (s.has(id)) {
        s.delete(id);
      } else {
        s.add(id);
      }
      return s;
    });
  }

  async function rejudge(ids: number[]) {
    await action.run(async () => {
      const r = await api.post<{ requeued: number }>(
        "/admin/submissions/rejudge",
        { ids },
      );
      setSelected(new Set());
      setNonce((n) => n + 1);
      return `${r.requeued} of ${ids.length} re-queued${r.requeued < ids.length ? " (the rest are still being judged)" : ""}.`;
    });
  }

  const allChecked = rows.length > 0 && rows.every((r) => selected.has(r.id));

  return (
    <>
      <PageHeader
        title="Submissions"
        description="Everyone's submissions, newest first."
        actions={
          <Button
            variant="outline"
            size="sm"
            onClick={() => setNonce((n) => n + 1)}
          >
            <RefreshCw /> Refresh
          </Button>
        }
      />

      <div className="grid gap-3 sm:grid-cols-3 lg:grid-cols-6">
        <Select
          aria-label="Status"
          value={params.get("status") ?? ""}
          onChange={(e) => setFilter("status", e.target.value)}
        >
          <option value="">Any status</option>
          <option value="queued">Queued</option>
          <option value="judging">Judging</option>
          <option value="judged">Judged</option>
          <option value="review">In review</option>
        </Select>
        <Select
          aria-label="Verdict"
          value={params.get("verdict") ?? ""}
          onChange={(e) => setFilter("verdict", e.target.value)}
        >
          <option value="">Any verdict</option>
          {(Object.keys(VERDICT_LABEL) as Verdict[]).map((v) => (
            <option key={v} value={v}>
              {VERDICT_LABEL[v]}
            </option>
          ))}
        </Select>
        <Select
          aria-label="Kind"
          value={params.get("kind") ?? ""}
          onChange={(e) => setFilter("kind", e.target.value)}
        >
          <option value="">Any kind</option>
          <option value="answer">Answer</option>
          <option value="checkpoint">Checkpoint</option>
          <option value="proof">Proof</option>
        </Select>
        {(["problem", "user", "contest"] as const).map((k) => (
          <Input
            key={k}
            aria-label={`Filter by ${k}`}
            placeholder={
              k === "user"
                ? "Handle"
                : `${k[0].toUpperCase()}${k.slice(1)} slug`
            }
            defaultValue={params.get(k) ?? ""}
            onKeyDown={(e) => {
              if (e.key === "Enter") {
                setFilter(k, e.currentTarget.value.trim());
              }
            }}
            onBlur={(e) => setFilter(k, e.currentTarget.value.trim())}
          />
        ))}
      </div>

      {admin && selected.size > 0 && (
        <div className="bg-muted/40 flex flex-wrap items-center gap-3 rounded-md border px-4 py-2.5 text-sm">
          <span>{selected.size} selected</span>
          <Button
            size="sm"
            onClick={() => rejudge([...selected])}
            disabled={action.busy}
          >
            <RotateCcw /> Rejudge selected
          </Button>
          <Button
            size="sm"
            variant="ghost"
            onClick={() => setSelected(new Set())}
          >
            Clear
          </Button>
        </div>
      )}
      <Result action={action} />

      <Panel bodyClassName="p-0">
        {error && (
          <div className="px-5 py-3">
            <Status
              loaded={{ data: null, error, loading: false, reload: () => {} }}
            />
          </div>
        )}
        {!loading && rows.length === 0 ? (
          <div className="px-5">
            <Empty>No submissions match.</Empty>
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  {admin && (
                    <th className="w-8">
                      <Checkbox
                        checked={allChecked}
                        onCheckedChange={() =>
                          setSelected(
                            allChecked
                              ? new Set()
                              : new Set(rows.map((r) => r.id)),
                          )
                        }
                        aria-label="Select all"
                      />
                    </th>
                  )}
                  <th className="w-16">#</th>
                  <th>Contestant</th>
                  <th>Problem</th>
                  <th>Kind</th>
                  <th>Verdict</th>
                  <th className="text-right">Attempt</th>
                  <th className="text-right">Submitted</th>
                  {admin && <th />}
                </tr>
              </thead>
              <tbody>
                {rows.map((s) => (
                  <tr key={s.id} data-id={s.id}>
                    {admin && (
                      <td>
                        <Checkbox
                          checked={selected.has(s.id)}
                          onCheckedChange={() => toggle(s.id)}
                          aria-label={`Select submission ${s.id}`}
                        />
                      </td>
                    )}
                    <td className="font-mono">
                      <Link
                        to={
                          s.kind === "proof" && s.status === "review"
                            ? `/admin/review/${s.id}`
                            : `/submissions/${s.id}`
                        }
                        className="hover:underline"
                      >
                        {s.id}
                      </Link>
                    </td>
                    <td>
                      <Link
                        to={`/users/${s.handle}`}
                        className="hover:underline"
                      >
                        {s.handle}
                      </Link>
                    </td>
                    <td>
                      <div className="max-w-56 truncate">{s.problem_title}</div>
                      <div className="text-muted-foreground max-w-56 truncate font-mono text-xs">
                        {s.problem}
                        {s.contest && ` · ${s.contest}`}
                      </div>
                    </td>
                    <td className="text-muted-foreground">{s.kind}</td>
                    <td>
                      <VerdictBadge s={s} />
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {s.attempt}
                    </td>
                    <td className="text-muted-foreground text-right whitespace-nowrap">
                      {ago(s.created_at)}
                    </td>
                    {admin && (
                      <td className="text-right">
                        <Button
                          variant="ghost"
                          size="sm"
                          onClick={() => rejudge([s.id])}
                          disabled={action.busy}
                          aria-label={`Rejudge submission ${s.id}`}
                        >
                          <RotateCcw />
                        </Button>
                      </td>
                    )}
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </Panel>
      {next && (
        <div>
          <Button
            variant="outline"
            onClick={() => load(next)}
            disabled={loading}
          >
            Load older
          </Button>
        </div>
      )}
    </>
  );
}
