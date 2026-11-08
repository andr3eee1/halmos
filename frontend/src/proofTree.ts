// The parse tree of a typed proof, as the engine stores it in the report
// for staff (engine-cpp/src/proof_parse.cpp, proof_graph_json): branches,
// groups of cases, claims, and every expression as an S-expression such as
// "(+ (^ a 2) (* 2 b))". This module turns those into trees to draw.

import type { ProofGraph, ProofGraphStatement } from "@/api";

export type AstKind = "rel" | "op" | "fn" | "var" | "num" | "logic";

export interface AstNode {
  label: string; // as displayed
  raw: string; // as the engine wrote it
  kind: AstKind;
  kids: AstNode[];
}

const OPS: Record<string, string> = {
  "+": "+",
  "-": "−",
  "*": "×",
  "/": "÷",
  neg: "−",
  "^": "^",
};

const RELS: Record<string, string> = {
  "=": "=",
  "!=": "≠",
  "<": "<",
  "<=": "≤",
  ">": ">",
  ">=": "≥",
  "|": "∣",
  "≡": "≡",
};

const FNS: Record<string, string> = { sqrt: "√", abs: "|·|" };

function leaf(raw: string): AstNode {
  const num = /^[0-9]+(\.[0-9]+)?$/.test(raw);
  return { label: raw, raw, kind: num ? "num" : "var", kids: [] };
}

function inner(head: string, kids: AstNode[]): AstNode {
  if (head in OPS) {
    return { label: OPS[head], raw: head, kind: "op", kids };
  }
  const big = /^(sum|prod) (.+)$/.exec(head);
  if (big) {
    return {
      label: `${big[1] === "sum" ? "Σ" : "Π"} ${big[2]}`,
      raw: head,
      kind: "fn",
      kids,
    };
  }
  return { label: FNS[head] ?? head, raw: head, kind: "fn", kids };
}

// "(+ a (* 2 b))" as a tree; null when it does not parse.
export function parseSexpr(s: string): AstNode | null {
  const toks = s.match(/\(|\)|[^\s()]+/g) ?? [];
  let i = 0;
  function node(): AstNode | null {
    const t = toks[i++];
    if (t === undefined || t === ")") {
      return null;
    }
    if (t !== "(") {
      return leaf(t);
    }
    let head = toks[i++];
    if (head === undefined || head === "(" || head === ")") {
      return null;
    }
    // A sum or product names its index: (sum i 1 n body).
    if ((head === "sum" || head === "prod") && toks[i] && toks[i] !== "(") {
      head = `${head} ${toks[i++]}`;
    }
    const kids: AstNode[] = [];
    while (i < toks.length && toks[i] !== ")") {
      const k = node();
      if (!k) {
        return null;
      }
      kids.push(k);
    }
    if (toks[i++] !== ")") {
      return null;
    }
    return inner(head, kids);
  }
  const root = node();
  return root && i === toks.length ? root : null;
}

const SETS: Record<string, string> = {
  NN: "ℕ",
  ZZ: "ℤ",
  QQ: "ℚ",
  RR: "ℝ",
  CC: "ℂ",
};

// "in ZZ" as "∈ ℤ", "notin QQ" as "∉ ℚ".
export function membership(neg: boolean, set: string): string {
  const name = set.replace(/^(NN|ZZ|QQ|RR|CC)/, (m) => SETS[m] ?? m);
  return `${neg ? "∉" : "∈"} ${name}`;
}

function rel(op: string, kids: AstNode[]): AstNode {
  return { label: RELS[op] ?? op, raw: op, kind: "rel", kids };
}

function parsed(s: string): AstNode {
  return parseSexpr(s) ?? { label: s, raw: s, kind: "var", kids: [] };
}

