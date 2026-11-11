import { ArrowLeft, Check } from "lucide-react";
import { useEffect, useState, type FormEvent } from "react";
import { Link, useNavigate, useParams } from "react-router-dom";

import {
  api,
  type AdminSubmissionRow,
  type ProofReport as Report,
  type Submission,
  type Verdict,
} from "@/api";
import {
  Empty,
  Panel,
  Status,
  VerdictBadge,
  useApi,
} from "@/components/common";
import { ProofReport } from "@/components/ProofReport";
import { ProofStructure } from "@/components/ProofStructure";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Textarea } from "@/components/ui/textarea";
import { formatDateTime, VERDICT_LABEL } from "@/format";

import {
  Field,
  PageHeader,
  Result,
  Select,
  TABLE,
  ago,
  useAction,
} from "./shared";

const QUEUE = "/admin/submissions?status=review&kind=proof&limit=100";

export function ReviewQueuePage() {
  const loaded = useApi<{ submissions: AdminSubmissionRow[] }>(QUEUE);
  const list = [...(loaded.data?.submissions ?? [])].reverse(); // oldest first
  return (
    <>
      <PageHeader
        title="Review"
        description="Proofs waiting for a person: steps the judge could not settle, photo-only proofs, and problems without automatic checking. Oldest first."
      />
      <Panel bodyClassName="p-0">
        <Status loaded={loaded} />
        {loaded.data && list.length === 0 ? (
          <div className="flex items-center gap-2 px-5 py-6 text-sm">
            <Check className="text-ok size-4" /> Nothing to review.
          </div>
        ) : (
          <div className="overflow-x-auto">
            <table className={TABLE}>
              <thead>
                <tr>
                  <th className="w-16">#</th>
                  <th>Contestant</th>
                  <th>Problem</th>
                  <th className="text-right">Waiting</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {list.map((s) => (
                  <tr key={s.id}>
                    <td className="font-mono">{s.id}</td>
                    <td>{s.handle}</td>
                    <td>
                      {s.problem_title}
                      <span className="text-muted-foreground ml-2 font-mono text-xs">
                        {s.problem}
                        {s.contest && ` · ${s.contest}`}
                      </span>
                    </td>
                    <td className="text-muted-foreground text-right">
                      {ago(s.created_at)}
                    </td>
                    <td className="text-right">
                      <Button asChild size="sm" variant="outline">
                        <Link to={`/admin/review/${s.id}`}>Review</Link>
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

const GRADES: { verdict: Verdict; min: number; max: number }[] = [
  { verdict: "halmos", min: 7, max: 7 },
  { verdict: "partial", min: 1, max: 6 },
  { verdict: "wrong_answer", min: 0, max: 0 },
  { verdict: "unproven_goal", min: 0, max: 0 },
  { verdict: "domain_error", min: 0, max: 0 },
  { verdict: "plagiarism", min: 0, max: 0 },
];

// The judge's names for what a line to review likely is.
const HINT_RULE: Record<string, string> = {
  step_too_large: "Step too large",
  unsupported_assumption: "Assumption the problem does not give",
  contradiction_not_shown: "Contradiction not shown",
  incomplete_cases: "Cases that miss values",
  unverified: "Step the judge cannot check",
  reader_doubt: "Model reading not confirmed",
};

const SUGGEST: Record<string, string> = {
  accept: "suggest accepting",
  reject: "suggest rejecting",
  check: "read it",
};

function outcomeText(o: { verdict: string; score: number }): string {
  const label = VERDICT_LABEL[o.verdict as Verdict] ?? o.verdict;
  return o.verdict === "review" ? "still to review" : `${label} ${o.score}/7`;
}

export function ReviewDetailPage() {
  const { id = "" } = useParams();
  const navigate = useNavigate();
  const loaded = useApi<{ submission: Submission }>(`/submissions/${id}`);
  const queue = useApi<{ submissions: AdminSubmissionRow[] }>(QUEUE);
  const [accept, setAccept] = useState<Set<number>>(new Set());
  const [grade, setGrade] = useState({
    verdict: "partial" as Verdict,
    score: "3",
    note: "",
  });
  const acceptAction = useAction();
  const gradeAction = useAction();
  const rejudgeAction = useAction();
  const s = loaded.data?.submission;
  const reload = loaded.reload;

  // While the judge re-checks, poll until the proof settles again.
  const pending = s && (s.status === "queued" || s.status === "judging");
  useEffect(() => {
    if (!pending) {
      return;
    }
    const t = window.setTimeout(reload, 1000);
    return () => window.clearTimeout(t);
  }, [pending, s]);

  useEffect(() => {
    setAccept(new Set());
  }, [id]);

  if (!s) {
    return <Status loaded={loaded} />;
  }
  const report =
    s.details?.engine === "proof/1" ? (s.details as unknown as Report) : null;
  const photos = s.photos ?? [];
  const photoOnly =
    photos.length > 0 && /^\[\d+ photos? attached\]$/.test(s.payload ?? "");
  const nextInQueue = [...(queue.data?.submissions ?? [])]
    .reverse()
    .find((x) => x.id !== s.id);
  const range = GRADES.find((g) => g.verdict === grade.verdict)!;

  function toggle(line: number) {
    setAccept((cur) => {
      const n = new Set(cur);
      if (n.has(line)) {
        n.delete(line);
      } else {
        n.add(line);
      }
      return n;
    });
  }

  async function acceptLines() {
    await acceptAction.run(async () => {
      await api.post(`/admin/reviews/${s!.id}`, {
        accept_lines: [...accept],
      });
      setAccept(new Set());
      reload();
      return "Accepted. The judge is checking the proof again.";
    });
  }

  // The lines the hints are about (the reader's doubtful line is no step
  // to accept), and the two outcomes the judge worked out.
  const hints = report?.hints;
  const hintLines = (hints?.lines ?? [])
    .filter((h) => h.rule !== "reader_doubt")
    .map((h) => h.line);

  async function acceptHinted() {
    await acceptAction.run(async () => {
      await api.post(`/admin/reviews/${s!.id}`, { accept_lines: hintLines });
      reload();
      return "Accepted. The judge is checking the proof again.";
    });
  }

  async function rejectHinted() {
    const o = hints!.if_rejected!;
    await gradeAction.run(async () => {
      await api.post(`/admin/reviews/${s!.id}`, {
        verdict: o.verdict,
        score: o.score,
        note: `Rejected line${hintLines.length === 1 ? "" : "s"} ${hintLines.join(", ")} (the judge's hint).`,
      });
      reload();
      return "Graded.";
    });
  }

  async function rejudge() {
    await rejudgeAction.run(async () => {
      await api.post(`/admin/submissions/${s!.id}/rejudge`, {});
      reload();
      return "Re-queued. The structure appears once the judge is done.";
    });
  }

  async function saveGrade(e: FormEvent) {
    e.preventDefault();
    await gradeAction.run(async () => {
      await api.post(`/admin/reviews/${s!.id}`, {
        verdict: grade.verdict,
        score: Number(grade.score),
        note: grade.note,
      });
      reload();
      return "Graded.";
    });
  }

  return (
    <>
      <div>
        <Link
          to="/admin/review"
          className="text-muted-foreground hover:text-foreground mb-3 inline-flex items-center gap-1.5 text-sm"
        >
          <ArrowLeft className="size-4" /> Review queue
        </Link>
        <PageHeader
          title={`Proof #${s.id}`}
          description={
            <>
              {s.handle} ·{" "}
              <Link
                to={`/admin/problems/${s.problem}`}
                className="hover:underline"
              >
                {s.problem}
              </Link>
              {s.contest && ` · ${s.contest}`} · submitted{" "}
              {formatDateTime(s.created_at)}
            </>
          }
          actions={
            <>
              <VerdictBadge s={s} />
              {nextInQueue && (
                <Button
                  variant="outline"
                  size="sm"
                  onClick={() => navigate(`/admin/review/${nextInQueue.id}`)}
                >
                  Next in queue
                </Button>
              )}
            </>
          }
        />
      </div>

      <div className="grid items-start gap-6 xl:grid-cols-[1fr_22rem]">
        <Panel title="Proof">
          <div className="grid gap-4">
            {report?.steps && s.payload ? (
              <ProofReport
                source={s.payload}
                report={report}
                accept={
                  s.status === "review" ? { lines: accept, toggle } : undefined
                }
              />
            ) : (
              <>
                {report && (
                  <p className="text-muted-foreground text-sm">
                    {report.reason ?? report.error}
                  </p>
                )}
                {!photoOnly && (
                  <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-sm whitespace-pre-wrap">
                    {s.payload}
                  </pre>
                )}
              </>
            )}
            {photos.length > 0 && (
              <ul
                className="grid gap-3 sm:grid-cols-2"
                aria-label="Photos of the proof"
              >
                {photos.map((p) => (
                  <li key={p.ordinal} className="grid gap-1">
                    <a href={p.url} target="_blank" rel="noreferrer">
                      <img
                        src={p.url}
                        alt={`Page ${p.ordinal} of the proof`}
                        width={p.width}
                        height={p.height}
                        loading="lazy"
                        className="h-auto w-full rounded-md border"
                      />
                    </a>
                    <span className="text-muted-foreground text-xs">
                      Page {p.ordinal} of {photos.length}
                    </span>
                  </li>
                ))}
              </ul>
            )}
          </div>
        </Panel>

        <div className="grid gap-6 xl:sticky xl:top-20">
          {pending && (
            <Panel>
              <p className="text-sm">The judge is checking this proof…</p>
            </Panel>
          )}
          {hints && s.status === "review" && (
            <Panel title="Suggestions">
              <ul className="mb-3 grid gap-2 text-sm">
                {hints.lines.map((h, k) => (
                  <li key={k}>
                    <span className="font-medium">
                      Line {h.line} · {HINT_RULE[h.rule] ?? h.rule}
                    </span>
                    <span className="text-muted-foreground block">
                      {h.why}: {SUGGEST[h.suggest]}.
                    </span>
                  </li>
                ))}
              </ul>
              {hintLines.length > 0 && (
                <div className="flex flex-wrap items-center gap-2">
                  {hints.if_accepted && (
                    <Button
                      size="sm"
                      onClick={acceptHinted}
                      disabled={acceptAction.busy}
                    >
                      Accept line{hintLines.length === 1 ? "" : "s"}{" "}
                      {hintLines.join(", ")} → {outcomeText(hints.if_accepted)}
                    </Button>
                  )}
                  {hints.if_rejected &&
                    hints.if_rejected.verdict !== "review" && (
                      <Button
                        size="sm"
                        variant="outline"
                        onClick={rejectHinted}
                        disabled={gradeAction.busy}
                      >
                        Reject → {outcomeText(hints.if_rejected)}
                      </Button>
                    )}
                </div>
              )}
              <p className="text-muted-foreground mt-3 text-xs">
                Hints only: nothing changes until you choose.
              </p>
            </Panel>
          )}

          {report?.steps && s.status === "review" && (
            <Panel title="Accept steps">
              <p className="text-muted-foreground mb-3 text-sm">
                Tick the flagged lines you agree with. They count as verified
                from now on, and the judge checks the rest of the proof again.
              </p>
              <div className="flex flex-wrap items-center gap-3">
                <Button
                  onClick={acceptLines}
                  disabled={accept.size === 0 || acceptAction.busy}
                >
                  Accept {accept.size || ""} line{accept.size === 1 ? "" : "s"}{" "}
                  and re-check
                </Button>
              </div>
              <div className="mt-3">
                <Result action={acceptAction} />
              </div>
            </Panel>
          )}

          <Panel title="Grade">
            <form onSubmit={saveGrade} className="grid gap-4">
              <p className="text-muted-foreground text-sm">
                Your grade is final: it replaces the judge's verdict, now and on
                any rejudge. The judge's report stays visible.
              </p>
              <div className="grid grid-cols-[1fr_6rem] gap-3">
                <Field label="Verdict">
                  <Select
                    value={grade.verdict}
                    onChange={(e) => {
                      const v = e.target.value as Verdict;
                      const g = GRADES.find((x) => x.verdict === v)!;
                      setGrade({
                        ...grade,
                        verdict: v,
                        score: String(
                          g.min === g.max
                            ? g.min
                            : Math.min(
                                Math.max(Number(grade.score), g.min),
                                g.max,
                              ),
                        ),
                      });
                    }}
                  >
                    {GRADES.map((g) => (
                      <option key={g.verdict} value={g.verdict}>
                        {VERDICT_LABEL[g.verdict]}
                      </option>
                    ))}
                  </Select>
                </Field>
                <Field label="Score">
                  <Input
                    type="number"
                    min={range.min}
                    max={range.max}
                    value={grade.score}
                    onChange={(e) =>
                      setGrade({ ...grade, score: e.target.value })
                    }
                    disabled={range.min === range.max}
                    required
                  />
                </Field>
              </div>
              <Field
                label="Note to the contestant"
                hint="optional, shown on their submission"
              >
                <Textarea
                  rows={3}
                  value={grade.note}
                  maxLength={2000}
                  onChange={(e) => setGrade({ ...grade, note: e.target.value })}
                />
              </Field>
              <div className="flex items-center gap-3">
                <Button
                  type="submit"
                  variant="outline"
                  disabled={gradeAction.busy || !!pending}
                >
                  Save grade
                </Button>
              </div>
              <Result action={gradeAction} />
            </form>
          </Panel>

          {(s.reviews ?? []).length > 0 && (
            <Panel title="History">
              <ol className="grid gap-3 text-sm">
                {s.reviews!.map((r, i) => (
                  <li key={i} className="grid gap-0.5">
                    <span>
                      <span className="font-medium">{r.by ?? "staff"}</span>{" "}
                      {r.verdict
                        ? `graded ${VERDICT_LABEL[r.verdict]} · ${r.score}/7`
                        : `accepted line${r.accepted_lines.length === 1 ? "" : "s"} ${r.accepted_lines.join(", ")}`}
                    </span>
                    {r.note && (
                      <span className="text-muted-foreground">{r.note}</span>
                    )}
                    <span className="text-muted-foreground text-xs">
                      {formatDateTime(r.created_at)}
                    </span>
                  </li>
                ))}
              </ol>
            </Panel>
          )}
          {s.status === "judged" && !s.reviews?.length && (
            <Panel>
              <Empty>This proof was judged automatically.</Empty>
            </Panel>
          )}
        </div>
      </div>

      {report?.steps && (
        <Panel title="Structure">
          {report.graph ? (
            <ProofStructure graph={report.graph} steps={report.steps} />
          ) : (
            <div className="grid justify-items-start gap-3">
              <p className="text-muted-foreground text-sm">
                This report is older than the structure view. Judge the proof
                again to see how the parser read it.
              </p>
              <Button
                variant="outline"
                size="sm"
                onClick={rejudge}
                disabled={rejudgeAction.busy || !!pending}
              >
                Judge again
              </Button>
              <Result action={rejudgeAction} />
            </div>
          )}
        </Panel>
      )}
    </>
  );
}
