import { useEffect, useRef, useState, type FormEvent } from "react";
import {
  Link,
  useLocation,
  useParams,
  useSearchParams,
} from "react-router-dom";

import {
  api,
  type Checkpoint,
  type Contest,
  type Problem,
  type Submission,
} from "@/api";
import { useAuth } from "@/auth";
import {
  Countdown,
  ErrorText,
  ExpressionPreview,
  Panel,
  Status,
  Tex,
  Typst,
  VerdictBadge,
  useApi,
} from "@/components/common";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Table, TableBody, TableCell, TableRow } from "@/components/ui/table";
import { Textarea } from "@/components/ui/textarea";
import { useLiveEvents } from "@/events";
import { formatDateTime } from "@/format";

interface SubmitBody {
  kind?: "answer" | "proof";
  checkpoint?: number;
  payload: string;
}

export function ProblemPage() {
  const { slug = "" } = useParams();
  const [query] = useSearchParams();
  const contestSlug = query.get("contest");
  const { user } = useAuth();
  const location = useLocation();

  const problem = useApi<{ problem: Problem }>(`/problems/${slug}`);
  const contest = useApi<{ contest: Contest }>(
    contestSlug ? `/contests/${contestSlug}` : null,
  );
  const subsPath = user
    ? `/submissions?problem=${slug}` +
      (contestSlug ? `&contest=${contestSlug}` : "")
    : null;
  const subs = useApi<{ submissions: Submission[] }>(subsPath);

  // Signing in or out changes whether the problem comes with an instance.
  const reloadProblem = problem.reload;
  useEffect(() => {
    reloadProblem();
  }, [user?.id]);

  // Submissions we are waiting on; their verdict events trigger a refresh.
  const pending = useRef(new Set<number>());
  useLiveEvents((e) => {
    if (e.type !== "verdict") {
      return;
    }
    const known = subs.data?.submissions.some((s) => s.id === e.submission_id);
    if (known || pending.current.has(e.submission_id)) {
      pending.current.delete(e.submission_id);
      subs.reload();
    }
  });

  async function submit(body: SubmitBody) {
    const r = await api.post<{ submission: { id: number } }>("/submissions", {
      problem: slug,
      contest: contestSlug ?? undefined,
      ...body,
    });
    pending.current.add(r.submission.id);
    subs.reload();
  }

  const p = problem.data?.problem;
  const c = contest.data?.contest;
  const label = c?.problems?.find((x) => x.slug === slug)?.label;
  const running = c?.status === "running";
  const canSubmit = !!user && (contestSlug ? running : !!p?.practice_open);
  let closedReason = "";
  if (!user) {
    closedReason = "Sign in to get your personal instance and submit.";
  } else if (contestSlug && !running) {
    closedReason =
      c?.status === "ended"
        ? "The contest is over; open the problem outside the contest to practise."
        : "Submissions open when the contest starts.";
  } else if (!contestSlug && p && !p.practice_open) {
    closedReason = "This problem only accepts submissions inside its contest.";
  }

  return (
    <div className="grid items-start gap-6 lg:grid-cols-[minmax(0,1fr)_340px]">
      <div className="flex min-w-0 flex-col gap-6">
        <Status loaded={problem} />
        {c && (
          <div className="flex flex-wrap items-center gap-4 border-b pb-4 text-sm">
            <Link
              to={`/contests/${c.slug}`}
              className="font-medium hover:underline"
            >
              {c.title}
            </Link>
            {label && (
              <Badge variant="outline" className="font-mono">
                {label}
              </Badge>
            )}
            <span className="ml-auto flex items-center gap-4">
              {c.status === "running" && (
                <Countdown
                  target={c.ends_at}
                  label="ends in"
                  onElapsed={contest.reload}
                />
              )}
              <Link
                to={`/contests/${c.slug}/standings`}
                className="text-muted-foreground hover:text-foreground"
              >
                Standings
              </Link>
            </span>
          </div>
        )}

        {p && (
          <article className="statement">
            <header className="mb-6">
              <h1 className="font-serif text-4xl font-medium tracking-tight">
                {p.title}
              </h1>
              <div className="text-muted-foreground mt-2 flex flex-wrap gap-x-3 text-sm">
                <span>{p.kind}</span>
                {p.difficulty !== null && (
                  <span>difficulty {p.difficulty}</span>
                )}
                {p.tags.length > 0 && <span>{p.tags.join(", ")}</span>}
              </div>
            </header>
            <Typst source={p.statement_typst} />
          </article>
        )}

        {p &&
          p.checkpoints.map((cp) => (
            <CheckpointCard
              key={cp.ordinal}
              cp={cp}
              disabled={!canSubmit}
              onSubmit={(payload) =>
                submit({ checkpoint: cp.ordinal, payload })
              }
            />
          ))}
      </div>

      <aside className="problem-side flex flex-col gap-4 lg:sticky lg:top-20">
        {p?.instance && (
          <Panel title="Your instance">
            <div className="params overflow-x-auto py-1 text-lg">
              <Tex
                latex={Object.entries(p.instance.params)
                  .map(([k, v]) => `${k} = ${v}`)
                  .join(",\\quad ")}
              />
            </div>
            <p className="text-muted-foreground mt-2 text-xs">
              Unique to you · template v{p.template_version}
            </p>
          </Panel>
        )}

        {p && (p.accepts_answer || p.kind === "proof") && (
          <Panel title={p.kind === "proof" ? "Submit a proof" : "Final answer"}>
            {closedReason ? (
              <p className="text-muted-foreground text-sm">
                {closedReason}{" "}
                {!user && (
                  <Link
                    to="/login"
                    state={{ from: location.pathname + location.search }}
                    className="text-foreground underline"
                  >
                    Sign in
                  </Link>
                )}
              </p>
            ) : p.kind === "proof" ? (
              <ProofForm
                onSubmit={(payload) => submit({ kind: "proof", payload })}
              />
            ) : (
              <AnswerForm
                onSubmit={(payload) => submit({ kind: "answer", payload })}
              />
            )}
          </Panel>
        )}

        {user && (
          <Panel title="My submissions" bodyClassName="p-0">
            <SubmissionList subs={subs.data?.submissions ?? []} />
          </Panel>
        )}
      </aside>
    </div>
  );
}

