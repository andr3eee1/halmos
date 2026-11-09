// /phone: the page a phone opens from the QR code on the PC's proof form.
// It needs no account and offers no navigation: take or pick photos, watch
// them upload, done. Its only credential is the upload token from the link's
// fragment (or one traded for the short code), which it keeps for this tab
// alone and removes from the address bar at once.

import {
  useEffect,
  useRef,
  useState,
  type FormEvent,
  type ReactNode,
} from "react";
import { Camera, Check, ImagePlus, TriangleAlert } from "lucide-react";

import { ErrorText } from "@/components/common";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { formatCountdown } from "@/format";
import {
  phoneStatus,
  redeemCode,
  tokenFromHash,
  uploadPhoto,
  type UploadStatus,
} from "@/handoff";
import { shrinkPhoto } from "@/photos";

const STORE = "halmos.phone-upload";

function readStored(): string | null {
  try {
    return window.sessionStorage.getItem(STORE);
  } catch {
    return null;
  }
}

function store(token: string | null) {
  try {
    if (token) {
      window.sessionStorage.setItem(STORE, token);
    } else {
      window.sessionStorage.removeItem(STORE);
    }
  } catch {
    // Private mode: the token lives in memory only.
  }
}

// initialToken takes the token from the fragment, then wipes the fragment
// so it is not left in the address bar, history or a shared screenshot.
function initialToken(): string | null {
  const fromHash = tokenFromHash(window.location.hash);
  if (fromHash) {
    store(fromHash);
    window.history.replaceState(null, "", window.location.pathname);
    return fromHash;
  }
  return readStored();
}

interface Item {
  key: number;
  url: string;
  progress: number;
  state: "waiting" | "uploading" | "done" | "failed";
  error?: string;
}

type Phase = "code" | "loading" | "ready" | "expired" | "done";

export function PhonePage() {
  const [token, setToken] = useState<string | null>(initialToken);
  const [phase, setPhase] = useState<Phase>(token ? "loading" : "code");
  const [status, setStatus] = useState<UploadStatus | null>(null);
  const [items, setItems] = useState<Item[]>([]);
  const [error, setError] = useState<unknown>(null);
  const [now, setNow] = useState(Date.now());
  const camera = useRef<HTMLInputElement>(null);
  const library = useRef<HTMLInputElement>(null);
  const nextKey = useRef(1);
  const queue = useRef<{ key: number; file: File }[]>([]);
  const running = useRef(false);

  useEffect(() => {
    document.title = "Upload proof photos · halmos";
    const meta = document.createElement("meta");
    meta.name = "referrer";
    meta.content = "no-referrer";
    document.head.appendChild(meta);
    return () => meta.remove();
  }, []);

  useEffect(() => {
    if (!token) {
      return;
    }
    let live = true;
    phoneStatus(token)
      .then((r) => {
        if (live) {
          setStatus(r.upload);
          setPhase("ready");
        }
      })
      .catch((err) => {
        if (live) {
          expireOr(err);
        }
      });
    return () => {
      live = false;
    };
  }, [token]);

  useEffect(() => {
    const t = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(t);
  }, []);

  const left = status ? new Date(status.expires_at).getTime() - now : 1;
  useEffect(() => {
    if (phase === "ready" && left <= 0) {
      setPhase("expired");
      store(null);
    }
  }, [phase, left]);

  function expireOr(err: unknown) {
    const code = (err as { status?: number }).status;
    if (code === 410 || code === 401) {
      store(null);
      setPhase("expired");
    } else {
      setError(err);
      setPhase((p) => (p === "loading" ? "code" : p));
    }
  }

  function patch(key: number, change: Partial<Item>) {
    setItems((all) =>
      all.map((i) => (i.key === key ? { ...i, ...change } : i)),
    );
  }

  // Uploads go one at a time: on mobile data, parallel uploads only make
  // each one slower and the first one later.
  async function drain() {
    if (running.current || !token) {
      return;
    }
    running.current = true;
    while (queue.current.length > 0) {
      const { key, file } = queue.current.shift()!;
      patch(key, { state: "uploading" });
      try {
        const blob = await shrinkPhoto(file);
        const r = await uploadPhoto(token, blob, (f) =>
          patch(key, { progress: f }),
        );
        patch(key, { state: "done", progress: 1 });
        setStatus(r.upload);
      } catch (err) {
        const message = err instanceof Error ? err.message : "upload failed";
        patch(key, { state: "failed", error: message });
        if ((err as { status?: number }).status === 410) {
          queue.current = [];
          expireOr(err);
        }
      }
    }
    running.current = false;
  }

  const inFlight = items.filter(
    (i) => i.state === "waiting" || i.state === "uploading",
  ).length;
  const sent = status?.photos ?? 0;
  const room = (status?.max_photos ?? 0) - sent - inFlight;

  function add(files: FileList | null) {
    if (!files) {
      return;
    }
    setError(null);
    const picked = Array.from(files).filter((f) => f.type.startsWith("image/"));
    if (picked.length > room) {
      setError(
        new Error(`Only ${Math.max(room, 0)} more photo(s) fit in this proof.`),
      );
    }
    const accepted = picked.slice(0, Math.max(room, 0)).map((file) => ({
      key: nextKey.current++,
      file,
    }));
    setItems((all) => [
      ...all,
      ...accepted.map((a) => ({
        key: a.key,
        url: URL.createObjectURL(a.file),
        progress: 0,
        state: "waiting" as const,
      })),
    ]);
    queue.current.push(...accepted);
    drain();
  }

  // Thumbnails are object URLs; release them with the page.
  const liveItems = useRef(items);
  liveItems.current = items;
  useEffect(
    () => () => liveItems.current.forEach((i) => URL.revokeObjectURL(i.url)),
    [],
  );

  async function redeem(code: string) {
    setError(null);
    try {
      const r = await redeemCode(code);
      store(r.token);
      setStatus(r.upload);
      setToken(r.token);
      setPhase("ready");
    } catch (err) {
      setError(err);
    }
  }

  function finish() {
    store(null);
    setToken(null);
    setPhase("done");
  }

  return (
    <main className="mx-auto flex min-h-svh w-full max-w-md flex-col gap-5 px-4 py-6">
      <header className="flex items-center gap-2 text-[15px] font-semibold tracking-tight">
        <span className="bg-foreground inline-block size-3" aria-hidden />
        halmos
        <span className="text-muted-foreground font-normal">
          · proof photos
        </span>
      </header>

      {phase === "code" && <CodeForm onSubmit={redeem} />}
      {phase === "loading" && (
        <p className="text-muted-foreground text-sm">Checking the link…</p>
      )}
      {phase === "expired" && (
        <Notice icon={<TriangleAlert />} title="This link has expired">
          Upload links last 15 minutes and stop working once the proof is
          submitted. Press “Use your phone” on your computer for a new one.
        </Notice>
      )}
      {phase === "done" && (
        <Notice icon={<Check />} title="All done">
          {sent} photo{sent === 1 ? " is" : "s are"} on your computer. You can
          close this page.
        </Notice>
      )}

      {phase === "ready" && status && (
        <>
          <div className="grid gap-1">
            <h1 className="text-xl font-semibold">
              Photograph your handwritten proof
            </h1>
            <p className="text-muted-foreground text-sm">
              Each photo appears on your computer as soon as it is uploaded. One
              page per photo, in order.
            </p>
          </div>
          <div className="grid grid-cols-2 gap-2">
            <Button
              type="button"
              size="lg"
              disabled={room <= 0}
              onClick={() => camera.current?.click()}
            >
              <Camera />
              Take photo
            </Button>
            <Button
              type="button"
              size="lg"
              variant="outline"
              disabled={room <= 0}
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
          <p className="text-muted-foreground text-xs" role="status">
            {sent} of {status.max_photos} photos sent · link expires in{" "}
            <span className="font-mono tabular-nums">
              {formatCountdown(left)}
            </span>
          </p>
          {items.length > 0 && (
            <ul className="grid grid-cols-3 gap-2" aria-label="Your photos">
              {items.map((item, i) => (
                <PhotoTile key={item.key} item={item} n={i + 1} />
              ))}
            </ul>
          )}
          <ErrorText error={error} />
          <Button
            type="button"
            variant="secondary"
            disabled={inFlight > 0 || sent === 0}
            onClick={finish}
          >
            {inFlight > 0 ? `Uploading ${inFlight}…` : "Done"}
          </Button>
        </>
      )}
      {phase !== "ready" && <ErrorText error={error} />}
    </main>
  );
}

