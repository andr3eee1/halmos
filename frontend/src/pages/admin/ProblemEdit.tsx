import { ArrowLeft, Pencil, RotateCcw, Trash2 } from "lucide-react";
import { useEffect, useState, type FormEvent } from "react";
import { Link, useNavigate, useParams } from "react-router-dom";

import {
  api,
  type Checkpoint,
  type Problem,
  type ProofReport as ProofReportData,
  type Verdict,
} from "@/api";
import { ProofReport } from "@/components/ProofReport";
import { VERDICT_LABEL } from "@/format";
import { cn } from "@/lib/utils";
import { useAuth } from "@/auth";
import {
  Empty,
  ExpressionPreview,
  Panel,
  Status,
  Tex,
  Typst,
  useApi,
} from "@/components/common";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Switch } from "@/components/ui/switch";
import { Textarea } from "@/components/ui/textarea";
import { typstMathToLatex } from "@/typst";

import { Field, PageHeader, Result, Select, TABLE, useAction } from "./shared";

const SOLVERS = ["modular_tower", "lattice_paths", "linear_congruence"];

interface Form {
  slug: string;
  title: string;
  statement_typst: string;
  kind: Problem["kind"];
  difficulty: string;
  tags: string;
  param_schema: string;
  solver_key: string;
  template_version: string;
  time_limit_ms: string;
  is_public: boolean;
  // Automatic proof checking.
  auto: boolean;
  variables: string;
  hypotheses: string;
  goal: string;
  integers: boolean;
  geometry: boolean;
  scoring: "milestones" | "strict";
  max_step: string;
  max_terms: string;
  functions: string;
  complex: string;
  find: string;
  minimize: string;
  maximize: string;
  forall: string;
  forall_where: string;
}

const EMPTY: Form = {
  slug: "",
  title: "",
  statement_typst: "",
  kind: "numeric",
  difficulty: "",
  tags: "",
  param_schema: "{}",
  solver_key: "",
  template_version: "1",
  time_limit_ms: "2000",
  is_public: false,
  auto: false,
  variables: "",
  hypotheses: "",
  goal: "",
  integers: false,
  geometry: false,
  scoring: "milestones",
  max_step: "40",
  max_terms: "4",
  functions: "",
  complex: "",
  find: "",
  minimize: "",
  maximize: "",
  forall: "",
  forall_where: "",
};

function formOf(p: Problem): Form {
  return {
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
    auto: !!p.proof_spec,
    variables: (p.proof_spec?.variables ?? []).join(", "),
    hypotheses: (p.proof_spec?.hypotheses ?? []).join("\n"),
    goal: p.proof_spec?.goal ?? "",
    integers: p.proof_spec?.domain === "integer",
    geometry: !!p.proof_spec?.geometry,
    scoring: p.proof_scoring ?? "milestones",
    max_step: String(p.proof_max_step ?? 40),
    max_terms: String(p.proof_spec?.max_terms ?? 4),
    functions: (p.proof_spec?.functions ?? []).join(", "),
    complex: (p.proof_spec?.complex ?? []).join(", "),
    find: (p.proof_spec?.find ?? []).join(", "),
    minimize: p.proof_spec?.minimize ?? "",
    maximize: p.proof_spec?.maximize ?? "",
    forall: (p.proof_spec?.forall ?? []).join(", "),
    forall_where: (p.proof_spec?.forall_where ?? []).join("\n"),
  };
}

const list = (s: string, sep: RegExp) =>
  s
    .split(sep)
    .map((x) => x.trim())
    .filter(Boolean);

// Creates (/admin/problems/new) or edits (/admin/problems/:slug) a problem.
// The proof spec the form describes, as saved (null: read the goal from
// the statement, or not a proof problem).
function specOf(f: Form) {
  if (f.kind !== "proof" || !f.auto) {
    return null;
  }
  return {
    variables: list(f.variables, /,/),
    hypotheses: list(f.hypotheses, /\n/),
    goal: f.goal.trim(),
    ...(f.integers ? { domain: "integer" } : {}),
    ...(f.geometry ? { geometry: true } : {}),
    ...(f.max_terms !== "4" ? { max_terms: Number(f.max_terms) } : {}),
    ...(f.complex.trim() ? { complex: list(f.complex, /,/) } : {}),
    ...(f.find.trim() ? { find: list(f.find, /,/) } : {}),
    ...(f.minimize.trim() ? { minimize: f.minimize.trim() } : {}),
    ...(f.maximize.trim() ? { maximize: f.maximize.trim() } : {}),
    ...(f.functions.trim() ? { functions: list(f.functions, /,/) } : {}),
    ...(f.forall.trim() ? { forall: list(f.forall, /,/) } : {}),
    ...(f.forall_where.trim()
      ? { forall_where: list(f.forall_where, /\n/) }
      : {}),
  };
}

