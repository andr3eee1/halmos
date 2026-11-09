// Typst-lite: renders the subset of Typst markup used in problem statements
// to HTML, typesetting math with KaTeX.
//
// Markup:  paragraphs (blank-line separated), "= Heading" (1-3 levels),
//          "- item" / "+ item" lists, *strong*, _emphasis_, `raw`,
//          \-escapes, a trailing "\" for a line break.
// Math:    $inline$ and "$ display $" (spaces just inside the dollars),
//          translated from Typst math syntax to LaTeX: a^(b+c), x_(i j),
//          (n+1)/2 as a fraction, sum_(k=1)^n, sqrt(x), binom(n, k),
//          floor(x), abs(x), greek letters, NN ZZ QQ RR CC, mod, <=, ->, ...
//
// All text is HTML-escaped; KaTeX runs with trust disabled, so statements
// cannot inject markup or scripts.

import { useSyncExternalStore } from "react";

// KaTeX is a third of the JavaScript, so it loads in its own chunk, in
// parallel with the first render. Until it arrives math shows as source
// text; components that typeset call useKatexReady() to redraw once it is
// in.
type Katex = Pick<typeof import("katex"), "renderToString">;
let katex: Katex | null = null;
const waiting = new Set<() => void>();

export const katexLoaded: Promise<void> = import("katex").then((m) => {
  katex = (m as { default?: Katex }).default ?? m;
  waiting.forEach((f) => f());
});

function subscribeKatex(f: () => void) {
  waiting.add(f);
  return () => {
    waiting.delete(f);
  };
}

export function useKatexReady(): boolean {
  return useSyncExternalStore(
    subscribeKatex,
    () => katex !== null,
    () => false,
  );
}

