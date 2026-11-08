// For staff: the proof as the parser read it, two ways. "Whole proof" draws
// everything as one tree (ProofWhole). "Claim by claim" has an outline of
// branches (cases, contradiction, induction) and the claims in each, with
// the status the judge gave them, and the selected claim's expression tree.
// Built from the report's `graph` (src/proofTree.ts).

import { GitBranch, ListTree } from "lucide-react";
import { useMemo, useState } from "react";

import type { ProofGraph, ProofStep } from "@/api";
import { Tex } from "@/components/common";
import { STATUS } from "@/components/ProofReport";
import { ProofWhole, stepFor } from "@/components/ProofWhole";
import { Legend, TreeSvg } from "@/components/TreeSvg";
import { Badge } from "@/components/ui/badge";
import { cn } from "@/lib/utils";
import {
  BRANCH_KIND,
  GROUP_KIND,
  branchItems,
  layout,
  statementTree,
  treeSize,
  type AstNode,
} from "@/proofTree";
import { typstMathToLatex } from "@/typst";

type Claim = ProofGraph["claims"][number];

type View = "whole" | "claims";

export function ProofStructure({
  graph,
  steps,
}: {
  graph: ProofGraph;
  steps?: ProofStep[];
}) {
  const [view, setView] = useState<View>("whole");
  if (!graph.claims.length) {
    return (
      <p className="text-muted-foreground text-sm">
        The parser found no math in this proof.
      </p>
    );
  }
  const views: [View, string][] = [
    ["whole", "Whole proof"],
    ["claims", "Claim by claim"],
  ];
  return (
    <div className="grid min-w-0 gap-4">
      <div
        role="group"
        aria-label="Structure view"
        className="bg-muted inline-flex w-fit rounded-md p-0.5"
      >
        {views.map(([v, label]) => (
          <button
            key={v}
            type="button"
            aria-pressed={view === v}
            onClick={() => setView(v)}
            className={cn(
              "rounded px-3 py-1 text-sm",
              view === v
                ? "bg-background font-medium shadow-sm"
                : "text-muted-foreground hover:text-foreground",
            )}
          >
            {label}
          </button>
        ))}
      </div>
      {view === "whole" ? (
        <ProofWhole graph={graph} steps={steps} />
      ) : (
        <ClaimByClaim graph={graph} steps={steps} />
      )}
    </div>
  );
}

function ClaimByClaim({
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

function AstView({ tree }: { tree: AstNode }) {
  const { root, width, height } = useMemo(() => layout(tree), [tree]);
  return (
    <div className="bg-muted/20 overflow-x-auto rounded-md border">
      <TreeSvg
        root={root}
        width={width}
        height={height}
        label="Expression tree"
      />
    </div>
  );
}
