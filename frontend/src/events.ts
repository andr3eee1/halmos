// Live events from /ws/events: your own verdicts, "standings" pings when a
// scoreboard changes, rating updates, and photos arriving from your phone.
// One shared connection with exponential-backoff reconnects.

import { useEffect, useRef } from "react";

export type LiveEvent =
  | { type: "hello"; user: string | null }
  | {
      type: "verdict";
      submission_id: number;
      user_id: number;
      problem_id: number;
      contest_id: number | null;
      checkpoint_id: number | null;
      attempt: number;
      status: "judged" | "review";
      verdict: string | null;
      score: number | null;
    }
  | { type: "standings"; contest_id: number }
  | { type: "ratings"; contest_id: number; players: number }
  | {
      type: "handoff";
      handoff: string;
      action: "connected" | "photo" | "closed";
    };

type Listener = (e: LiveEvent) => void;

class EventStream {
  private ws: WebSocket | null = null;
  private listeners = new Set<Listener>();
  private backoff = 500;
  private timer: number | undefined;

  subscribe(fn: Listener): () => void {
    this.listeners.add(fn);
    if (!this.ws) {
      this.connect();
    }
    return () => this.listeners.delete(fn);
  }

  reconnect() {
    this.ws?.close();
    this.ws = null;
    this.backoff = 500;
    if (this.listeners.size > 0) {
      this.connect();
    }
  }

  private connect() {
    window.clearTimeout(this.timer);
    const scheme = location.protocol === "https:" ? "wss" : "ws";
    const ws = new WebSocket(`${scheme}://${location.host}/ws/events`);
    this.ws = ws;
    ws.onopen = () => {
      this.backoff = 500;
    };
    ws.onmessage = (msg) => {
      let event: LiveEvent;
      try {
        event = JSON.parse(msg.data);
      } catch {
        return;
      }
      this.listeners.forEach((fn) => fn(event));
    };
    ws.onclose = () => {
      if (this.ws !== ws) {
        return; // replaced by reconnect()
      }
      this.ws = null;
      this.timer = window.setTimeout(() => this.connect(), this.backoff);
      this.backoff = Math.min(this.backoff * 2, 30000);
    };
  }
}

export const events = new EventStream();

// useLiveEvents calls `fn` for every event while the component is mounted.
export function useLiveEvents(fn: Listener) {
  const ref = useRef(fn);
  ref.current = fn;
  useEffect(() => events.subscribe((e) => ref.current(e)), []);
}
