// For staff: the proof as the parser read it. On the left, an outline of
// branches (cases, contradiction, induction) and the claims in each, with
// the status the judge gave them; on the right, the selected claim's
// expression tree. Built from the report's `graph` (src/proofTree.ts).

import { GitBranch, ListTree } from "lucide-react";
import { useMemo, useState } from "react";

import type { ProofGraph, ProofStep } from "@/api";
import { Tex } from "@/components/common";
import { STATUS } from "@/components/ProofReport";
import { Badge } from "@/components/ui/badge";
import { cn } from "@/lib/utils";
import {
  BRANCH_KIND,
  GROUP_KIND,
  NODE_H,
  branchItems,
  layout,
  statementTree,
  treeSize,
  type AstKind,
  type AstNode,
  type Placed,
} from "@/proofTree";
import { typstMathToLatex } from "@/typst";

type Claim = ProofGraph["claims"][number];

// Node colours by kind, from the theme's tier palette (light and dark).
const KIND: Record<AstKind, { color: string; label: string }> = {
  rel: { color: "var(--foreground)", label: "relation" },
  logic: { color: "var(--foreground)", label: "or" },
  op: { color: "var(--tier-proposition)", label: "operator" },
  fn: { color: "var(--tier-theorem)", label: "function" },
  var: { color: "var(--tier-corollary)", label: "variable" },
  num: { color: "var(--tier-axiom)", label: "number" },
};

function stepFor(c: Claim, steps: ProofStep[] | undefined) {
  return (
    steps?.find((s) => s.line === c.line && s.col === c.col) ??
    steps?.find((s) => s.line === c.line && s.math === c.math)
  );
}

export function ProofStructure({
  graph,
  steps,
}: {
  graph: ProofGraph;
  steps?: ProofStep[];
}) {
  const [selected, setSelected] = useState(() =>
    Math.max(
      0,
      graph.claims.findIndex((c) => !c.marker),
    ),
  );
  const claim = graph.claims[selected];

  if (!graph.claims.length) {
    return (
      <p className="text-muted-foreground text-sm">
        The parser found no math in this proof.
      </p>
    );
  }

  return (
    <div className="grid items-start gap-4 lg:grid-cols-[minmax(0,22rem)_minmax(0,1fr)]">
      <nav aria-label="Proof outline" className="grid gap-2 text-sm">
        <Branch
          graph={graph}
          id={0}
          steps={steps}
          selected={selected}
          onSelect={setSelected}
        />
        {graph.errors.length > 0 && (
          <div className="border-bad/40 bg-bad/5 grid gap-1 rounded-md border px-3 py-2">
            <span className="text-bad text-xs font-medium">Parse errors</span>
            {graph.errors.map((e, i) => (
              <span key={i} className="font-mono text-xs">
                {e.line}:{e.col} {e.message}
              </span>
            ))}
          </div>
        )}
      </nav>
      {claim && <ClaimTree claim={claim} step={stepFor(claim, steps)} />}
    </div>
  );
}

function Branch({
  graph,
  id,
  steps,
  selected,
  onSelect,
}: {
  graph: ProofGraph;
  id: number;
  steps?: ProofStep[];
  selected: number;
  onSelect: (i: number) => void;
}) {
  const items = branchItems(graph, id);
  if (!items.length) {
    return null;
  }
  return (
    <ol className="grid gap-1">
      {items.map((it) =>
        it.type === "claim" ? (
          <li key={`c${it.index}`}>
            <ClaimRow
              claim={graph.claims[it.index]}
              step={stepFor(graph.claims[it.index], steps)}
              active={selected === it.index}
              onClick={() => onSelect(it.index)}
            />
          </li>
        ) : (
          <li key={`g${it.id}`}>
            <Group
              graph={graph}
              id={it.id}
              steps={steps}
              selected={selected}
              onSelect={onSelect}
            />
          </li>
        ),
      )}
    </ol>
  );
}

function Group({
  graph,
  id,
  steps,
  selected,
  onSelect,
}: {
  graph: ProofGraph;
  id: number;
  steps?: ProofStep[];
  selected: number;
  onSelect: (i: number) => void;
}) {
  const g = graph.groups[id];
  return (
    <div className="grid gap-1.5 py-1">
      <div className="text-muted-foreground flex items-center gap-1.5 text-xs font-medium tracking-wide uppercase">
        <GitBranch className="size-3.5" />
        {GROUP_KIND[g.kind] ?? "Group"}
        {g.close_line !== null && (
          <span className="font-normal normal-case">
            · closed on line {g.close_line}
          </span>
        )}
      </div>
      <div className="grid gap-2">
        {g.branches.map((bid) => {
          const b = graph.branches[bid];
          const kind = BRANCH_KIND[b.kind] ?? "Branch";
          return (
            <section
              key={bid}
              className="border-border grid gap-1 border-l-2 pl-3"
              aria-label={`${kind} ${b.label}`.trim()}
            >
              <span className="text-xs font-medium">
                {kind}
                {b.label && b.kind === 0 ? ` ${b.label}` : ""}
                <span className="text-muted-foreground font-normal">
                  {" "}
                  · line {b.line}
                </span>
              </span>
              <Branch
                graph={graph}
                id={bid}
                steps={steps}
                selected={selected}
                onSelect={onSelect}
              />
            </section>
          );
        })}
      </div>
    </div>
  );
}