interface TrialResult {
  review: boolean;
  verdict: Verdict | null;
  score: number;
  report: ProofReportData;
}

// "Try the judge": a sample proof checked against the setup as it stands
// in the form, saved or not, with the saved milestones. Nothing is stored.
function TryJudge({ f, slug }: { f: Form; slug: string }) {
  const [proof, setProof] = useState("");
  const [result, setResult] = useState<TrialResult | null>(null);
  const [tried, setTried] = useState("");
  const action = useAction();
  async function run() {
    const text = proof;
    await action.run(async () => {
      const r = await api.post<TrialResult>("/admin/try-proof", {
        slug,
        proof_spec: specOf(f),
        statement_typst: f.statement_typst,
        proof_scoring: f.scoring,
        proof_max_step: Number(f.max_step),
        proof: text,
      });
      setResult(r);
      setTried(text);
      return "";
    });
  }
  const outcome = result
    ? result.review
      ? "Goes to review"
      : `${VERDICT_LABEL[result.verdict as Verdict] ?? result.verdict} ${result.score}/7`
    : "";
  const reason = result?.report.error ?? result?.report.reason;
  return (
    <Panel title="Try the judge">
      <p className="text-muted-foreground mb-3 text-sm">
        Paste a sample proof to see how the judge reads it with the setup above,
        saved or not. Nothing is stored.
      </p>
      <Textarea
        aria-label="Sample proof"
        rows={6}
        className="min-h-32 font-mono"
        value={proof}
        onChange={(e) => setProof(e.target.value)}
        placeholder={
          "Since $n$ is odd, $n = 2k + 1$.\nThen $n^2 = 4k(k + 1) + 1$."
        }
      />
      <div className="mt-3 flex flex-wrap items-center gap-3">
        <Button
          type="button"
          onClick={run}
          disabled={action.busy || proof.trim() === ""}
        >
          {action.busy ? "Checking…" : "Check with the judge"}
        </Button>
        <Result action={action} />
        {result && (
          <span
            className={cn(
              "font-medium",
              result.review ? "text-warn" : `v-${result.verdict ?? ""}`,
            )}
            data-testid="trial-outcome"
          >
            {outcome}
          </span>
        )}
      </div>
      {result && reason && !result.report.steps?.length && (
        <p className="text-muted-foreground mt-3 text-sm">{reason}</p>
      )}
      {result && result.report.steps && (
        <div className="mt-4">
          <ProofReport source={tried} report={result.report} />
        </div>
      )}
    </Panel>
  );
}