function useSubmitter(onSubmit: (payload: string) => Promise<void>) {
  const [value, setValue] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<unknown>(null);
  async function handle(e: FormEvent) {
    e.preventDefault();
    if (value.trim() === "") {
      return;
    }
    setBusy(true);
    setError(null);
    try {
      await onSubmit(value);
      setValue("");
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }
  return { value, setValue, busy, error, handle };
}

function AnswerForm({ onSubmit }: { onSubmit: (p: string) => Promise<void> }) {
  const s = useSubmitter(onSubmit);
  return (
    <form className="grid gap-2" onSubmit={s.handle}>
      <div className="flex gap-2">
        <Input
          name="answer"
          className="font-mono"
          placeholder="767 or -7/3"
          value={s.value}
          onChange={(e) => s.setValue(e.target.value)}
          autoComplete="off"
        />
        <Button type="submit" disabled={s.busy}>
          Submit
        </Button>
      </div>
      <ErrorText error={s.error} />
    </form>
  );
}

function ProofForm({ onSubmit }: { onSubmit: (p: string) => Promise<void> }) {
  const s = useSubmitter(onSubmit);
  return (
    <form className="grid gap-2" onSubmit={s.handle}>
      <Textarea
        name="proof"
        rows={10}
        placeholder="Write your proof in Typst markup."
        value={s.value}
        onChange={(e) => s.setValue(e.target.value)}
      />
      <Button type="submit" disabled={s.busy}>
        Submit proof
      </Button>
      <p className="text-muted-foreground text-xs">
        Proofs are queued for review.
      </p>
      <ErrorText error={s.error} />
    </form>
  );
}

function CheckpointCard({
  cp,
  disabled,
  onSubmit,
}: {
  cp: Checkpoint;
  disabled: boolean;
  onSubmit: (payload: string) => Promise<void>;
}) {
  const s = useSubmitter(onSubmit);
  return (
    <Panel
      className="checkpoint"
      title={
        <>
          <span className="text-muted-foreground mr-2 font-mono font-normal">
            {cp.ordinal}.
          </span>
          {cp.label}
        </>
      }
      actions={
        <span className="text-muted-foreground font-mono text-xs">
          {cp.points} pt{cp.points === 1 ? "" : "s"}
        </span>
      }
    >
      <div className="grid gap-3">
        <Typst source={cp.prompt_typst} />
        {cp.master_expr && (
          <p className="text-muted-foreground text-xs">
            Reference (staff only):{" "}
            <code className="font-mono">{cp.master_expr}</code>
          </p>
        )}
        <form className="grid gap-2" onSubmit={s.handle}>
          <div className="flex gap-2">
            <Input
              name={`checkpoint-${cp.ordinal}`}
              className="font-mono"
              placeholder={
                cp.variables.length
                  ? `Closed form in ${cp.variables.join(", ")}, e.g. n(n+1)/2`
                  : "A constant expression"
              }
              value={s.value}
              onChange={(e) => s.setValue(e.target.value)}
              disabled={disabled}
              autoComplete="off"
              spellCheck={false}
            />
            <Button
              type="submit"
              variant="outline"
              disabled={disabled || s.busy}
            >
              Check
            </Button>
          </div>
          <ExpressionPreview source={s.value} allowed={cp.variables} />
          <ErrorText error={s.error} />
        </form>
      </div>
    </Panel>
  );
}

function SubmissionList({ subs }: { subs: Submission[] }) {
  if (subs.length === 0) {
    return (
      <p className="text-muted-foreground px-5 py-4 text-sm">
        No submissions yet.
      </p>
    );
  }
  return (
    <Table>
      <TableBody>
        {subs.map((s) => (
          <TableRow key={s.id}>
            <TableCell className="pl-5">
              <Link
                to={`/submissions/${s.id}`}
                className="font-mono text-xs hover:underline"
              >
                #{s.id}
              </Link>
            </TableCell>
            <TableCell className="text-muted-foreground text-xs">
              {s.kind === "checkpoint" ? `CP ${s.checkpoint}` : s.kind}
            </TableCell>
            <TableCell>
              <VerdictBadge s={s} />
            </TableCell>
            <TableCell
              className="text-muted-foreground pr-5 text-right font-mono text-xs"
              title={formatDateTime(s.created_at)}
            >
              {new Date(s.created_at).toLocaleTimeString([], {
                hour: "2-digit",
                minute: "2-digit",
              })}
            </TableCell>
          </TableRow>
        ))}
      </TableBody>
    </Table>
  );
}
