// For staff: the whole proof as one tree. The proof at the top, then its
// blocks (cases, contradiction, induction), its claims coloured by the
// judge's status, and under each claim its expression tree. Dashed arrows
// show which earlier claims a step uses. Click a claim to fold its
// expression; zoom to fit long proofs.

import { Maximize2, Minus, Plus } from "lucide-react";
import { useLayoutEffect, useMemo, useRef, useState } from "react";

import type { ProofGraph, ProofStep, ProofStepStatus } from "@/api";
import { STATUS } from "@/components/ProofReport";
import { Legend, PAD, TreeSvg, flatten } from "@/components/TreeSvg";
import { Button } from "@/components/ui/button";
import { Switch } from "@/components/ui/switch";
import {
  dependencies,
  NODE_H,
  layoutRight,
  wholeProofTree,
  type AstNode,
  type Placed,
} from "@/proofTree";

type Claim = ProofGraph["claims"][number];

export function stepFor(c: Claim, steps: ProofStep[] | undefined) {
  return (
    steps?.find((s) => s.line === c.line && s.col === c.col) ??
    steps?.find((s) => s.line === c.line && s.math === c.math)
  );
}

// A claim's colour: how the judge took its step.
function statusColor(s: ProofStepStatus | undefined): string {
  switch (s) {
    case "ok":
      return "var(--ok)";
    case "wrong":
    case "domain":
    case "invalid":
    case "parse":
    case "circular":
      return "var(--bad)";
    case "gap":
    case "review":
      return "var(--warn)";
    default:
      return "var(--muted-foreground)";
  }
}

const MIN_SCALE = 0.3;
const MAX_SCALE = 1.6;

