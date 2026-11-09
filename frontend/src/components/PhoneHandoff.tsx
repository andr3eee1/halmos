// "Use your phone" on the proof form: a QR code for a one-time upload link.
// Photos taken on the phone arrive here live and join the form's photos.
// The session is revoked when this panel goes away (page closed, proof sent,
// panel closed) and expires on its own after 15 minutes.

import { useEffect, useMemo, useRef, useState } from "react";
import { Smartphone, X } from "lucide-react";

import { ErrorText } from "@/components/common";
import { Button } from "@/components/ui/button";
import { useLiveEvents } from "@/events";
import { formatCountdown } from "@/format";
import {
  createHandoff,
  fetchHandoffPhoto,
  formatCode,
  getHandoff,
  missingPhotos,
  phoneLink,
  qrModules,
  qrPath,
  revokeHandoff,
  shortLink,
  type Handoff,
} from "@/handoff";

export function QrCode({ text, label }: { text: string; label: string }) {
  const modules = useMemo(() => qrModules(text), [text]);
  const size = modules.length;
  return (
    <svg
      role="img"
      aria-label={label}
      viewBox={`0 0 ${size} ${size}`}
      shapeRendering="crispEdges"
      className="size-44 rounded-md bg-white"
    >
      <path d={qrPath(modules)} fill="#000" />
    </svg>
  );
}

type Phase = "idle" | "starting" | "open" | "expired";

export function PhoneHandoff({
  problem,
  contest,
  room,
  onPhoto,
}: {
  problem: string;
  contest?: string | null;
  room: number; // photos the form can still take
  onPhoto: (file: File) => void;
}) {
  const [phase, setPhase] = useState<Phase>("idle");
  const [session, setSession] = useState<Handoff | null>(null);
  const [connected, setConnected] = useState(false);
  const [received, setReceived] = useState(0);
  const [error, setError] = useState<unknown>(null);
  const [now, setNow] = useState(Date.now());

  // Ordinals already handed to the form, and the session the page holds,
  // read by callbacks that outlive a render.
  const taken = useRef(new Set<number>());
  const current = useRef<Handoff | null>(null);
  current.current = session;
  const roomRef = useRef(room);
  roomRef.current = room;
  const onPhotoRef = useRef(onPhoto);
  onPhotoRef.current = onPhoto;
  const syncing = useRef(false);

  // sync fetches every photo the server holds that the form lacks. Live
  // events trigger it at once; a slow poll covers a dropped connection.
  async function sync() {
    const s = current.current;
    if (!s || syncing.current) {
      return;
    }
    syncing.current = true;
    try {
      const { handoff } = await getHandoff(s.id);
      for (const p of missingPhotos(handoff.photos, taken.current)) {
        taken.current.add(p.ordinal);
        if (roomRef.current <= 0) {
          setError(new Error("The proof already has the most photos allowed."));
          continue;
        }
        roomRef.current--;
        onPhotoRef.current(await fetchHandoffPhoto(s.id, p));
        setReceived((n) => n + 1);
      }
    } catch (err) {
      if ((err as { status?: number }).status === 410) {
        setPhase("expired");
      } else {
        setError(err);
      }
    } finally {
      syncing.current = false;
    }
  }

  useLiveEvents((e) => {
    if (e.type !== "handoff" || e.handoff !== current.current?.id) {
      return;
    }
    if (e.action === "connected") {
      setConnected(true);
    } else if (e.action === "photo") {
      setConnected(true);
      sync();
    } else if (e.action === "closed") {
      setSession(null);
      setPhase("expired");
    }
  });

  // While a session is open: tick the countdown, poll as a fallback.
  useEffect(() => {
    if (phase !== "open") {
      return;
    }
    const tick = window.setInterval(() => setNow(Date.now()), 1000);
    const poll = window.setInterval(() => sync(), 5000);
    return () => {
      window.clearInterval(tick);
      window.clearInterval(poll);
    };
  }, [phase]);

  const left = session ? new Date(session.expires_at).getTime() - now : 0;
  useEffect(() => {
    if (phase === "open" && left <= 0) {
      setPhase("expired");
      setSession(null);
    }
  }, [phase, left]);

  // Revoke on unmount and when the tab is closed.
  useEffect(() => {
    const close = () => {
      if (current.current) {
        revokeHandoff(current.current.id);
      }
    };
    window.addEventListener("pagehide", close);
    return () => {
      window.removeEventListener("pagehide", close);
      close();
    };
  }, []);

  async function start() {
    setPhase("starting");
    setError(null);
    setConnected(false);
    setReceived(0);
    taken.current = new Set();
    try {
      const { handoff } = await createHandoff(problem, contest);
      setSession(handoff);
      setNow(Date.now());
      setPhase("open");
    } catch (err) {
      setError(err);
      setPhase("idle");
    }
  }

  function stop() {
    if (session) {
      revokeHandoff(session.id);
    }
    setSession(null);
    setPhase("idle");
  }

  if (phase === "idle" || phase === "starting") {
    return (
      <div className="grid gap-2">
        <Button
          type="button"
          variant="outline"
          size="sm"
          className="justify-self-start"
          disabled={phase === "starting" || room <= 0}
          onClick={start}
        >
          <Smartphone />
          Use your phone
        </Button>
        <ErrorText error={error} />
      </div>
    );
  }

  if (phase === "expired" || !session?.token) {
    return (
      <div className="phone-handoff grid gap-2 rounded-md border p-3 text-sm">
        <p className="text-muted-foreground">
          The phone link has expired.
          {received > 0 &&
            ` ${received} photo${received === 1 ? " was" : "s were"} added.`}
        </p>
        <Button
          type="button"
          variant="outline"
          size="sm"
          className="justify-self-start"
          disabled={room <= 0}
          onClick={start}
        >
          <Smartphone />
          New phone link
        </Button>
        <ErrorText error={error} />
      </div>
    );
  }

  const link = phoneLink(window.location.origin, session.token);
  return (
    <section
      className="phone-handoff relative grid gap-3 rounded-md border p-3 text-sm sm:grid-cols-[auto_1fr]"
      aria-label="Upload photos from your phone"
      data-link={link}
    >
      <button
        type="button"
        onClick={stop}
        aria-label="Close phone link"
        className="text-muted-foreground hover:text-foreground absolute top-2 right-2"
      >
        <X className="size-4" />
      </button>
      <QrCode text={link} label="QR code for the phone upload link" />
      <div className="grid content-start gap-2 pr-6">
        <p className="font-medium">Scan with your phone's camera</p>
        <p className="text-muted-foreground">
          No sign-in needed there. Or open{" "}
          <span className="text-foreground font-mono">
            {shortLink(window.location.origin)}
          </span>{" "}
          and enter{" "}
          <span
            className="text-foreground font-mono tracking-wider"
            data-testid="handoff-code"
          >
            {formatCode(session.code ?? "")}
          </span>
          .
        </p>
        <p role="status" aria-live="polite">
          {received > 0
            ? `${received} photo${received === 1 ? "" : "s"} received from your phone.`
            : connected
              ? "Phone connected. Waiting for photos…"
              : "Waiting for your phone…"}
        </p>
        <p className="text-muted-foreground text-xs">
          Link expires in{" "}
          <span className="font-mono tabular-nums">
            {formatCountdown(left)}
          </span>
          . It only uploads photos to this proof, and stops working when you
          submit or leave this page.
        </p>
        <ErrorText error={error} />
      </div>
    </section>
  );
}
