// Draws a laid-out tree (src/proofTree.ts, layout) as SVG: curved edges,
// rounded nodes coloured by kind, an optional overlay (dependency arrows)
// and clickable nodes. Shared by the per-claim and the whole-proof views.

import type { ReactNode } from "react";

import { NODE_H, type AstKind, type AstNode, type Placed } from "@/proofTree";

// Node colours by kind, from the theme's tier palette (light and dark).
export const KIND: Record<AstKind, { color: string; label: string }> = {
  rel: { color: "var(--foreground)", label: "relation" },
  logic: { color: "var(--foreground)", label: "or" },
  op: { color: "var(--tier-proposition)", label: "operator" },
  fn: { color: "var(--tier-theorem)", label: "function" },
  var: { color: "var(--tier-corollary)", label: "variable" },
  num: { color: "var(--tier-axiom)", label: "number" },
  proof: { color: "var(--foreground)", label: "proof" },
  block: { color: "var(--muted-foreground)", label: "block" },
  claim: { color: "var(--muted-foreground)", label: "claim" },
};

export const PAD = 10;

export function flatten(root: Placed): Placed[] {
  const out: Placed[] = [];
  (function walk(p: Placed) {
    out.push(p);
    p.kids.forEach(walk);
  })(root);
  return out;
}

export function Legend({ tree, extra }: { tree: AstNode; extra?: ReactNode }) {
  const used = new Set<AstKind>();
  (function walk(n: AstNode) {
    used.add(n.kind);
    n.kids.forEach(walk);
  })(tree);
  const shown: AstKind[] = ["rel", "op", "fn", "var", "num"];
  return (
    <ul className="text-muted-foreground flex flex-wrap gap-x-4 gap-y-1 text-xs">
      {shown
        .filter((k) => used.has(k))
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
      {extra}
    </ul>
  );
}

export function TreeSvg({
  root,
  width,
  height,
  scale = 1,
  label,
  colorOf,
  titleOf,
  onNodeClick,
  overlay,
  defs,
  right = false,
}: {
  root: Placed;
  width: number;
  height: number;
  scale?: number;
  label: string;
  colorOf?: (n: AstNode) => string | undefined;
  titleOf?: (n: AstNode) => string;
  onNodeClick?: (n: AstNode) => void;
  overlay?: ReactNode;
  defs?: ReactNode;
  right?: boolean; // laid out by layoutRight: edges run left to right
}) {
  const nodes = flatten(root);
  const w = width + 2 * PAD;
  const h = height + 2 * PAD;
  return (
    <svg
      role="img"
      aria-label={label}
      width={w * scale}
      height={h * scale}
      viewBox={`${-PAD} ${-PAD} ${w} ${h}`}
      className="mx-auto block"
    >
      {defs && <defs>{defs}</defs>}
      <g fill="none" stroke="var(--border)" strokeWidth={1.5}>
        {nodes.flatMap((p) =>
          p.kids.map((k, i) => {
            let d: string;
            if (right) {
              const x1 = p.x + p.w / 2;
              const x2 = k.x - k.w / 2;
              const y1 = p.y + NODE_H / 2;
              const y2 = k.y + NODE_H / 2;
              const mid = (x1 + x2) / 2;
              // The proof and its blocks branch like an outline: one trunk,
              // a short tick into each child.
              const outline =
                p.node.kind === "proof" || p.node.kind === "block";
              d = outline
                ? `M${x1},${y1} H${x2 - 12} V${y2} H${x2}`
                : `M${x1},${y1} C${mid},${y1} ${mid},${y2} ${x2},${y2}`;
            } else {
              const y1 = p.y + NODE_H;
              const y2 = k.y;
              const mid = (y1 + y2) / 2;
              d = `M${p.x},${y1} C${p.x},${mid} ${k.x},${mid} ${k.x},${y2}`;
            }
            return <path key={`${p.x},${p.y}-${i}`} d={d} />;
          }),
        )}
      </g>
      {nodes.map((p, i) => {
        const n = p.node;
        const color = colorOf?.(n) ?? KIND[n.kind].color;
        const structural =
          n.kind === "proof" || n.kind === "block" || n.kind === "claim";
        const round = n.kind === "var" || n.kind === "num";
        const click = onNodeClick && n.kind === "claim";
        return (
          <g
            key={i}
            transform={`translate(${p.x - p.w / 2},${p.y})`}
            onClick={click ? () => onNodeClick(n) : undefined}
            className={click ? "cursor-pointer" : undefined}
          >
            <title>{titleOf?.(n) ?? `${KIND[n.kind].label}: ${n.raw}`}</title>
            <rect
              width={p.w}
              height={NODE_H}
              rx={round ? 13 : 5}
              fill={
                n.kind === "proof"
                  ? "var(--foreground)"
                  : `color-mix(in srgb, ${color} ${structural ? 8 : 12}%, var(--background))`
              }
              stroke={color}
              strokeWidth={n.kind === "rel" || n.kind === "claim" ? 1.6 : 1.1}
              strokeDasharray={n.kind === "block" ? "4 3" : undefined}
            />
            {n.kind === "claim" && (
              <rect x={0} y={0} width={4} height={NODE_H} rx={2} fill={color} />
            )}
            <text
              x={p.w / 2}
              y={NODE_H / 2}
              dominantBaseline="central"
              textAnchor="middle"
              fill={
                n.kind === "proof" ? "var(--background)" : "var(--foreground)"
              }
              fontFamily={structural ? "var(--font-sans)" : "var(--font-mono)"}
              fontSize={structural ? 12 : 12.5}
              fontWeight={n.kind === "rel" || n.kind === "proof" ? 600 : 400}
            >
              {n.kind === "claim" ? <ClaimLabel label={n.label} /> : n.label}
            </text>
          </g>
        );
      })}
      {overlay}
    </svg>
  );
}

// "12  a ≥ 0": the line number muted, the math in the body colour.
function ClaimLabel({ label }: { label: string }) {
  const cut = label.indexOf("  ");
  if (cut < 0) {
    return <tspan fontFamily="var(--font-mono)">{label}</tspan>;
  }
  return (
    <>
      <tspan fontFamily="var(--font-mono)" fill="var(--muted-foreground)">
        {label.slice(0, cut)}
      </tspan>
      <tspan fontFamily="var(--font-mono)">{label.slice(cut)}</tspan>
    </>
  );
}