export function ProblemEditPage() {
  const { slug } = useParams();
  const isNew = !slug;
  const navigate = useNavigate();
  const { user } = useAuth();
  const loaded = useApi<{ problem: Problem }>(
    isNew ? null : `/problems/${slug}`,
  );
  const [f, setF] = useState<Form>(EMPTY);
  const action = useAction();
  const maintenance = useAction();
  const set = (patch: Partial<Form>) => setF((cur) => ({ ...cur, ...patch }));

  useEffect(() => {
    if (loaded.data) {
      setF(formOf(loaded.data.problem));
    } else if (isNew) {
      setF(EMPTY);
    }
  }, [loaded.data, isNew]);

  async function save(e: FormEvent) {
    e.preventDefault();
    await action.run(async () => {
      let schema: unknown;
      try {
        schema = JSON.parse(f.param_schema || "{}");
      } catch {
        throw new Error("The parameter schema is not valid JSON.");
      }
      const body = {
        slug: f.slug,
        title: f.title,
        statement_typst: f.statement_typst,
        kind: f.kind,
        difficulty: f.difficulty === "" ? null : Number(f.difficulty),
        tags: list(f.tags, /,/),
        param_schema: schema,
        solver_key:
          f.kind === "numeric" && f.solver_key !== "" ? f.solver_key : null,
        template_version: Number(f.template_version),
        time_limit_ms: Number(f.time_limit_ms),
        is_public: f.is_public,
        proof_spec: specOf(f),
        proof_scoring: f.scoring,
        proof_max_step: Number(f.max_step),
      };
      if (isNew) {
        await api.post("/admin/problems", body);
        navigate(`/admin/problems/${f.slug}`, { replace: true });
        return "Created.";
      }
      await api.put(`/admin/problems/${slug}`, body);
      loaded.reload();
      return "Saved.";
    });
  }

  async function rejudgeAll() {
    if (
      !window.confirm(
        `Rejudge every judged submission of ${slug}? Contestants see new verdicts when it finishes.`,
      )
    ) {
      return;
    }
    await maintenance.run(async () => {
      const r = await api.post<{ requeued: number }>(
        `/admin/problems/${slug}/rejudge`,
      );
      return `${r.requeued} submission${r.requeued === 1 ? "" : "s"} re-queued.`;
    });
  }

  if (!isNew && !loaded.data) {
    return <Status loaded={loaded} />;
  }
  const p = loaded.data?.problem;

  return (
    <>
      <div>
        <Link
          to="/admin/problems"
          className="text-muted-foreground hover:text-foreground mb-3 inline-flex items-center gap-1.5 text-sm"
        >
          <ArrowLeft className="size-4" /> Problems
        </Link>
        <PageHeader
          title={isNew ? "New problem" : p!.title}
          description={
            isNew
              ? "Write the statement, choose how answers are checked, then add checkpoints."
              : `${slug} · ${p!.kind}`
          }
          actions={
            !isNew && (
              <>
                <Button asChild variant="outline" size="sm">
                  <Link to={`/admin/submissions?problem=${slug}`}>
                    Submissions
                  </Link>
                </Button>
                <Button asChild variant="outline" size="sm">
                  <Link to={`/problems/${slug}`}>Open problem</Link>
                </Button>
              </>
            )
          }
        />
      </div>

      <form onSubmit={save} className="flex flex-col gap-6">
        <Panel title="Details">
          <div className="grid gap-4 sm:grid-cols-2 lg:grid-cols-3">
            <Field label="Slug" hint="lowercase words joined by dashes">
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
            <Field label="Kind">
              <Select
                value={f.kind}
                onChange={(e) =>
                  set({ kind: e.target.value as Problem["kind"] })
                }
              >
                <option value="numeric">numeric: a seeded final answer</option>
                <option value="expression">
                  expression: closed forms in checkpoints
                </option>
                <option value="proof">proof</option>
              </Select>
            </Field>
            <Field label="Difficulty" hint="800-4000, optional">
              <Input
                type="number"
                min={800}
                max={4000}
                value={f.difficulty}
                onChange={(e) => set({ difficulty: e.target.value })}
              />
            </Field>
            <Field label="Tags" hint="comma separated">
              <Input
                value={f.tags}
                onChange={(e) => set({ tags: e.target.value })}
              />
            </Field>
            <Field label="Time limit (ms)">
              <Input
                type="number"
                min={100}
                max={30000}
                value={f.time_limit_ms}
                onChange={(e) => set({ time_limit_ms: e.target.value })}
              />
            </Field>
          </div>
          <label className="mt-5 flex w-fit items-center gap-3 text-sm">
            <Switch
              checked={f.is_public}
              onCheckedChange={(v) => set({ is_public: v })}
              aria-label="Public (listed for practice)"
            />
            Public: listed for practice. Contest problems appear when their
            contest starts.
          </label>
        </Panel>

        <div className="grid gap-6 lg:grid-cols-2">
          <Panel title="Statement (Typst)">
            <Textarea
              rows={14}
              className="min-h-72 font-mono"
              value={f.statement_typst}
              onChange={(e) => set({ statement_typst: e.target.value })}
              placeholder="Compute $a^b mod p$."
              aria-label="Statement"
            />
          </Panel>
          <Panel title="Preview">
            <div className="statement">
              <Typst source={f.statement_typst || "_Nothing yet._"} />
            </div>
          </Panel>
        </div>

        <Panel title="Checking">
          {f.kind === "numeric" && (
            <div className="grid gap-4 sm:grid-cols-2">
              <Field
                label="Solver"
                hint="Computes the answer for each contestant's parameters."
              >
                <Select
                  value={f.solver_key}
                  onChange={(e) => set({ solver_key: e.target.value })}
                  required
                >
                  <option value="">Choose a solver</option>
                  {SOLVERS.map((s) => (
                    <option key={s} value={s}>
                      {s}
                    </option>
                  ))}
                </Select>
              </Field>
            </div>
          )}
          {f.kind === "expression" && (
            <p className="text-muted-foreground text-sm">
              Contestants answer the checkpoints below with closed forms,
              checked for equivalence at random points.
            </p>
          )}
          {f.kind === "proof" && <ProofSetup f={f} set={set} />}
          <Field
            label="Parameter schema (JSON)"
            hint="Each contestant gets their own values. Bump the template version to issue new ones."
            className="mt-5"
          >
            <Textarea
              rows={6}
              className="min-h-32 font-mono"
              value={f.param_schema}
              onChange={(e) => set({ param_schema: e.target.value })}
              placeholder='{"a": {"type": "int", "min": 2, "max": 50}}'
            />
          </Field>
          <Field label="Template version" className="mt-4 max-w-40">
            <Input
              type="number"
              min={1}
              value={f.template_version}
              onChange={(e) => set({ template_version: e.target.value })}
            />
          </Field>
        </Panel>

        <div className="bg-background/95 sticky bottom-0 z-10 -mx-1 flex items-center gap-3 border-t px-1 py-3 backdrop-blur-sm">
          <Button type="submit" disabled={action.busy}>
            {isNew ? "Create problem" : "Save changes"}
          </Button>
          <Result action={action} />
        </div>
      </form>

      {f.kind === "proof" && <TryJudge f={f} slug={isNew ? "" : f.slug} />}

      {!isNew && p && <Checkpoints problem={p} onChange={loaded.reload} />}

      {!isNew && user?.role === "admin" && (
        <Panel title="Maintenance">
          <div className="flex flex-wrap items-center gap-3">
            <Button
              type="button"
              variant="outline"
              onClick={rejudgeAll}
              disabled={maintenance.busy}
            >
              <RotateCcw /> Rejudge all submissions
            </Button>
            <span className="text-muted-foreground text-sm">
              After changing the solver, checkpoints or proof checking.
            </span>
          </div>
          <div className="mt-3">
            <Result action={maintenance} />
          </div>
        </Panel>
      )}
    </>
  );
}

