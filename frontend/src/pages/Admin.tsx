import { useState, type FormEvent, type ReactNode } from "react";
import { Link, Navigate } from "react-router-dom";

import {
  api,
  ApiError,
  type Contest,
  type PlagiarismReport,
  type Problem,
} from "../api";
import { isStaff, useAuth } from "../auth";
import {
  ErrorText,
  ExpressionPreview,
  Panel,
  Typst,
  useApi,
} from "../components/common";

type Tab = "problem" | "checkpoint" | "contest" | "moderation";

// Admin page for setters and admins: author problems, checkpoints and
// contests; admins also rejudge and review plagiarism reports.
export function AdminPage() {
  const { user, loading } = useAuth();
  const [tab, setTab] = useState<Tab>("problem");
  if (loading) {
    return null;
  }
  if (!isStaff(user)) {
    return <Navigate to="/" replace />;
  }
  const tabs: [Tab, string][] = [
    ["problem", "Problem"],
    ["checkpoint", "Checkpoints"],
    ["contest", "Contest"],
  ];
  if (user!.role === "admin") {
    tabs.push(["moderation", "Moderation"]);
  }
  return (
    <>
      <nav className="tabs">
        {tabs.map(([key, label]) => (
          <button
            key={key}
            className={tab === key ? "active" : ""}
            onClick={() => setTab(key)}
          >
            {label}
          </button>
        ))}
      </nav>
      {tab === "problem" && <ProblemEditor />}
      {tab === "checkpoint" && <CheckpointEditor />}
      {tab === "contest" && <ContestEditor />}
      {tab === "moderation" && <Moderation />}
    </>
  );
}