function ClaimRow({
  claim,
  step,
  active,
  onClick,
}: {
  claim: Claim;
  step?: ProofStep;
  active: boolean;
  onClick: () => void;
}) {
  const st = step ? STATUS[step.status] : null;
  const Icon = st?.icon;
  return (
    <button
      type="button"
      onClick={onClick}
      aria-pressed={active}
      className={cn(
        "hover:bg-muted/60 grid w-full grid-cols-[2.5rem_1rem_minmax(0,1fr)] items-center gap-2 rounded-md px-2 py-1 text-left",
        active && "bg-muted ring-ring/40 ring-1",
      )}
    >
      <span className="text-muted-foreground font-mono text-xs">
        {claim.line}:{claim.col}
      </span>
      {Icon ? (
        <Icon className={cn("size-4", st.tone)} aria-label={st.label} />
      ) : (
        <span />
      )}
      <span className="flex min-w-0 items-center gap-1.5">
        <span className="min-w-0 truncate">
          <Tex latex={typstMathToLatex(claim.math)} />
        </span>
        {claim.role !== "derive" && (
          <Badge variant="outline" className="shrink-0 px-1.5 py-0 text-[10px]">
            {claim.role}
          </Badge>
        )}
        {claim.marker && (
          <Badge variant="outline" className="shrink-0 px-1.5 py-0 text-[10px]">
            marker
          </Badge>
        )}
      </span>
    </button>
  );
}

function ClaimTree({ claim, step }: { claim: Claim; step?: ProofStep }) {
  const tree = useMemo(() => statementTree(claim.statement), [claim]);
  const size = treeSize(tree);
  const st = step ? STATUS[step.status] : null;
  return (
    <section
      aria-label="Expression tree"
      className="grid min-w-0 gap-3 rounded-md border p-3 lg:sticky lg:top-20"
    >
      <header className="flex flex-wrap items-center gap-x-3 gap-y-1">
        <ListTree className="text-muted-foreground size-4" />
        <span className="text-base">
          <Tex latex={typstMathToLatex(claim.math)} />
        </span>
        <span className="text-muted-foreground text-xs">
          line {claim.line} · {claim.role}
          {claim.arrow ? " · after ⇒" : ""}
          {claim.cite ? ` · cites ${claim.cite}` : ""} · {size.nodes} nodes,
          depth {size.depth}
        </span>
        {st && (
          <span className={cn("text-xs font-medium", st.tone)}>
            {st.label}
            {step?.tactic ? ` · ${step.tactic}` : ""}
          </span>
        )}
      </header>
      <AstView tree={tree} />
      <Legend tree={tree} />
      <details className="text-xs">
        <summary className="text-muted-foreground cursor-pointer">
          Raw statement
        </summary>
        <pre className="bg-muted/40 mt-2 overflow-x-auto rounded-md border px-3 py-2 font-mono whitespace-pre-wrap">
          {JSON.stringify(claim.statement, null, 2)}
        </pre>
      </details>
    </section>
  );
}

function Legend({ tree }: { tree: AstNode }) {
  const used = new Set<AstKind>();
  (function walk(n: AstNode) {
    used.add(n.kind);
    n.kids.forEach(walk);
  })(tree);
  return (
    <ul className="text-muted-foreground flex flex-wrap gap-x-4 gap-y-1 text-xs">
      {(Object.keys(KIND) as AstKind[])
        .filter((k) => used.has(k) && k !== "logic")
        .map((k) => (
          <li key={k} className="flex items-center gap-1.5">
            <span
              className="size-2.5 rounded-sm border"
              style={{
                borderColor: KIND[k].color,
                background: `color-mix(in srgb, ${KIND[k].color} 14%, transparent)`,
              }}
            />
            {KIND[k].label}
          </li>
        ))}
    </ul>
  );
}

const PAD = 8;

function AstView({ tree }: { tree: AstNode }) {
  const { root, width, height } = useMemo(() => layout(tree), [tree]);
  const nodes: Placed[] = [];
  (function walk(p: Placed) {
    nodes.push(p);
    p.kids.forEach(walk);
  })(root);
  return (
    <div className="bg-muted/20 overflow-x-auto rounded-md border">
      <svg
        role="img"
        aria-label="Expression tree"
        width={width + 2 * PAD}
        height={height + 2 * PAD}
        viewBox={`${-PAD} ${-PAD} ${width + 2 * PAD} ${height + 2 * PAD}`}
        className="mx-auto block"
      >
        <g fill="none" stroke="var(--border)" strokeWidth={1.5}>
          {nodes.flatMap((p) =>
            p.kids.map((k, i) => {
              const y1 = p.y + NODE_H;
              const y2 = k.y;
              const mid = (y1 + y2) / 2;
              return (
                <path
                  key={`${p.x},${p.y}-${i}`}
                  d={`M${p.x},${y1} C${p.x},${mid} ${k.x},${mid} ${k.x},${y2}`}
                />
              );
            }),
          )}
        </g>
        {nodes.map((p, i) => {
          const k = KIND[p.node.kind];
          return (
            <g key={i} transform={`translate(${p.x - p.w / 2},${p.y})`}>
              <title>
                {k.label}: {p.node.raw}
              </title>
              <rect
                width={p.w}
                height={NODE_H}
                rx={p.node.kind === "var" || p.node.kind === "num" ? 13 : 5}
                fill={`color-mix(in srgb, ${k.color} 12%, var(--background))`}
                stroke={k.color}
                strokeWidth={p.node.kind === "rel" ? 1.6 : 1.1}
              />
              <text
                x={p.w / 2}
                y={NODE_H / 2}
                dominantBaseline="central"
                textAnchor="middle"
                fill="var(--foreground)"
                fontFamily="var(--font-mono)"
                fontSize={12.5}
                fontWeight={p.node.kind === "rel" ? 600 : 400}
              >
                {p.node.label}
              </text>
            </g>
          );
        })}
      </svg>
    </div>
  );
}