function PhotoTile({ item, n }: { item: Item; n: number }) {
  const label =
    item.state === "done"
      ? "sent"
      : item.state === "failed"
        ? "failed"
        : item.state === "uploading"
          ? `${Math.round(item.progress * 100)}%`
          : "waiting";
  return (
    <li
      className="relative"
      data-state={item.state}
      aria-label={`Photo ${n}: ${label}`}
    >
      <img
        src={item.url}
        alt=""
        className="aspect-[3/4] w-full rounded-md border object-cover"
      />
      <span className="bg-background/90 absolute bottom-1 left-1 rounded px-1.5 font-mono text-[10px]">
        {label}
      </span>
      {(item.state === "uploading" || item.state === "waiting") && (
        <span
          className="bg-foreground absolute bottom-0 left-0 h-1 rounded-b-md transition-[width]"
          style={{ width: `${item.progress * 100}%` }}
          role="progressbar"
          aria-valuenow={Math.round(item.progress * 100)}
          aria-valuemin={0}
          aria-valuemax={100}
        />
      )}
      {item.state === "failed" && (
        <p className="text-destructive mt-1 text-[11px] leading-tight">
          {item.error}
        </p>
      )}
    </li>
  );
}

function CodeForm({ onSubmit }: { onSubmit: (code: string) => Promise<void> }) {
  const [code, setCode] = useState("");
  const [busy, setBusy] = useState(false);
  async function handle(e: FormEvent) {
    e.preventDefault();
    setBusy(true);
    await onSubmit(code);
    setBusy(false);
  }
  return (
    <form className="grid gap-3" onSubmit={handle}>
      <h1 className="text-xl font-semibold">Enter the code</h1>
      <p className="text-muted-foreground text-sm">
        Scan the QR code on your computer, or type the 8-character code shown
        next to it.
      </p>
      <Input
        name="code"
        aria-label="Code"
        className="font-mono text-lg tracking-widest uppercase"
        placeholder="ABCD-EFGH"
        autoComplete="off"
        autoCapitalize="characters"
        spellCheck={false}
        maxLength={12}
        value={code}
        onChange={(e) => setCode(e.target.value)}
      />
      <Button type="submit" disabled={busy || code.trim().length < 8}>
        Continue
      </Button>
    </form>
  );
}

function Notice({
  icon,
  title,
  children,
}: {
  icon: ReactNode;
  title: string;
  children: ReactNode;
}) {
  return (
    <div className="grid gap-2 rounded-md border p-4">
      <p className="flex items-center gap-2 font-medium [&_svg]:size-4">
        {icon}
        {title}
      </p>
      <p className="text-muted-foreground text-sm">{children}</p>
    </div>
  );
}