// Runs an async action, tracking busy/error/success for a form.
function useAction() {
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<unknown>(null);
  const [done, setDone] = useState("");
  async function run(fn: () => Promise<string>) {
    setBusy(true);
    setError(null);
    setDone("");
    try {
      setDone(await fn());
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }
  return { busy, error, done, run };
}

function Field({
  label,
  hint,
  children,
}: {
  label: string;
  hint?: string;
  children: ReactNode;
}) {
  return (
    <label>
      {label}
      {children}
      {hint && <span className="hint">{hint}</span>}
    </label>
  );
}

function Result({ action }: { action: ReturnType<typeof useAction> }) {
  return (
    <>
      <ErrorText error={action.error} />
      {action.done && <div className="form-ok">{action.done}</div>}
    </>
  );
}

// ----------------------------------------------------------- problems

const EMPTY_PROBLEM = {
  slug: "",
  title: "",
  statement_typst: "",
  kind: "numeric" as Problem["kind"],
  difficulty: "",
  tags: "",
  param_schema: "{}",
  solver_key: "",
  template_version: "1",
  time_limit_ms: "2000",
  is_public: false,
};

function ProblemEditor() {
  const [f, setF] = useState(EMPTY_PROBLEM);
  const [exists, setExists] = useState(false);
  const action = useAction();
  const set = (patch: Partial<typeof f>) => setF({ ...f, ...patch });

  async function load() {
    await action.run(async () => {
      const { problem: p } = await api.get<{ problem: Problem }>(
        `/problems/${f.slug}`,
      );
      setF({
        slug: p.slug,
        title: p.title,
        statement_typst: p.statement_typst,
        kind: p.kind,
        difficulty: p.difficulty === null ? "" : String(p.difficulty),
        tags: p.tags.join(", "),
        param_schema: JSON.stringify(p.param_schema ?? {}, null, 2),
        solver_key: p.solver_key ?? "",
        template_version: String(p.template_version),
        time_limit_ms: String(p.time_limit_ms ?? 2000),
        is_public: !!p.is_public,
      });
      setExists(true);
      return `Loaded ${p.slug}.`;
    });
  }

  async function save(e: FormEvent) {
    e.preventDefault();
    await action.run(async () => {
      let schema: unknown;
      try {
        schema = JSON.parse(f.param_schema || "{}");
      } catch {
        throw new Error("param_schema is not valid JSON");
      }
      const body = {
        slug: f.slug,
        title: f.title,
        statement_typst: f.statement_typst,
        kind: f.kind,
        difficulty: f.difficulty === "" ? null : Number(f.difficulty),
        tags: f.tags
          .split(",")
          .map((t) => t.trim())
          .filter(Boolean),
        param_schema: schema,
        solver_key: f.solver_key === "" ? null : f.solver_key,
        template_version: Number(f.template_version),
        time_limit_ms: Number(f.time_limit_ms),
        is_public: f.is_public,
      };
      if (exists) {
        await api.put(`/admin/problems/${f.slug}`, body);
        return "Saved.";
      }
      await api.post("/admin/problems", body);
      setExists(true);
      return "Created.";
    });
  }

  return (
    <form onSubmit={save} className="editor">
      <Panel
        title={exists ? `Edit ${f.slug}` : "New problem"}
        actions={
          <>
            <button
              type="button"
              className="link"
              onClick={load}
              disabled={!f.slug}
            >
              Load by slug
            </button>
            <button
              type="button"
              className="link"
              onClick={() => {
                setF(EMPTY_PROBLEM);
                setExists(false);
              }}
            >
              Reset
            </button>
          </>
        }
      >
        <div className="form-grid">
          <Field label="Slug" hint="lowercase-words-with-dashes">
            <input
              value={f.slug}
              onChange={(e) => set({ slug: e.target.value })}
              disabled={exists}
              required
            />
          </Field>
          <Field label="Title">
            <input
              value={f.title}
              onChange={(e) => set({ title: e.target.value })}
              required
            />
          </Field>
          <Field label="Kind">
            <select
              value={f.kind}
              onChange={(e) => set({ kind: e.target.value as Problem["kind"] })}
            >
              <option value="numeric">numeric (seeded answer)</option>
              <option value="expression">expression (checkpoints)</option>
              <option value="proof">proof</option>
            </select>
          </Field>
          <Field
            label="Solver key"
            hint="numeric problems: modular_tower, lattice_paths, linear_congruence"
          >
            <input
              className="mono"
              value={f.solver_key}
              onChange={(e) => set({ solver_key: e.target.value })}
            />
          </Field>
          <Field label="Difficulty">
            <input
              type="number"
              min={800}
              max={4000}
              value={f.difficulty}
              onChange={(e) => set({ difficulty: e.target.value })}
            />
          </Field>
          <Field label="Tags" hint="comma separated">
            <input
              value={f.tags}
              onChange={(e) => set({ tags: e.target.value })}
            />
          </Field>
          <Field label="Template version" hint="bump to issue new instances">
            <input
              type="number"
              min={1}
              value={f.template_version}
              onChange={(e) => set({ template_version: e.target.value })}
            />
          </Field>
          <Field label="Time limit (ms)">
            <input
              type="number"
              min={100}
              max={30000}
              value={f.time_limit_ms}
              onChange={(e) => set({ time_limit_ms: e.target.value })}
            />
          </Field>
        </div>
        <label className="check">
          <input
            type="checkbox"
            checked={f.is_public}
            onChange={(e) => set({ is_public: e.target.checked })}
          />
          Public (listed for practice)
        </label>
      </Panel>

      <div className="grid-2">
        <Panel title="Statement (Typst)">
          <textarea
            rows={14}
            className="mono"
            value={f.statement_typst}
            onChange={(e) => set({ statement_typst: e.target.value })}
            placeholder="Compute $a^b mod p$."
          />
        </Panel>
        <Panel title="Preview">
          <Typst source={f.statement_typst || "_Nothing yet._"} />
        </Panel>
      </div>

      <Panel title="Parameter schema (JSON)">
        <textarea
          rows={8}
          className="mono"
          value={f.param_schema}
          onChange={(e) => set({ param_schema: e.target.value })}
          placeholder='{"a": {"type": "int", "min": 2, "max": 50}, "p": {"type": "prime", "min": 1000, "max": 100000}}'
        />
        <div className="actions">
          <button type="submit" disabled={action.busy}>
            {exists ? "Save problem" : "Create problem"}
          </button>
          <Result action={action} />
        </div>
      </Panel>
    </form>
  );
}

// -------------------------------------------------------- checkpoints

function CheckpointEditor() {
  const [f, setF] = useState({
    problem: "",
    ordinal: "1",
    label: "",
    prompt_typst: "",
    master_expr: "",
    variables: "n",
    points: "3",
  });
  const action = useAction();
  const set = (patch: Partial<typeof f>) => setF({ ...f, ...patch });
  const vars = f.variables
    .split(",")
    .map((v) => v.trim())
    .filter(Boolean);

  async function load() {
    await action.run(async () => {
      const { problem } = await api.get<{ problem: Problem }>(
        `/problems/${f.problem}`,
      );
      const cp = problem.checkpoints.find(
        (c) => c.ordinal === Number(f.ordinal),
      );
      if (!cp) {
        return `No checkpoint ${f.ordinal} yet; fill in the form to create it.`;
      }
      setF({
        ...f,
        label: cp.label,
        prompt_typst: cp.prompt_typst,
        master_expr: cp.master_expr ?? "",
        variables: cp.variables.join(", "),
        points: String(cp.points),
      });
      return `Loaded checkpoint ${cp.ordinal}.`;
    });
  }

  async function save(e: FormEvent) {
    e.preventDefault();
    await action.run(async () => {
      await api.put(`/admin/problems/${f.problem}/checkpoints/${f.ordinal}`, {
        label: f.label,
        prompt_typst: f.prompt_typst,
        master_expr: f.master_expr,
        variables: vars,
        points: Number(f.points),
      });
      return `Checkpoint ${f.ordinal} saved.`;
    });
  }

  return (
    <form onSubmit={save}>
      <Panel
        title="Checkpoint"
        actions={
          <button
            type="button"
            className="link"
            onClick={load}
            disabled={!f.problem}
          >
            Load
          </button>
        }
      >
        <div className="form-grid">
          <Field label="Problem slug">
            <input
              value={f.problem}
              onChange={(e) => set({ problem: e.target.value })}
              required
            />
          </Field>
          <Field label="Ordinal">
            <input
              type="number"
              min={1}
              value={f.ordinal}
              onChange={(e) => set({ ordinal: e.target.value })}
              required
            />
          </Field>
          <Field label="Label">
            <input
              value={f.label}
              onChange={(e) => set({ label: e.target.value })}
              required
            />
          </Field>
          <Field label="Points (1-7)">
            <input
              type="number"
              min={1}
              max={7}
              value={f.points}
              onChange={(e) => set({ points: e.target.value })}
              required
            />
          </Field>
          <Field label="Free variables" hint="comma separated, e.g. n, x">
            <input
              className="mono"
              value={f.variables}
              onChange={(e) => set({ variables: e.target.value })}
            />
          </Field>
          <Field
            label="Reference expression"
            hint="may use template parameters, e.g. n(n+1)/2 + a*n"
          >
            <input
              className="mono"
              value={f.master_expr}
              onChange={(e) => set({ master_expr: e.target.value })}
              required
            />
          </Field>
        </div>
        <ExpressionPreview source={f.master_expr} />
        <Field label="Prompt (Typst)">
          <textarea
            rows={4}
            className="mono"
            value={f.prompt_typst}
            onChange={(e) => set({ prompt_typst: e.target.value })}
          />
        </Field>
        <Typst source={f.prompt_typst} />
        <div className="actions">
          <button type="submit" disabled={action.busy}>
            Save checkpoint
          </button>
          <Result action={action} />
        </div>
      </Panel>
    </form>
  );
}

// ----------------------------------------------------------- contests

// <input type="datetime-local"> works in local time without a zone.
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

function ContestEditor() {
  const [f, setF] = useState({
    slug: "",
    title: "",
    description_typst: "",
    starts_at: "",
    ends_at: "",
    freeze_at: "",
    wrong_penalty_minutes: "10",
    is_rated: true,
    is_published: false,
  });
  const [exists, setExists] = useState(false);
  const [cp, setCp] = useState({ label: "A", problem: "", points: "100" });
  const action = useAction();
  const cpAction = useAction();
  const contest = useApi<{ contest: Contest }>(
    exists ? `/contests/${f.slug}` : null,
  );
  const set = (patch: Partial<typeof f>) => setF({ ...f, ...patch });

  async function load() {
    await action.run(async () => {
      const { contest: c } = await api.get<{ contest: Contest }>(
        `/contests/${f.slug}`,
      );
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
      setExists(true);
      return `Loaded ${c.slug}.`;
    });
  }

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
      if (exists) {
        await api.put(`/admin/contests/${f.slug}`, body);
        contest.reload();
        return "Saved.";
      }
      await api.post("/admin/contests", body);
      setExists(true);
      return "Created. Add problems below.";
    });
  }

  async function addProblem(e: FormEvent) {
    e.preventDefault();
    await cpAction.run(async () => {
      await api.put(`/admin/contests/${f.slug}/problems/${cp.label}`, {
        problem: cp.problem,
        points: Number(cp.points),
      });
      contest.reload();
      return `Problem ${cp.label} set.`;
    });
  }

  async function finalize() {
    await cpAction.run(async () => {
      const r = await api.post<{
        contestants: number;
        ratings_queued: boolean;
      }>(`/admin/contests/${f.slug}/finalize`);
      return `Finalized ${r.contestants} contestants${r.ratings_queued ? "; ratings queued" : ""}.`;
    });
  }

  return (
    <>
      <form onSubmit={save}>
        <Panel
          title={exists ? `Edit ${f.slug}` : "New contest"}
          actions={
            <button
              type="button"
              className="link"
              onClick={load}
              disabled={!f.slug}
            >
              Load by slug
            </button>
          }
        >
          <div className="form-grid">
            <Field label="Slug">
              <input
                value={f.slug}
                onChange={(e) => set({ slug: e.target.value })}
                disabled={exists}
                required
              />
            </Field>
            <Field label="Title">
              <input
                value={f.title}
                onChange={(e) => set({ title: e.target.value })}
                required
              />
            </Field>
            <Field label="Starts">
              <input
                type="datetime-local"
                value={f.starts_at}
                onChange={(e) => set({ starts_at: e.target.value })}
                required
              />
            </Field>
            <Field label="Ends">
              <input
                type="datetime-local"
                value={f.ends_at}
                onChange={(e) => set({ ends_at: e.target.value })}
                required
              />
            </Field>
            <Field label="Scoreboard freeze" hint="optional">
              <input
                type="datetime-local"
                value={f.freeze_at}
                onChange={(e) => set({ freeze_at: e.target.value })}
              />
            </Field>
            <Field label="Wrong-answer penalty (minutes)">
              <input
                type="number"
                min={0}
                value={f.wrong_penalty_minutes}
                onChange={(e) => set({ wrong_penalty_minutes: e.target.value })}
              />
            </Field>
          </div>
          <div className="checks">
            <label className="check">
              <input
                type="checkbox"
                checked={f.is_rated}
                onChange={(e) => set({ is_rated: e.target.checked })}
              />
              Rated
            </label>
            <label className="check">
              <input
                type="checkbox"
                checked={f.is_published}
                onChange={(e) => set({ is_published: e.target.checked })}
              />
              Published
            </label>
          </div>
          <Field label="Description (Typst)">
            <textarea
              rows={4}
              className="mono"
              value={f.description_typst}
              onChange={(e) => set({ description_typst: e.target.value })}
            />
          </Field>
          <div className="actions">
            <button type="submit" disabled={action.busy}>
              {exists ? "Save contest" : "Create contest"}
            </button>
            <Result action={action} />
          </div>
        </Panel>
      </form>

      {exists && (
        <form onSubmit={addProblem}>
          <Panel
            title="Contest problems"
            actions={
              <>
                <Link to={`/contests/${f.slug}`}>Open contest</Link>
                <button type="button" className="link" onClick={finalize}>
                  Finalize now
                </button>
              </>
            }
          >
            {(contest.data?.contest.problems ?? []).length > 0 && (
              <table className="table compact">
                <tbody>
                  {contest.data!.contest.problems!.map((p) => (
                    <tr key={p.label}>
                      <td className="label">{p.label}</td>
                      <td>{p.title}</td>
                      <td className="muted mono">{p.slug}</td>
                      <td className="num">{p.points}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            )}
            <div className="form-grid">
              <Field label="Label">
                <input
                  value={cp.label}
                  pattern="[A-Z][0-9]?"
                  onChange={(e) => setCp({ ...cp, label: e.target.value })}
                  required
                />
              </Field>
              <Field label="Problem slug">
                <input
                  value={cp.problem}
                  onChange={(e) => setCp({ ...cp, problem: e.target.value })}
                  required
                />
              </Field>
              <Field label="Points">
                <input
                  type="number"
                  min={1}
                  value={cp.points}
                  onChange={(e) => setCp({ ...cp, points: e.target.value })}
                  required
                />
              </Field>
            </div>
            <div className="actions">
              <button type="submit" disabled={cpAction.busy}>
                Set problem
              </button>
              <Result action={cpAction} />
            </div>
          </Panel>
        </form>
      )}
    </>
  );
}

// --------------------------------------------------------- moderation

function Moderation() {
  const [id, setId] = useState("");
  const rejudge = useAction();
  const review = useAction();
  const reports = useApi<{ reports: PlagiarismReport[] }>("/admin/plagiarism");

  async function decide(
    r: PlagiarismReport,
    status: "confirmed" | "dismissed",
  ) {
    await review.run(async () => {
      await api.post(`/admin/plagiarism/${r.id}`, { status });
      reports.reload();
      return `Report ${r.id} ${status}.`;
    });
  }

  return (
    <>
      <Panel title="Rejudge">
        <form
          className="inline-form"
          onSubmit={async (e) => {
            e.preventDefault();
            await rejudge.run(async () => {
              await api.post(`/admin/submissions/${id}/rejudge`);
              return `Submission ${id} re-queued.`;
            });
          }}
        >
          <input
            type="number"
            min={1}
            placeholder="Submission id"
            value={id}
            onChange={(e) => setId(e.target.value)}
            required
          />
          <button type="submit" disabled={rejudge.busy}>
            Rejudge
          </button>
        </form>
        <Result action={rejudge} />
      </Panel>

      <Panel title="Plagiarism reports (flagged)">
        {reports.error instanceof ApiError && (
          <ErrorText error={reports.error} />
        )}
        {(reports.data?.reports ?? []).length === 0 ? (
          <div className="muted pad">Nothing flagged.</div>
        ) : (
          <table className="table">
            <thead>
              <tr>
                <th>Problem</th>
                <th>Pair</th>
                <th className="num">Distance</th>
                <th className="num">Similarity</th>
                <th />
              </tr>
            </thead>
            <tbody>
              {reports.data!.reports.map((r) => (
                <tr key={r.id}>
                  <td className="mono">{r.problem}</td>
                  <td>
                    <Link to={`/submissions/${r.submission_a}`}>
                      {r.handle_a} #{r.submission_a}
                    </Link>{" "}
                    ↔{" "}
                    <Link to={`/submissions/${r.submission_b}`}>
                      {r.handle_b} #{r.submission_b}
                    </Link>
                  </td>
                  <td className="num">{r.tree_edit_distance}</td>
                  <td className="num">{(r.similarity * 100).toFixed(0)}%</td>
                  <td className="right">
                    <button
                      className="link danger"
                      onClick={() => decide(r, "confirmed")}
                    >
                      Confirm
                    </button>
                    <button
                      className="link"
                      onClick={() => decide(r, "dismissed")}
                    >
                      Dismiss
                    </button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
        <Result action={review} />
      </Panel>
    </>
  );
}