function ProofSetup({
  f,
  set,
}: {
  f: Form;
  set: (patch: Partial<Form>) => void;
}) {
  return (
    <div className="grid gap-5">
      <label className="flex w-fit items-center gap-3 text-sm">
        <Switch
          checked={f.auto}
          onCheckedChange={(v) => set({ auto: v })}
          aria-label="Check typed proofs automatically"
        />
        <span>
          <span className="font-medium">Check typed proofs automatically</span>
          <span className="text-muted-foreground block text-xs">
            Algebra, number theory, inequalities, irrationality, induction and
            functional equations. Anything the judge cannot settle, and every
            photo-only proof, goes to the review queue.
          </span>
        </span>
      </label>
      {!f.auto ? (
        <p className="text-muted-foreground text-sm">
          Proofs are graded by reviewers.
        </p>
      ) : (
        <>
          <div className="grid gap-4 lg:grid-cols-2">
            <Field
              label="Hypotheses"
              hint="One equation per line, in the answer syntax. May use parameters."
            >
              <Textarea
                rows={4}
                className="font-mono"
                value={f.hypotheses}
                onChange={(e) => set({ hypotheses: e.target.value })}
                placeholder="x^2 - 5x + 6 = 0"
              />
            </Field>
            <div className="grid content-start gap-4">
              <Field
                label="Goal"
                hint='An equation (several joined by "or"), a congruence, an inequality, A != B, sqrt(2) notin QQ, or "exists a, b in ZZ: a^2 + b^2 = 5". Leave empty for a "find all" problem.'
              >
                <Input
                  className="font-mono"
                  value={f.goal}
                  onChange={(e) => set({ goal: e.target.value })}
                  placeholder="x = 2 or x = 3"
                  required={
                    !f.find.trim() && !f.minimize.trim() && !f.maximize.trim()
                  }
                />
              </Field>
              <Field
                label="Find"
                hint="For a “find all” problem: the unknown. The hypotheses say what it satisfies; the proof's answer (x = 2 or x = 3) is checked both ways."
              >
                <Input
                  className="font-mono"
                  value={f.find}
                  onChange={(e) => set({ find: e.target.value })}
                  placeholder="x"
                />
              </Field>
              <Field
                label="Minimize / maximize"
                hint="For “find the minimum (maximum) of E”: the expression in one of the two boxes. The proof's bound E >= m and its point of equality are checked."
              >
                <div className="grid gap-2 sm:grid-cols-2">
                  <Input
                    className="font-mono"
                    value={f.minimize}
                    onChange={(e) => set({ minimize: e.target.value })}
                    placeholder="minimize: x^2 - 2x + 3"
                    aria-label="Minimize"
                  />
                  <Input
                    className="font-mono"
                    value={f.maximize}
                    onChange={(e) => set({ maximize: e.target.value })}
                    placeholder="maximize: x y"
                    aria-label="Maximize"
                  />
                </div>
              </Field>
              <Field
                label="Variables"
                hint="Comma separated. Empty: those of the hypotheses and goal."
              >
                <Input
                  className="font-mono"
                  value={f.variables}
                  onChange={(e) => set({ variables: e.target.value })}
                  placeholder="x"
                />
              </Field>
            </div>
          </div>
          {(f.hypotheses.trim() || f.goal.trim()) && (
            <div className="bg-muted/30 grid gap-1 rounded-md border px-4 py-3 text-sm">
              {list(f.hypotheses, /\n/).map((h, i) => (
                <div key={i}>
                  <span className="text-muted-foreground mr-2 text-xs">
                    Given
                  </span>
                  <Tex latex={typstMathToLatex(h)} />
                </div>
              ))}
              {f.goal.trim() && (
                <div>
                  <span className="text-muted-foreground mr-2 text-xs">
                    Prove
                  </span>
                  <Tex
                    latex={f.goal
                      .split(/\s+(?:or|sau)\s+/)
                      .map((d) => typstMathToLatex(d))
                      .join("\\quad\\text{or}\\quad ")}
                  />
                </div>
              )}
            </div>
          )}
          <label className="flex w-fit items-center gap-3 text-sm">
            <Switch
              checked={f.integers}
              onCheckedChange={(v) => set({ integers: v })}
              aria-label="Variables are integers"
            />
            <span>
              <span className="font-medium">Variables are integers</span>
              <span className="text-muted-foreground block text-xs">
                Number theory: congruences and divisibility, written $n ≡ 1 (mod
                3)$ or $3 | n$, are checked on every residue class.
              </span>
            </span>
          </label>
          <label className="flex w-fit items-center gap-3 text-sm">
            <Switch
              checked={f.geometry}
              onCheckedChange={(v) => set({ geometry: v })}
              aria-label="Synthetic geometry"
            />
            <span>
              <span className="font-medium">Synthetic geometry</span>
              <span className="text-muted-foreground block text-xs">
                Capital letters are points: $AB$ is a length, $angle ABC$ an
                angle, $AB ⊥ CD$, midpoint(B, C), foot(A, B, C). Steps are
                checked in configurations sampled from the hypotheses.
              </span>
            </span>
          </label>
          <div className="grid gap-4 sm:grid-cols-3">
            <Field
              label="Complex numbers"
              hint="Points as complex numbers, comma separated: conj(z) is the conjugate, i the imaginary unit, |z| = 1 puts z on the unit circle."
            >
              <Input
                className="font-mono"
                value={f.complex}
                onChange={(e) => set({ complex: e.target.value })}
                placeholder="a, b, c"
              />
            </Field>
            <Field
              label="Functions"
              hint="Single letters, comma separated: f(x), a_n."
            >
              <Input
                className="font-mono"
                value={f.functions}
                onChange={(e) => set({ functions: e.target.value })}
                placeholder="f"
              />
            </Field>
            <Field
              label="For all"
              hint="Variables the hypotheses hold for every value of (functional equations, recurrences)."
            >
              <Input
                className="font-mono"
                value={f.forall}
                onChange={(e) => set({ forall: e.target.value })}
                placeholder="x, y"
              />
            </Field>
            <Field
              label="Conditions"
              hint="On those variables, one per line. A substitution must satisfy them."
            >
              <Textarea
                rows={2}
                className="font-mono"
                value={f.forall_where}
                onChange={(e) => set({ forall_where: e.target.value })}
                placeholder="x > 0"
              />
            </Field>
          </div>
          <div className="grid gap-4 sm:grid-cols-2">
            <Field
              label="Scoring"
              hint={
                f.scoring === "milestones"
                  ? "A proof that breaks keeps the milestone points it earned before the error."
                  : "Any error scores 0; only complete proofs score."
              }
            >
              <Select
                value={f.scoring}
                onChange={(e) =>
                  set({ scoring: e.target.value as Form["scoring"] })
                }
              >
                <option value="milestones">Keep milestone points</option>
                <option value="strict">Strict: zero on any error</option>
              </Select>
            </Field>
            <Field
              label="Largest step"
              hint="Tree edits per step before it goes to review. 0 = no limit."
            >
              <Input
                type="number"
                min={0}
                max={1000}
                value={f.max_step}
                onChange={(e) => set({ max_step: e.target.value })}
              />
            </Field>
            <Field
              label="Largest inequality step"
              hint="Products or squares in one inequality step's certificate before it goes to review. 0 = no limit; citing an inequality (By AM-GM) doubles it."
            >
              <Input
                type="number"
                min={0}
                max={100}
                value={f.max_terms}
                onChange={(e) => set({ max_terms: e.target.value })}
              />
            </Field>
          </div>
        </>
      )}
    </div>
  );
}