export function ProofWhole({
  graph,
  steps,
}: {
  graph: ProofGraph;
  steps?: ProofStep[];
}) {
  const [folded, setFolded] = useState<Set<number>>(new Set());
  const [arrows, setArrows] = useState(true);
  const [scale, setScale] = useState(1);
  const box = useRef<HTMLDivElement>(null);

  const stepOf = useMemo(
    () => graph.claims.map((c) => stepFor(c, steps)),
    [graph, steps],
  );
  const tree = useMemo(
    () =>
      wholeProofTree(graph, (i) => !folded.has(i) && !graph.claims[i].marker),
    [graph, folded],
  );
  const { root, width, height } = useMemo(() => layoutRight(tree), [tree]);
  const byClaim = useMemo(() => {
    const m = new Map<number, Placed>();
    for (const p of flatten(root)) {
      if (p.node.claim !== undefined) {
        m.set(p.node.claim, p);
      }
    }
    return m;
  }, [root]);
  const edges = useMemo(() => {
    const from = new Map<number, number[]>();
    stepOf.forEach((s, i) => {
      const lines = (s?.from ?? []).filter((l) => l > 0);
      if (lines.length) {
        from.set(i, lines);
      }
    });
    return dependencies(graph, from);
  }, [graph, stepOf]);

  function fit() {
    const cw = box.current?.clientWidth ?? 0;
    if (cw > 0) {
      const s = (cw - 4) / (width + 2 * PAD);
      setScale(Math.min(1, Math.max(MIN_SCALE, s)));
    }
  }
  // Fit once, when the proof first shows.
  useLayoutEffect(fit, [graph]);

  function zoom(by: number) {
    setScale((s) =>
      Math.min(
        MAX_SCALE,
        Math.max(MIN_SCALE, Math.round((s + by) * 100) / 100),
      ),
    );
  }

  function toggle(n: AstNode) {
    if (n.claim === undefined || graph.claims[n.claim].marker) {
      return;
    }
    const i = n.claim;
    setFolded((cur) => {
      const next = new Set(cur);
      if (next.has(i)) {
        next.delete(i);
      } else {
        next.add(i);
      }
      return next;
    });
  }

  const blocks = graph.groups.length;
  const overlay = arrows && (
    <g
      fill="none"
      stroke="var(--tier-proposition)"
      strokeWidth={1.4}
      strokeDasharray="5 4"
      opacity={0.6}
      markerEnd="url(#uses)"
      pointerEvents="none"
    >
      {edges.map(([s, t], i) => {
        const a = byClaim.get(s);
        const b = byClaim.get(t);
        if (!a || !b) {
          return null;
        }
        // Claims stack top to bottom: the arrow bows out to their left.
        const sx = a.x - a.w / 2;
        const tx = b.x - b.w / 2;
        const sy = a.y + NODE_H / 2;
        const ty = b.y + NODE_H / 2;
        const bow = Math.min(
          Math.min(sx, tx) + PAD - 2,
          16 + Math.abs(ty - sy) * 0.08,
          64,
        );
        return (
          <path
            key={i}
            d={`M${sx},${sy} C${sx - bow},${sy} ${tx - bow},${ty} ${tx - 1},${ty}`}
          />
        );
      })}
    </g>
  );

  return (
    <div className="grid min-w-0 gap-3">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2 text-sm">
        <span className="text-muted-foreground text-xs">
          {graph.claims.length} claim{graph.claims.length === 1 ? "" : "s"}
          {blocks ? ` · ${blocks} block${blocks === 1 ? "" : "s"}` : ""}
          {edges.length ? ` · ${edges.length} uses` : ""}
        </span>
        <div className="flex items-center gap-1">
          <Button
            variant="outline"
            size="sm"
            onClick={() => setFolded(new Set())}
          >
            Expand all
          </Button>
          <Button
            variant="outline"
            size="sm"
            onClick={() => setFolded(new Set(graph.claims.map((_, i) => i)))}
          >
            Fold all
          </Button>
        </div>
        <label className="flex items-center gap-2 text-xs">
          <Switch checked={arrows} onCheckedChange={setArrows} />
          Show uses
        </label>
        <div className="ml-auto flex items-center gap-1">
          <Button
            variant="outline"
            size="icon"
            className="size-8"
            onClick={() => zoom(-0.1)}
            aria-label="Zoom out"
          >
            <Minus className="size-4" />
          </Button>
          <span className="text-muted-foreground w-11 text-center font-mono text-xs">
            {Math.round(scale * 100)}%
          </span>
          <Button
            variant="outline"
            size="icon"
            className="size-8"
            onClick={() => zoom(0.1)}
            aria-label="Zoom in"
          >
            <Plus className="size-4" />
          </Button>
          <Button
            variant="outline"
            size="icon"
            className="size-8"
            onClick={fit}
            aria-label="Fit to width"
          >
            <Maximize2 className="size-4" />
          </Button>
        </div>
      </div>
      <div
        ref={box}
        className="bg-muted/20 max-h-[75vh] overflow-auto rounded-md border"
      >
        <TreeSvg
          right
          root={root}
          width={width}
          height={height}
          scale={scale}
          label="Whole proof tree"
          colorOf={(n) =>
            n.kind === "claim" && n.claim !== undefined
              ? statusColor(stepOf[n.claim]?.status)
              : undefined
          }
          titleOf={(n) => {
            if (n.kind !== "claim" || n.claim === undefined) {
              return `${n.kind}: ${n.raw}`;
            }
            const c = graph.claims[n.claim];
            const s = stepOf[n.claim];
            const st = s ? STATUS[s.status].label : "not checked";
            return [
              `line ${c.line}: ${c.math}`,
              `${c.role} · ${st}${s?.tactic ? ` · ${s.tactic}` : ""}`,
              s?.reason ?? "",
              "click to fold or unfold",
            ]
              .filter(Boolean)
              .join("\n");
          }}
          onNodeClick={toggle}
          overlay={overlay}
          defs={
            <marker
              id="uses"
              viewBox="0 0 10 10"
              refX="9"
              refY="5"
              markerWidth="7"
              markerHeight="7"
              orient="auto-start-reverse"
            >
              <path d="M0,0 L10,5 L0,10 z" fill="var(--tier-proposition)" />
            </marker>
          }
        />
      </div>
      <Legend
        tree={tree}
        extra={
          <>
            {(
              [
                ["ok", "verified"],
                ["review", "review or gap"],
                ["wrong", "wrong"],
              ] as const
            ).map(([s, label]) => (
              <li key={s} className="flex items-center gap-1.5">
                <span
                  className="h-2.5 w-1 rounded-sm"
                  style={{ background: statusColor(s) }}
                />
                {label}
              </li>
            ))}
            {arrows && (
              <li className="flex items-center gap-1.5">
                <svg width="22" height="8" aria-hidden>
                  <path
                    d="M1,4 H21"
                    stroke="var(--tier-proposition)"
                    strokeDasharray="4 3"
                    strokeWidth="1.4"
                  />
                </svg>
                uses an earlier line
              </li>
            )}
          </>
        }
      />
    </div>
  );
}
