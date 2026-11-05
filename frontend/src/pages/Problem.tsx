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
} from "../api";
import { useAuth } from "../auth";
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
} from "../components";
import { useLiveEvents } from "../events";
import { formatDateTime } from "../format";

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
    <div className="problem-layout">
      <div className="problem-main">
        <Status loaded={problem} />
        {c && (
          <div className="contest-strip">
            <Link to={`/contests/${c.slug}`}>{c.title}</Link>
            {label && <span className="tag">Problem {label}</span>}
            {c.status === "running" && (
              <Countdown
                target={c.ends_at}
                label="ends in"
                onElapsed={contest.reload}
              />
            )}
            <Link to={`/contests/${c.slug}/standings`}>Standings</Link>
          </div>
        )}
        {p && (
          <article className="statement panel">
            <header className="statement-head">
              <h1>{p.title}</h1>
              <div className="muted small">
                {p.kind}
                {p.difficulty !== null && <> · difficulty {p.difficulty}</>}
                {p.tags.length > 0 && <> · {p.tags.join(", ")}</>}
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

      <aside className="problem-side">
        {p?.instance && (
          <Panel title="Your instance">
            <div className="params">
              <Tex
                latex={Object.entries(p.instance.params)
                  .map(([k, v]) => `${k} = ${v}`)
                  .join(",\\quad ")}
              />
            </div>
            <div className="muted small">
              Parameters are unique to you. Template v{p.template_version}.
            </div>
          </Panel>
        )}

        {p && (p.accepts_answer || p.kind === "proof") && (
          <Panel title={p.kind === "proof" ? "Submit a proof" : "Final answer"}>
            {closedReason ? (
              <div className="muted">
                {closedReason}{" "}
                {!user && (
                  <Link
                    to="/login"
                    state={{ from: location.pathname + location.search }}
                  >
                    Sign in
                  </Link>
                )}
              </div>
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
          <Panel title="My submissions">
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
    <form className="inline-form" onSubmit={s.handle}>
      <input
        name="answer"
        className="mono"
        placeholder="Integer or fraction, e.g. 767 or -7/3"
        value={s.value}
        onChange={(e) => s.setValue(e.target.value)}
        autoComplete="off"
      />
      <button type="submit" disabled={s.busy}>
        Submit
      </button>
      <ErrorText error={s.error} />
    </form>
  );
}

function ProofForm({ onSubmit }: { onSubmit: (p: string) => Promise<void> }) {
  const s = useSubmitter(onSubmit);
  return (
    <form className="stack" onSubmit={s.handle}>
      <textarea
        name="proof"
        rows={10}
        placeholder="Write your proof in Typst markup."
        value={s.value}
        onChange={(e) => s.setValue(e.target.value)}
      />
      <button type="submit" disabled={s.busy}>
        Submit proof
      </button>
      <div className="muted small">Proofs are queued for review.</div>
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
    <section className="panel checkpoint">
      <header className="panel-head">
        <h2>
          Checkpoint {cp.ordinal}: {cp.label}
        </h2>
        <span className="points">
          {cp.points} pt{cp.points === 1 ? "" : "s"}
        </span>
      </header>
      <div className="panel-body">
        <Typst source={cp.prompt_typst} />
        {cp.master_expr && (
          <div className="muted small">
            Reference (staff only): <code>{cp.master_expr}</code>
          </div>
        )}
        <form className="stack" onSubmit={s.handle}>
          <div className="inline-form">
            <input
              name={`checkpoint-${cp.ordinal}`}
              className="mono"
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
            <button type="submit" disabled={disabled || s.busy}>
              Check
            </button>
          </div>
          <ExpressionPreview source={s.value} allowed={cp.variables} />
          <ErrorText error={s.error} />
        </form>
      </div>
    </section>
  );
}

function SubmissionList({ subs }: { subs: Submission[] }) {
  if (subs.length === 0) {
    return <div className="muted">No submissions yet.</div>;
  }
  return (
    <table className="table compact">
      <tbody>
        {subs.map((s) => (
          <tr key={s.id}>
            <td>
              <Link to={`/submissions/${s.id}`}>#{s.id}</Link>
            </td>
            <td className="muted">
              {s.kind === "checkpoint" ? `CP ${s.checkpoint}` : s.kind}
            </td>
            <td>
              <VerdictBadge s={s} />
            </td>
            <td
              className="muted small right nowrap"
              title={formatDateTime(s.created_at)}
            >
              {new Date(s.created_at).toLocaleTimeString([], {
                hour: "2-digit",
                minute: "2-digit",
              })}
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}