// ------------------------------------------------- checkpoints / milestones

const EMPTY_CP = {
  ordinal: "",
  label: "",
  prompt_typst: "",
  master_expr: "",
  variables: "",
  points: "2",
};

function Checkpoints({
  problem,
  onChange,
}: {
  problem: Problem;
  onChange: () => void;
}) {
  const proof = problem.kind === "proof";
  const items = problem.checkpoints;
  const next = String(Math.max(0, ...items.map((c) => c.ordinal)) + 1);
  const [f, setF] = useState({ ...EMPTY_CP, ordinal: next });
  const [editing, setEditing] = useState<number | null>(null);
  const action = useAction();
  const set = (patch: Partial<typeof f>) =>
    setF((cur) => ({ ...cur, ...patch }));

  useEffect(() => {
    if (editing === null) {
      setF((cur) => ({ ...cur, ordinal: next }));
    }
  }, [next, editing]);

  function edit(c: Checkpoint) {
    setEditing(c.ordinal);
    setF({
      ordinal: String(c.ordinal),
      label: c.label,
      prompt_typst: c.prompt_typst,
      master_expr: c.master_expr ?? "",
      variables: c.variables.join(", "),
      points: String(c.points),
    });
  }

  function reset() {
    setEditing(null);
    setF({ ...EMPTY_CP, ordinal: next });
  }

  async function save(e: FormEvent) {
    e.preventDefault();
    await action.run(async () => {
      await api.put(
        `/admin/problems/${problem.slug}/checkpoints/${f.ordinal}`,
        {
          label: f.label,
          prompt_typst: f.prompt_typst || f.label,
          master_expr: f.master_expr,
          variables: list(f.variables, /,/),
          points: Number(f.points),
        },
      );
      const msg = `${proof ? "Milestone" : "Checkpoint"} ${f.ordinal} saved.`;
      reset();
      onChange();
      return msg;
    });
  }

  async function remove(c: Checkpoint) {
    if (
      !window.confirm(
        `Delete ${proof ? "milestone" : "checkpoint"} ${c.ordinal}, "${c.label}"?`,
      )
    ) {
      return;
    }
    await action.run(async () => {
      await api.del(`/admin/problems/${problem.slug}/checkpoints/${c.ordinal}`);
      onChange();
      return `Deleted ${c.ordinal}.`;
    });
  }

  const noun = proof ? "Milestone" : "Checkpoint";
  return (
    <Panel title={proof ? "Milestones" : "Checkpoints"} bodyClassName="p-0">
      <p className="text-muted-foreground border-b px-5 py-3 text-sm">
        {proof
          ? "Hidden from contestants. A proof step that states the equation earns its points (at most 6 in total, so only a complete proof scores 7)."
          : "Intermediate closed forms, each worth points. Contestants see the prompt and answer with an expression."}
      </p>
      {items.length === 0 ? (
        <div className="px-5">
          <Empty>No {noun.toLowerCase()}s yet.</Empty>
        </div>
      ) : (
        <div className="overflow-x-auto">
          <table className={TABLE}>
            <thead>
              <tr>
                <th className="w-12">#</th>
                <th>Label</th>
                <th>{proof ? "Equation" : "Reference"}</th>
                <th className="text-right">Points</th>
                <th />
              </tr>
            </thead>
            <tbody>
              {items.map((c) => (
                <tr
                  key={c.ordinal}
                  className={editing === c.ordinal ? "bg-muted/40" : ""}
                >
                  <td className="font-mono">{c.ordinal}</td>
                  <td>{c.label}</td>
                  <td className="font-mono text-xs">{c.master_expr}</td>
                  <td className="text-right font-mono tabular-nums">
                    {c.points}
                  </td>
                  <td className="text-right whitespace-nowrap">
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      onClick={() => edit(c)}
                      aria-label={`Edit ${noun.toLowerCase()} ${c.ordinal}`}
                    >
                      <Pencil />
                    </Button>
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      className="text-bad"
                      onClick={() => remove(c)}
                      aria-label={`Delete ${noun.toLowerCase()} ${c.ordinal}`}
                    >
                      <Trash2 />
                    </Button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
      <form onSubmit={save} className="grid gap-4 border-t px-5 py-4">
        <div className="text-sm font-medium">
          {editing === null
            ? `Add a ${noun.toLowerCase()}`
            : `Edit ${noun.toLowerCase()} ${editing}`}
        </div>
        <div className="grid gap-4 sm:grid-cols-2 lg:grid-cols-4">
          <Field label="Number">
            <Input
              type="number"
              min={1}
              value={f.ordinal}
              onChange={(e) => set({ ordinal: e.target.value })}
              disabled={editing !== null}
              required
            />
          </Field>
          <Field label="Label" className="lg:col-span-2">
            <Input
              value={f.label}
              onChange={(e) => set({ label: e.target.value })}
              placeholder={proof ? "One root" : "Sum of squares"}
              required
            />
          </Field>
          <Field label="Points (1-7)">
            <Input
              type="number"
              min={1}
              max={7}
              value={f.points}
              onChange={(e) => set({ points: e.target.value })}
              required
            />
          </Field>
          <Field
            label={proof ? "Equation" : "Reference expression"}
            hint={
              proof ? "e.g. x = 2" : "may use parameters, e.g. n(n+1)/2 + a*n"
            }
            className="sm:col-span-2"
          >
            <Input
              className="font-mono"
              value={f.master_expr}
              onChange={(e) => set({ master_expr: e.target.value })}
              required
            />
          </Field>
          {!proof && (
            <Field label="Free variables" hint="comma separated, e.g. n">
              <Input
                className="font-mono"
                value={f.variables}
                onChange={(e) => set({ variables: e.target.value })}
              />
            </Field>
          )}
        </div>
        {!proof && <ExpressionPreview source={f.master_expr} />}
        {!proof && (
          <Field label="Prompt (Typst)">
            <Textarea
              rows={3}
              className="font-mono"
              value={f.prompt_typst}
              onChange={(e) => set({ prompt_typst: e.target.value })}
            />
          </Field>
        )}
        <div className="flex flex-wrap items-center gap-3">
          <Button type="submit" variant="outline" disabled={action.busy}>
            {editing === null ? `Add ${noun.toLowerCase()}` : "Save"}
          </Button>
          {editing !== null && (
            <Button type="button" variant="ghost" onClick={reset}>
              Cancel
            </Button>
          )}
          <Result action={action} />
        </div>
      </form>
    </Panel>
  );
}