// A claim's statement as one tree: a relation at the root (a chain of
// several relations under "chain", alternatives under "or").
export function statementTree(st: ProofGraphStatement): AstNode {
  switch (st.kind) {
    case "expr":
      return parsed(st.expr);
    case "mem":
      return rel(membership(st.negated, st.set), [parsed(st.expr)]);
    case "decl":
      return rel(
        st.set ? membership(false, st.set) : "let",
        st.vars.map((v) => leaf(v)),
      );
    case "chain": {
      const chains = st.any.map((c) => {
        const terms = c.terms.map(parsed);
        let t: AstNode;
        if (c.links.length === 1 && terms.length === 2) {
          t = rel(c.links[0][2], terms);
        } else {
          const ops = c.links.map((l) => RELS[l[2]] ?? l[2]).join(" ");
          t = { label: `chain ${ops}`, raw: "chain", kind: "rel", kids: terms };
        }
        if (c.modulus) {
          t.kids = [...t.kids, inner("mod", [parsed(c.modulus)])];
        }
        if (c.member) {
          const neg = c.member.startsWith("notin ");
          t = rel(membership(neg, c.member.replace(/^(not)?in /, "")), [t]);
        }
        return t;
      });
      return chains.length === 1
        ? chains[0]
        : { label: "or", raw: "or", kind: "logic", kids: chains };
    }
  }
}

export function treeSize(t: AstNode): { nodes: number; depth: number } {
  let nodes = 1;
  let depth = 0;
  for (const k of t.kids) {
    const s = treeSize(k);
    nodes += s.nodes;
    depth = Math.max(depth, s.depth);
  }
  return { nodes, depth: depth + 1 };
}

// ------------------------------------------------------------- layout

export interface Placed {
  node: AstNode;
  x: number; // center
  y: number; // top
  w: number;
  kids: Placed[];
}

export const NODE_H = 26;
export const LEVEL_H = 58;
const GAP = 12;

export function labelWidth(label: string): number {
  return Math.max(28, [...label].length * 7.4 + 18);
}

// A tidy layout: leaves left to right, each parent centered over its
// children, each subtree as wide as its widest level needs.
export function layout(t: AstNode): {
  root: Placed;
  width: number;
  height: number;
} {
  const widths = new Map<AstNode, number>();
  function measure(n: AstNode): number {
    const kids = n.kids.map(measure);
    const sum = kids.reduce((a, b) => a + b, 0) + GAP * (kids.length - 1);
    const w = Math.max(labelWidth(n.label), kids.length ? sum : 0);
    widths.set(n, w);
    return w;
  }
  function place(n: AstNode, left: number, depth: number): Placed {
    const w = widths.get(n)!;
    const kidsW =
      n.kids.reduce((a, k) => a + widths.get(k)!, 0) +
      GAP * Math.max(0, n.kids.length - 1);
    let at = left + (w - kidsW) / 2;
    const kids = n.kids.map((k) => {
      const p = place(k, at, depth + 1);
      at += widths.get(k)! + GAP;
      return p;
    });
    const x = kids.length
      ? (kids[0].x + kids[kids.length - 1].x) / 2
      : left + w / 2;
    return { node: n, x, y: depth * LEVEL_H, w: labelWidth(n.label), kids };
  }
  const width = measure(t);
  const root = place(t, 0, 0);
  return {
    root,
    width,
    height: (treeSize(t).depth - 1) * LEVEL_H + NODE_H,
  };
}

// ---------------------------------------------------------- the outline

export const BRANCH_KIND = ["Case", "Contradiction", "Base case", "Step"];
export const GROUP_KIND = ["Cases", "Contradiction", "Induction"];

export type OutlineItem =
  | { type: "claim"; index: number; line: number }
  | { type: "group"; id: number; line: number };

// What a branch holds, in the order of the proof: its own claims and the
// groups of cases opened inside it.
export function branchItems(g: ProofGraph, branch: number): OutlineItem[] {
  const items: OutlineItem[] = [];
  g.claims.forEach((c, index) => {
    if (c.branch === branch) {
      items.push({ type: "claim", index, line: c.line });
    }
  });
  for (const gr of g.groups) {
    if (gr.parent === branch && gr.branches.length) {
      const first = g.branches[gr.branches[0]];
      items.push({ type: "group", id: gr.id, line: first?.line ?? 0 });
    }
  }
  return items.sort(
    (a, b) =>
      a.line - b.line || (a.type === b.type ? 0 : a.type === "group" ? 1 : -1),
  );
}
