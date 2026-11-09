import { useEffect, useRef, useState, type FormEvent } from "react";
import { Camera, ImagePlus, X } from "lucide-react";
import {
  Link,
  useLocation,
  useParams,
  useSearchParams,
} from "react-router-dom";
import { apiPath } from "@/paths";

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
import {
  Accordion,
  AccordionContent,
  AccordionItem,
  AccordionTrigger,
} from "@/components/ui/accordion";
import { PhoneHandoff } from "@/components/PhoneHandoff";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Table, TableBody, TableCell, TableRow } from "@/components/ui/table";
import { Textarea } from "@/components/ui/textarea";
import { useLiveEvents } from "@/events";
import { formatDateTime } from "@/format";
import { MAX_PHOTOS, shrinkPhoto } from "@/photos";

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

  const problem = useApi<{ problem: Problem }>(apiPath.problem(slug));
  const contest = useApi<{ contest: Contest }>(
    contestSlug ? apiPath.contest(contestSlug) : null,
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

  // Proofs go as multipart so photos of handwritten work can ride along.
  async function submitProof(payload: string, photos: Blob[]) {
    const form = new FormData();
    form.set("problem", slug);
    if (contestSlug) {
      form.set("contest", contestSlug);
    }
    form.set("kind", "proof");
    form.set("payload", payload);
    photos.forEach((p, i) => form.append("photos", p, `photo-${i + 1}.jpg`));
    const r = await api.post<{ submission: { id: number } }>(
      "/submissions",
      form,
    );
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
        {p?.instance && Object.keys(p.instance.params).length > 0 && (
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
                problem={slug}
                contest={contestSlug}
                onSubmit={submitProof}
                autoChecked={!!p.auto_checked}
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

interface PickedPhoto {
  file: File;
  url: string; // object URL for the thumbnail
}

// ProofForm takes typed Typst, photos of handwritten pages, or both. On a
// phone, "Take photo" opens the camera directly; on a PC, "Use your phone"
// hands just the photos to the phone through a QR code.
function ProofForm({
  problem,
  contest,
  onSubmit,
  autoChecked,
}: {
  problem: string;
  contest: string | null;
  onSubmit: (payload: string, photos: Blob[]) => Promise<void>;
  autoChecked: boolean;
}) {
  const [text, setText] = useState("");
  const [photos, setPhotos] = useState<PickedPhoto[]>([]);
  const [busy, setBusy] = useState(false);
  // Bumped after a submission: the phone panel remounts, which revokes its
  // upload link.
  const [round, setRound] = useState(0);
  const [error, setError] = useState<unknown>(null);
  const camera = useRef<HTMLInputElement>(null);
  const library = useRef<HTMLInputElement>(null);

  // Release thumbnail URLs when the form goes away.
  const live = useRef(photos);
  live.current = photos;
  useEffect(
    () => () => live.current.forEach((p) => URL.revokeObjectURL(p.url)),
    [],
  );

  function add(files: FileList | null) {
    if (!files) {
      return;
    }
    const room = MAX_PHOTOS - photos.length;
    const picked = Array.from(files)
      .filter((f) => f.type.startsWith("image/"))
      .slice(0, room)
      .map((file) => ({ file, url: URL.createObjectURL(file) }));
    if (files.length > room) {
      setError(new Error(`At most ${MAX_PHOTOS} photos per proof.`));
    }
    setPhotos([...photos, ...picked]);
  }

  // A photo uploaded from the phone (already sanitised by the server).
  function addFromPhone(file: File) {
    setPhotos((all) =>
      all.length >= MAX_PHOTOS
        ? all
        : [...all, { file, url: URL.createObjectURL(file) }],
    );
  }

  function remove(i: number) {
    URL.revokeObjectURL(photos[i].url);
    setPhotos(photos.filter((_, k) => k !== i));
  }

  async function handle(e: FormEvent) {
    e.preventDefault();
    if (text.trim() === "" && photos.length === 0) {
      return;
    }
    setBusy(true);
    setError(null);
    try {
      const blobs = await Promise.all(photos.map((p) => shrinkPhoto(p.file)));
      await onSubmit(text, blobs);
      photos.forEach((p) => URL.revokeObjectURL(p.url));
      setPhotos([]);
      setText("");
      setRound((r) => r + 1);
    } catch (err) {
      setError(err);
    } finally {
      setBusy(false);
    }
  }

  return (
    <form className="grid gap-3" onSubmit={handle}>
      {autoChecked && <ProofGuide />}
      <Textarea
        name="proof"
        rows={8}
        className="min-h-40"
        placeholder="Write your proof in Typst markup, or attach photos of your handwritten work."
        value={text}
        onChange={(e) => setText(e.target.value)}
      />
      {photos.length > 0 && (
        <ul className="grid grid-cols-3 gap-2" aria-label="Attached photos">
          {photos.map((p, i) => (
            <li key={p.url} className="relative">
              <img
                src={p.url}
                alt={`Page ${i + 1}`}
                className="aspect-[3/4] w-full rounded-md border object-cover"
              />
              <button
                type="button"
                onClick={() => remove(i)}
                aria-label={`Remove page ${i + 1}`}
                className="bg-background/90 absolute top-1 right-1 rounded-full border p-1"
              >
                <X className="size-3" />
              </button>
              <span className="bg-background/90 absolute bottom-1 left-1 rounded px-1.5 font-mono text-[10px]">
                {i + 1}
              </span>
            </li>
          ))}
        </ul>
      )}
      <div className="flex flex-wrap gap-2">
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={photos.length >= MAX_PHOTOS}
          onClick={() => camera.current?.click()}
        >
          <Camera />
          Take photo
        </Button>
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={photos.length >= MAX_PHOTOS}
          onClick={() => library.current?.click()}
        >
          <ImagePlus />
          Choose photos
        </Button>
        <input
          ref={camera}
          type="file"
          accept="image/*"
          capture="environment"
          hidden
          onChange={(e) => {
            add(e.target.files);
            e.target.value = "";
          }}
        />
        <input
          ref={library}
          type="file"
          name="photos"
          accept="image/jpeg,image/png,image/webp,image/*"
          multiple
          hidden
          onChange={(e) => {
            add(e.target.files);
            e.target.value = "";
          }}
        />
      </div>
      <PhoneHandoff
        key={round}
        problem={problem}
        contest={contest}
        room={MAX_PHOTOS - photos.length}
        onPhoto={addFromPhone}
      />
      <Button
        type="submit"
        disabled={busy || (text.trim() === "" && photos.length === 0)}
      >
        {busy ? "Uploading…" : "Submit proof"}
      </Button>
      <p className="text-muted-foreground text-xs">
        Up to {MAX_PHOTOS} photos. Location data is removed from every photo.{" "}
        {autoChecked
          ? "Typed proofs are checked line by line; photos and anything the judge cannot settle go to a reviewer."
          : "Proofs are queued for review."}
      </p>
      <ErrorText error={error} />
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

const GUIDE_EN = `Let $x$ with $x^2 - 5x + 6 = 0$.
Then $(x - 2)(x - 3) = 0$.
Case 1: $x - 2 = 0$, so $x = 2$.
Case 2: $x - 3 = 0$, so $x = 3$.
In both cases $x = 2$ or $x = 3$.`;

const GUIDE_RO = `Fie $x$ cu $x^2 - 5x + 6 = 0$.
Atunci $(x - 2)(x - 3) = 0$.
Cazul 1: $x - 2 = 0$, deci $x = 2$.
Cazul 2: $x - 3 = 0$, deci $x = 3$.
În ambele cazuri $x = 2$ sau $x = 3$.`;

// How to write a proof the judge can check (docs/proof-engine.md).
function ProofGuide() {
  return (
    <Accordion type="single" collapsible className="rounded-md border px-4">
      <AccordionItem value="guide" className="border-b-0">
        <AccordionTrigger className="py-3 hover:no-underline">
          How typed proofs are checked
        </AccordionTrigger>
        <AccordionContent className="text-muted-foreground grid gap-3">
          <ul className="list-disc space-y-1 pl-5">
            <li>
              Put math between <code className="font-mono">$…$</code>, one step
              per line. Chains like{" "}
              <code className="font-mono">$a = b = c$</code> are checked link by
              link.
            </li>
            <li>
              Join steps with ordinary words: Let, Then, So, Hence, or{" "}
              <code className="font-mono">=&gt;</code>. Romanian works too: Fie,
              Atunci, Deci, Rezultă.
            </li>
            <li>
              Number theory: write{" "}
              <code className="font-mono">$n^2 ≡ 1 (mod 8)$</code> and{" "}
              <code className="font-mono">$3 | n^3 - n$</code>. Cases like “Case
              1: <code className="font-mono">$n ≡ 0 (mod 3)$</code>” and “Let{" "}
              <code className="font-mono">$n = 3k + 1$</code>” are fine. A
              letter works as the modulus too, as in{" "}
              <code className="font-mono">$a^2 ≡ b^2 (mod m)$</code>; with{" "}
              <code className="font-mono">$p in PP$</code> (p prime), Fermat and
              Wilson are known.
            </li>
            <li>
              Inequalities: write{" "}
              <code className="font-mono">$a^2 + b^2 &gt;= 2ab$</code> (≥ and ≤
              work too). Each step is checked by an exact identity: known facts,
              their products and squares. Roots work as written:{" "}
              <code className="font-mono">$a + b &gt;= 2 sqrt(a b)$</code>,{" "}
              <code className="font-mono">$root(3, a b c)$</code> (state{" "}
              <code className="font-mono">$a, b &gt; 0$</code> first). Keep
              steps small; “By AM-GM” allows a bigger one.
            </li>
            <li>
              Contradiction: “Suppose, for contradiction, that{" "}
              <code className="font-mono">$sqrt(2)$</code> is rational.” Then
              write <code className="font-mono">$sqrt(2) = p/q$</code> with{" "}
              <code className="font-mono">$gcd(p, q) = 1$</code>, and end with a
              line that says “contradiction”. Going from{" "}
              <code className="font-mono">$2 | p^2$</code> to{" "}
              <code className="font-mono">$2 | p$</code> needs a reason: write
              “since 2 is prime” or prove it.
            </li>
            <li>
              Induction: “Base case: <code className="font-mono">$n = 1$</code>
              …”, then “Inductive step: assume …” for{" "}
              <code className="font-mono">$k$</code> and reach the statement for{" "}
              <code className="font-mono">$k + 1$</code>. Sums can be written{" "}
              <code className="font-mono">$1 + 2 + ... + n$</code> or{" "}
              <code className="font-mono">$sum_(i=1)^n i$</code>.
            </li>
            <li>
              Trigonometry: <code className="font-mono">sin</code>,{" "}
              <code className="font-mono">cos</code>,{" "}
              <code className="font-mono">tan</code> and{" "}
              <code className="font-mono">pi</code>, written{" "}
              <code className="font-mono">$sin 2x = 2 sin x cos x$</code> or{" "}
              <code className="font-mono">$sin^2 x$</code>; in a triangle, give{" "}
              <code className="font-mono">$A + B + C = pi$</code>.
            </li>
            <li>
              Logarithms: <code className="font-mono">ln</code>,{" "}
              <code className="font-mono">lg</code>,{" "}
              <code className="font-mono">$log_2 8$</code>,{" "}
              <code className="font-mono">exp</code>; give{" "}
              <code className="font-mono">$x &gt; 0$</code> before using{" "}
              <code className="font-mono">$ln(x y) = ln x + ln y$</code>.
            </li>
            <li>
              <code className="font-mono">floor</code>,{" "}
              <code className="font-mono">ceil</code>,{" "}
              <code className="font-mono">max</code> and{" "}
              <code className="font-mono">min</code> work as written: with{" "}
              <code className="font-mono">$n = 2k$</code>, the judge knows{" "}
              <code className="font-mono">$floor((n+1)/2) = k$</code>.
            </li>
            <li>
              Existence: name the numbers, then show they work: “Take{" "}
              <code className="font-mono">$a = 1$</code> and{" "}
              <code className="font-mono">$b = 2$</code>. Then{" "}
              <code className="font-mono">$a^2 + b^2 = 5$</code>.”
            </li>
            <li>
              Functional equations: “Setting{" "}
              <code className="font-mono">$x = y = 0$</code> gives …”
              substitutes into the given equation.
            </li>
            <li>
              Grading follows olympiad rules. A step that rests on a wrong one
              does not count; parts that do not keep their points. A correct
              proof loses 2 points for a lemma used without its reason (“
              <code className="font-mono">$a^2$</code> even, so{" "}
              <code className="font-mono">$a$</code> even”), 1 for a missing
              base case or a large unexplained inequality step, and 1 for a slip
              the conclusion does not need. “Without loss of generality” is fine
              when the problem is symmetric.
            </li>
            <li>
              For cases, start lines with “Case 1:”, “Case 2:” and finish with
              “In both cases …”. Write the conclusion out: the proof must state
              the goal.
            </li>
            <li>
              A wrong step is shown with numbers that break it. Steps the judge
              cannot check go to a reviewer instead of costing points.
            </li>
          </ul>
          <div className="grid gap-3 sm:grid-cols-2">
            <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-xs">
              {GUIDE_EN}
            </pre>
            <pre className="bg-muted/40 overflow-x-auto rounded-md border px-3 py-2 font-mono text-xs">
              {GUIDE_RO}
            </pre>
          </div>
        </AccordionContent>
      </AccordionItem>
    </Accordion>
  );
}
