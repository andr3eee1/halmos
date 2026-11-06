import { ArrowLeft, Trash2 } from "lucide-react";
import { useEffect, useState, type FormEvent } from "react";
import { Link, useNavigate, useParams } from "react-router-dom";

import { api, type AdminProblemRow, type Contest } from "@/api";
import { useAuth } from "@/auth";
import { Empty, Panel, Status, Typst, useApi } from "@/components/common";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Switch } from "@/components/ui/switch";
import { Textarea } from "@/components/ui/textarea";

import { ContestStatusBadge } from "./Contests";
import { Field, PageHeader, Result, TABLE, useAction } from "./shared";

// <Input type="datetime-local"> works in local time without a zone.
function toLocalInput(iso: string | null): string {
  if (!iso) {
    return "";
  }
  const d = new Date(iso);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

function fromLocalInput(v: string): string | null {
  return v ? new Date(v).toISOString() : null;
}

const EMPTY = {
  slug: "",
  title: "",
  description_typst: "",
  starts_at: "",
  ends_at: "",
  freeze_at: "",
  wrong_penalty_minutes: "10",
  is_rated: true,
  is_published: false,
};

export function ContestEditPage() {
  const { slug } = useParams();
  const isNew = !slug;
  const navigate = useNavigate();
  const { user } = useAuth();
  const loaded = useApi<{ contest: Contest }>(
    isNew ? null : `/contests/${slug}`,
  );
  const problems = useApi<{ problems: AdminProblemRow[] }>("/admin/problems");
  const [f, setF] = useState(EMPTY);
  const [cp, setCp] = useState({ label: "A", problem: "", points: "100" });
  const action = useAction();
  const setAction = useAction();
  const set = (patch: Partial<typeof f>) =>
    setF((cur) => ({ ...cur, ...patch }));
  const c = loaded.data?.contest;

  useEffect(() => {
    if (c) {
      setF({
        slug: c.slug,
        title: c.title,
        description_typst: c.description_typst ?? "",
        starts_at: toLocalInput(c.starts_at),
        ends_at: toLocalInput(c.ends_at),
        freeze_at: toLocalInput(c.freeze_at),
        wrong_penalty_minutes: String(c.wrong_penalty_seconds / 60),
        is_rated: c.is_rated,
        is_published: c.is_published,
      });
      const used = new Set((c.problems ?? []).map((p) => p.label));
      const label =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ".split("").find((l) => !used.has(l)) ?? "A";
      setCp((cur) => ({ ...cur, label }));
    } else if (isNew) {
      setF(EMPTY);
    }
  }, [c, isNew]);

  async function save(e: FormEvent) {
    e.preventDefault();
    await action.run(async () => {
      const body = {
        slug: f.slug,
        title: f.title,
        description_typst: f.description_typst,
        starts_at: fromLocalInput(f.starts_at),
        ends_at: fromLocalInput(f.ends_at),
        freeze_at: fromLocalInput(f.freeze_at),
        wrong_penalty_seconds: Math.round(Number(f.wrong_penalty_minutes) * 60),
        is_rated: f.is_rated,
        is_published: f.is_published,
      };
      if (isNew) {
        await api.post("/admin/contests", body);
        navigate(`/admin/contests/${f.slug}`, { replace: true });
        return "Created. Add problems below.";
      }
      await api.put(`/admin/contests/${slug}`, body);
      loaded.reload();
      return "Saved.";
    });
  }

  async function addProblem(e: FormEvent) {
    e.preventDefault();
    await setAction.run(async () => {
      await api.put(`/admin/contests/${slug}/problems/${cp.label}`, {
        problem: cp.problem,
        points: Number(cp.points),
      });
      loaded.reload();
      setCp((cur) => ({ ...cur, problem: "" }));
      return `Problem ${cp.label} set.`;
    });
  }

  async function removeProblem(label: string) {
    if (!window.confirm(`Remove problem ${label} from the contest?`)) {
      return;
    }
    await setAction.run(async () => {
      await api.del(`/admin/contests/${slug}/problems/${label}`);
      loaded.reload();
      return `Problem ${label} removed.`;
    });
  }

  async function finalize() {
    await setAction.run(async () => {
      const r = await api.post<{
        contestants: number;
        ratings_queued: boolean;
      }>(`/admin/contests/${slug}/finalize`);
      loaded.reload();
      return `Finalized ${r.contestants} contestants${r.ratings_queued ? "; ratings queued" : ""}.`;
    });
  }

  if (!isNew && !c) {
    return <Status loaded={loaded} />;
  }

  return (
    <>
      <div>
        <Link
          to="/admin/contests"
          className="text-muted-foreground hover:text-foreground mb-3 inline-flex items-center gap-1.5 text-sm"
        >
          <ArrowLeft className="size-4" /> Contests
        </Link>
        <PageHeader
          title={
            isNew ? (
              "New contest"
            ) : (
              <span className="flex items-center gap-3">
                {c!.title} <ContestStatusBadge c={c!} />
              </span>
            )
          }
          description={isNew ? "Schedule it, then add problems." : slug}
          actions={
            !isNew && (
              <>
                <Button asChild variant="outline" size="sm">
                  <Link to={`/admin/submissions?contest=${slug}`}>
                    Submissions
                  </Link>
                </Button>
                <Button asChild variant="outline" size="sm">
                  <Link to={`/contests/${slug}/standings`}>Standings</Link>
                </Button>
                <Button asChild variant="outline" size="sm">
                  <Link to={`/contests/${slug}`}>Open contest</Link>
                </Button>
              </>
            )
          }
        />
      </div>

      <form onSubmit={save}>
        <Panel title="Schedule">
          <div className="grid gap-4 sm:grid-cols-2 lg:grid-cols-3">
            <Field label="Slug">
              <Input
                value={f.slug}
                onChange={(e) => set({ slug: e.target.value })}
                disabled={!isNew}
                required
              />
            </Field>
            <Field label="Title">
              <Input
                value={f.title}
                onChange={(e) => set({ title: e.target.value })}
                required
              />
            </Field>
            <Field label="Wrong-answer penalty (minutes)">
              <Input
                type="number"
                min={0}
                value={f.wrong_penalty_minutes}
                onChange={(e) => set({ wrong_penalty_minutes: e.target.value })}
              />
            </Field>
            <Field label="Starts">
              <Input
                type="datetime-local"
                value={f.starts_at}
                onChange={(e) => set({ starts_at: e.target.value })}
                required
              />
            </Field>
            <Field label="Ends">
              <Input
                type="datetime-local"
                value={f.ends_at}
                onChange={(e) => set({ ends_at: e.target.value })}
                required
              />
            </Field>
            <Field label="Scoreboard freeze" hint="optional">
              <Input
                type="datetime-local"
                value={f.freeze_at}
                onChange={(e) => set({ freeze_at: e.target.value })}
              />
            </Field>
          </div>
          <div className="mt-5 flex flex-wrap gap-6">
            <label className="flex items-center gap-3 text-sm">
              <Switch
                checked={f.is_rated}
                onCheckedChange={(v) => set({ is_rated: v })}
                aria-label="Rated"
              />
              Rated
            </label>
            <label className="flex items-center gap-3 text-sm">
              <Switch
                checked={f.is_published}
                onCheckedChange={(v) => set({ is_published: v })}
                aria-label="Published"
              />
              Published: visible to contestants
            </label>
          </div>
          <div className="mt-5 grid gap-4 lg:grid-cols-2">
            <Field label="Description (Typst)">
              <Textarea
                rows={5}
                className="font-mono"
                value={f.description_typst}
                onChange={(e) => set({ description_typst: e.target.value })}
              />
            </Field>
            <div className="bg-muted/20 rounded-md border px-4 py-3">
              <Typst source={f.description_typst || "_No description._"} />
            </div>
          </div>
          <div className="mt-5 flex items-center gap-3">
            <Button type="submit" disabled={action.busy}>
              {isNew ? "Create contest" : "Save schedule"}
            </Button>
            <Result action={action} />
          </div>
        </Panel>
      </form>

      {!isNew && c && (
        <Panel
          title="Problem set"
          actions={
            user?.role === "admin" && (
              <Button
                type="button"
                variant="ghost"
                size="sm"
                onClick={finalize}
                disabled={setAction.busy}
              >
                Finalize results
              </Button>
            )
          }
          bodyClassName="p-0"
        >
          {(c.problems ?? []).length === 0 ? (
            <div className="px-5">
              <Empty>No problems yet.</Empty>
            </div>
          ) : (
            <table className={TABLE}>
              <thead>
                <tr>
                  <th className="w-12">Label</th>
                  <th>Problem</th>
                  <th className="text-right">Points</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {c.problems!.map((p) => (
                  <tr key={p.label}>
                    <td className="font-mono font-semibold">{p.label}</td>
                    <td>
                      <Link
                        to={`/admin/problems/${p.slug}`}
                        className="hover:underline"
                      >
                        {p.title}
                      </Link>
                      <span className="text-muted-foreground ml-2 font-mono text-xs">
                        {p.slug}
                      </span>
                    </td>
                    <td className="text-right font-mono tabular-nums">
                      {p.points}
                    </td>
                    <td className="text-right">
                      <Button
                        type="button"
                        variant="ghost"
                        size="sm"
                        className="text-bad"
                        onClick={() => removeProblem(p.label)}
                        aria-label={`Remove problem ${p.label}`}
                      >
                        <Trash2 />
                      </Button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
          <form
            onSubmit={addProblem}
            className="grid gap-4 border-t px-5 py-4 sm:grid-cols-[6rem_1fr_8rem_auto] sm:items-end"
          >
            <Field label="Label">
              <Input
                value={cp.label}
                pattern="[A-Z][0-9]?"
                onChange={(e) => setCp({ ...cp, label: e.target.value })}
                required
              />
            </Field>
            <Field label="Problem slug">
              <Input
                list="admin-problem-slugs"
                value={cp.problem}
                onChange={(e) => setCp({ ...cp, problem: e.target.value })}
                required
              />
              <datalist id="admin-problem-slugs">
                {(problems.data?.problems ?? []).map((p) => (
                  <option key={p.slug} value={p.slug}>
                    {p.title}
                  </option>
                ))}
              </datalist>
            </Field>
            <Field label="Points">
              <Input
                type="number"
                min={1}
                value={cp.points}
                onChange={(e) => setCp({ ...cp, points: e.target.value })}
                required
              />
            </Field>
            <Button type="submit" variant="outline" disabled={setAction.busy}>
              Set problem
            </Button>
          </form>
          <div className="px-5 pb-4">
            <Result action={setAction} />
          </div>
        </Panel>
      )}
    </>
  );
}