export function escapeHtml(s: string): string {
  return s
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

// ------------------------------------------------------------------ math

const SYMBOLS: Record<string, string> = {
  alpha: "\\alpha",
  beta: "\\beta",
  gamma: "\\gamma",
  delta: "\\delta",
  epsilon: "\\epsilon",
  zeta: "\\zeta",
  eta: "\\eta",
  theta: "\\theta",
  iota: "\\iota",
  kappa: "\\kappa",
  lambda: "\\lambda",
  mu: "\\mu",
  nu: "\\nu",
  xi: "\\xi",
  pi: "\\pi",
  rho: "\\rho",
  sigma: "\\sigma",
  tau: "\\tau",
  upsilon: "\\upsilon",
  phi: "\\varphi",
  chi: "\\chi",
  psi: "\\psi",
  omega: "\\omega",
  Gamma: "\\Gamma",
  Delta: "\\Delta",
  Theta: "\\Theta",
  Lambda: "\\Lambda",
  Xi: "\\Xi",
  Pi: "\\Pi",
  Sigma: "\\Sigma",
  Phi: "\\Phi",
  Psi: "\\Psi",
  Omega: "\\Omega",
  sum: "\\sum",
  product: "\\prod",
  prod: "\\prod",
  integral: "\\int",
  lim: "\\lim",
  infinity: "\\infty",
  oo: "\\infty",
  dots: "\\dots",
  "dots.c": "\\cdots",
  mod: "\\bmod",
  dot: "\\cdot",
  times: "\\times",
  div: "\\div",
  "plus.minus": "\\pm",
  "minus.plus": "\\mp",
  in: "\\in",
  "in.not": "\\notin",
  subset: "\\subset",
  "subset.eq": "\\subseteq",
  union: "\\cup",
  sect: "\\cap",
  forall: "\\forall",
  exists: "\\exists",
  and: "\\land",
  or: "\\lor",
  not: "\\neg",
  approx: "\\approx",
  equiv: "\\equiv",
  nequiv: "\\not\\equiv",
  prop: "\\propto",
  emptyset: "\\emptyset",
  quad: "\\quad",
  NN: "\\mathbb{N}",
  ZZ: "\\mathbb{Z}",
  QQ: "\\mathbb{Q}",
  RR: "\\mathbb{R}",
  CC: "\\mathbb{C}",
  PP: "\\mathbb{P}",
  sin: "\\sin",
  cos: "\\cos",
  tan: "\\tan",
  cot: "\\cot",
  sec: "\\sec",
  csc: "\\csc",
  tg: "\\operatorname{tg}",
  ctg: "\\operatorname{ctg}",
  log: "\\log",
  conj: "\\operatorname{conj}",
  ln: "\\ln",
  lg: "\\lg",
  exp: "\\exp",
  gcd: "\\gcd",
  lcm: "\\operatorname{lcm}",
  max: "\\max",
  min: "\\min",
  det: "\\det",
  deg: "\\deg",
  // Geometry: angle ABC, triangle ABC, AB perp CD, AB parallel CD.
  angle: "\\angle",
  triangle: "\\triangle",
  perp: "\\perp",
  parallel: "\\parallel",
  sim: "\\sim",
  cong: "\\cong",
};

const OPERATORS: Record<string, string> = {
  "<=>": "\\Leftrightarrow",
  "<=": "\\le",
  ">=": "\\ge",
  "!=": "\\ne",
  "->": "\\to",
  "=>": "\\Rightarrow",
  "...": "\\dots",
  "*": "\\ast",
  "#": "\\#",
  "%": "\\%",
  "&": "",
  "~": "\\sim",
};

type Token =
  | { t: "ident"; v: string; glued: boolean }
  | { t: "num"; v: string }
  | { t: "str"; v: string }
  | { t: "sym"; v: string };

function tokenize(src: string): Token[] {
  const out: Token[] = [];
  let i = 0;
  while (i < src.length) {
    const c = src[i];
    if (/\s/.test(c)) {
      i++;
      continue;
    }
    if (/[0-9]/.test(c)) {
      const m = /^[0-9]+(\.[0-9]+)?/.exec(src.slice(i))!;
      out.push({ t: "num", v: m[0] });
      i += m[0].length;
      continue;
    }
    if (/[A-Za-z]/.test(c)) {
      const m = /^[A-Za-z]+(\.[A-Za-z]+)*/.exec(src.slice(i))!;
      const end = i + m[0].length;
      out.push({ t: "ident", v: m[0], glued: src[end] === "(" });
      i = end;
      continue;
    }
    if (c === '"') {
      const end = src.indexOf('"', i + 1);
      const stop = end < 0 ? src.length : end;
      out.push({ t: "str", v: src.slice(i + 1, stop) });
      i = stop + 1;
      continue;
    }
    const op = ["<=>", "...", "<=", ">=", "!=", "->", "=>"].find((o) =>
      src.startsWith(o, i),
    );
    if (op) {
      out.push({ t: "sym", v: op });
      i += op.length;
      continue;
    }
    out.push({ t: "sym", v: c });
    i++;
  }
  return out;
}

interface Piece {
  tex: string;
  bare?: string; // without the outer delimiters, for scripts and fractions
  op?: "^" | "_" | "/";
}

const CLOSE: Record<string, string> = { "(": ")", "[": "]", "{": "}" };
const LEFT: Record<string, string> = {
  "(": "\\left(",
  "[": "\\left[",
  "{": "\\left\\{",
};
const RIGHT: Record<string, string> = {
  "(": "\\right)",
  "[": "\\right]",
  "{": "\\right\\}",
};

function escapeTexText(s: string): string {
  return s.replace(/[\\{}$&#^_%~]/g, (ch) =>
    ch === "\\" ? "\\textbackslash{}" : `\\${ch}`,
  );
}

class MathParser {
  private i = 0;

  constructor(private toks: Token[]) {}

  parse(): string {
    return this.seq(null);
  }

  // Parses until `close` (or the end) and returns joined LaTeX.
  private seq(close: string | null): string {
    const pieces: Piece[] = [];
    while (this.i < this.toks.length) {
      const tok = this.toks[this.i];
      if (tok.t === "sym" && tok.v === close) {
        this.i++;
        break;
      }
      if (tok.t === "sym" && close === ")" && tok.v === ",") {
        pieces.push({ tex: "," });
        this.i++;
        continue;
      }
      pieces.push(this.piece());
    }
    return reduce(pieces);
  }

  private args(): string[] {
    // Called after an opening "(" of a function call; splits on top-level commas.
    const args: string[] = [];
    let pieces: Piece[] = [];
    while (this.i < this.toks.length) {
      const tok = this.toks[this.i];
      if (tok.t === "sym" && tok.v === ")") {
        this.i++;
        break;
      }
      if (tok.t === "sym" && tok.v === ",") {
        args.push(reduce(pieces));
        pieces = [];
        this.i++;
        continue;
      }
      pieces.push(this.piece());
    }
    args.push(reduce(pieces));
    return args;
  }

  private piece(): Piece {
    const tok = this.toks[this.i++];
    switch (tok.t) {
      case "num":
        return { tex: tok.v };
      case "str":
        return { tex: `\\text{${escapeTexText(tok.v)}}` };
      case "ident":
        return this.ident(tok.v, tok.glued);
      case "sym":
        break;
    }
    const v = tok.v;
    if (v === "^" || v === "_" || v === "/") {
      return { tex: "", op: v };
    }
    if (CLOSE[v]) {
      const inner = this.seq(CLOSE[v]);
      return { tex: `${LEFT[v]} ${inner} ${RIGHT[v]}`, bare: inner };
    }
    if (v === "\\" && this.i < this.toks.length) {
      const next = this.toks[this.i++];
      const lit = next.t === "str" ? `"${next.v}"` : next.v;
      return { tex: escapeTexText(lit) };
    }
    if (v in OPERATORS) {
      return { tex: OPERATORS[v] };
    }
    if (v === ")" || v === "]" || v === "}") {
      return { tex: `\\${v === "}" ? "}" : v}` };
    }
    return { tex: v };
  }

  private ident(name: string, glued: boolean): Piece {
    if (glued) {
      const fn = FUNCTIONS[name];
      if (fn) {
        this.i++; // "("
        return { tex: fn(this.args()) };
      }
    }
    if (name in SYMBOLS) {
      return { tex: SYMBOLS[name] };
    }
    // A single letter, or points in geometry: AB, ABC.
    if (name.length === 1 || /^[A-Z]{2,4}$/.test(name)) {
      return { tex: name };
    }
    return { tex: `\\mathrm{${name}}` };
  }
}

const FUNCTIONS: Record<string, (a: string[]) => string> = {
  sqrt: (a) => `\\sqrt{${a[0] ?? ""}}`,
  root: (a) => `\\sqrt[${a[0] ?? ""}]{${a[1] ?? ""}}`,
  frac: (a) => `\\frac{${a[0] ?? ""}}{${a[1] ?? ""}}`,
  binom: (a) => `\\binom{${a[0] ?? ""}}{${a[1] ?? ""}}`,
  abs: (a) => `\\left| ${a.join(", ")} \\right|`,
  norm: (a) => `\\left\\| ${a.join(", ")} \\right\\|`,
  floor: (a) => `\\left\\lfloor ${a.join(", ")} \\right\\rfloor`,
  ceil: (a) => `\\left\\lceil ${a.join(", ")} \\right\\rceil`,
  bold: (a) => `\\mathbf{${a.join(", ")}}`,
  bb: (a) => `\\mathbb{${a.join(", ")}}`,
  cal: (a) => `\\mathcal{${a.join(", ")}}`,
  upright: (a) => `\\mathrm{${a.join(", ")}}`,
  op: (a) => `\\operatorname{${a.join(", ").replace(/\\text\{(.*)\}/, "$1")}}`,
};

// Applies scripts (^, _) first, then fractions, then joins.
function reduce(pieces: Piece[]): string {
  const scripted: Piece[] = [];
  for (let k = 0; k < pieces.length; k++) {
    const p = pieces[k];
    if (p.op === "^" || p.op === "_") {
      const base = scripted.pop() ?? { tex: "{}" };
      const arg = pieces[++k];
      const argTex = arg && !arg.op ? (arg.bare ?? arg.tex) : "";
      scripted.push({ tex: `${base.tex}${p.op}{${argTex}}` });
    } else {
      scripted.push(p);
    }
  }
  const out: Piece[] = [];
  for (let k = 0; k < scripted.length; k++) {
    const p = scripted[k];
    if (p.op === "/") {
      const num = out.pop();
      const den = scripted[++k];
      const n = num ? (num.bare ?? num.tex) : "";
      const d = den && !den.op ? (den.bare ?? den.tex) : "";
      out.push({ tex: `\\frac{${n}}{${d}}` });
    } else {
      out.push(p);
    }
  }
  return out
    .map((p) => p.tex)
    .filter((t) => t !== "")
    .join(" ");
}

export function typstMathToLatex(math: string): string {
  return new MathParser(tokenize(math)).parse();
}

export function renderMath(latex: string, display: boolean): string {
  if (!katex) {
    return `<span class="katex-pending">${escapeHtml(latex)}</span>`;
  }
  return katex.renderToString(latex, {
    displayMode: display,
    throwOnError: false,
    trust: false,
    strict: "ignore",
  });
}

// ---------------------------------------------------------------- markup

function findClosing(s: string, from: number, ch: string): number {
  for (let k = from; k < s.length; k++) {
    if (s[k] === "\\") {
      k++;
      continue;
    }
    if (s[k] === ch) {
      return k;
    }
  }
  return -1;
}

export function renderInline(s: string): string {
  let out = "";
  let i = 0;
  while (i < s.length) {
    const c = s[i];
    if (c === "\\") {
      const next = s[i + 1];
      if (next === "\n" || next === undefined) {
        out += "<br>";
      } else {
        out += escapeHtml(next);
      }
      i += 2;
      continue;
    }
    if (c === "$") {
      const end = findClosing(s, i + 1, "$");
      if (end > i) {
        const body = s.slice(i + 1, end);
        const display =
          body.trim() !== "" && /^\s/.test(body) && /\s$/.test(body);
        out += renderMath(typstMathToLatex(body.trim()), display);
        i = end + 1;
        continue;
      }
    }
    if (c === "*" || c === "_") {
      const end = findClosing(s, i + 1, c);
      if (end > i + 1) {
        const tag = c === "*" ? "strong" : "em";
        out += `<${tag}>${renderInline(s.slice(i + 1, end))}</${tag}>`;
        i = end + 1;
        continue;
      }
    }
    if (c === "`") {
      const end = s.indexOf("`", i + 1);
      if (end > i) {
        out += `<code>${escapeHtml(s.slice(i + 1, end))}</code>`;
        i = end + 1;
        continue;
      }
    }
    out += c === "\n" ? " " : escapeHtml(c);
    i++;
  }
  return out;
}

export function renderTypst(src: string): string {
  const lines = src.replace(/\r\n?/g, "\n").split("\n");
  const html: string[] = [];
  let para: string[] = [];
  let list: { tag: "ul" | "ol"; items: string[] } | null = null;

  const flushPara = () => {
    if (para.length) {
      html.push(`<div class="p">${renderInline(para.join("\n"))}</div>`);
      para = [];
    }
  };
  const flushList = () => {
    if (list) {
      const items = list.items.map((it) => `<li>${renderInline(it)}</li>`);
      html.push(`<${list.tag}>${items.join("")}</${list.tag}>`);
      list = null;
    }
  };

  for (const raw of lines) {
    const line = raw.trimEnd();
    const heading = /^(={1,3})\s+(.*)$/.exec(line);
    const item = /^\s*([-+])\s+(.*)$/.exec(line);
    if (line.trim() === "") {
      flushPara();
      flushList();
    } else if (heading) {
      flushPara();
      flushList();
      const level = heading[1].length + 2;
      html.push(`<h${level}>${renderInline(heading[2])}</h${level}>`);
    } else if (item) {
      flushPara();
      const tag = item[1] === "-" ? "ul" : "ol";
      if (!list || list.tag !== tag) {
        flushList();
        list = { tag, items: [] };
      }
      list.items.push(item[2]);
    } else if (list && /^\s+\S/.test(raw)) {
      // An indented line continues the previous list item.
      list.items[list.items.length - 1] += ` ${line.trim()}`;
    } else {
      flushList();
      para.push(line);
    }
  }
  flushPara();
  flushList();
  return html.join("\n");
}
