// Live preview of a contestant's closed-form answer. Parses the same grammar
// as halmosd (engine-cpp/src/expr.h) and prints LaTeX for KaTeX. The judge
// stays authoritative; this only shows what was typed, as mathematics.

type Node =
  | { k: "num"; v: string }
  | { k: "var"; v: string }
  | { k: "add"; terms: { sign: "+" | "-"; node: Node }[] }
  | { k: "mul"; factors: { op: "*" | "/" | ""; node: Node }[] }
  | { k: "neg"; node: Node }
  | { k: "pow"; base: Node; exp: Node };

interface Tok {
  t: "num" | "ident" | "op" | "func" | "end";
  v: string;
  pos: number;
}

export class ExprError extends Error {
  constructor(
    readonly pos: number,
    message: string,
  ) {
    super(message);
  }
}

function lex(src: string): Tok[] {
  const toks: Tok[] = [];
  let i = 0;
  while (i < src.length) {
    const c = src[i];
    if (/\s/.test(c)) {
      i++;
      continue;
    }
    const rest = src.slice(i);
    let m: RegExpExecArray | null;
    if ((m = /^[0-9]+(\.[0-9]+)?/.exec(rest))) {
      if (/^[0-9]+\.(?![0-9])/.test(rest)) {
        throw new ExprError(
          i + m[0].length,
          "a decimal point must be followed by digits",
        );
      }
      toks.push({ t: "num", v: m[0], pos: i });
      i += m[0].length;
      continue;
    }
    // Typst spellings, as whole words only (as in halmosd): frac(a, b),
    // a dot b, a times b.
    if (/^frac\s*\(/.test(rest)) {
      toks.push({ t: "func", v: "frac", pos: i });
      i += 4;
      continue;
    }
    if ((m = /^(dot|times)(?![A-Za-z0-9_])/.exec(rest))) {
      toks.push({ t: "op", v: "*", pos: i });
      i += m[0].length;
      continue;
    }
    if ((m = /^[A-Za-z]([0-9]+|_[A-Za-z0-9]+)?/.exec(rest))) {
      toks.push({ t: "ident", v: m[0], pos: i });
      i += m[0].length;
      continue;
    }
    if (rest.startsWith("**")) {
      toks.push({ t: "op", v: "^", pos: i });
      i += 2;
      continue;
    }
    if ("+-*/^(),".includes(c)) {
      toks.push({ t: "op", v: c, pos: i });
      i++;
      continue;
    }
    throw new ExprError(i, `unexpected character '${c}'`);
  }
  toks.push({ t: "end", v: "", pos: src.length });
  return toks;
}

class Parser {
  private i = 0;

  constructor(private toks: Tok[]) {}

  private peek(): Tok {
    return this.toks[this.i];
  }

  private isOp(v: string): boolean {
    const t = this.peek();
    return t.t === "op" && t.v === v;
  }

  parse(): Node {
    if (this.peek().t === "end") {
      throw new ExprError(0, "empty expression");
    }
    const n = this.expr();
    if (this.peek().t !== "end") {
      throw new ExprError(
        this.peek().pos,
        this.isOp(")")
          ? "unmatched ')'"
          : this.isOp(",")
            ? "unexpected ','"
            : "unexpected token",
      );
    }
    return n;
  }

  private expr(): Node {
    const terms: { sign: "+" | "-"; node: Node }[] = [
      { sign: "+", node: this.term() },
    ];
    while (this.isOp("+") || this.isOp("-")) {
      const sign = this.toks[this.i++].v as "+" | "-";
      terms.push({ sign, node: this.term() });
    }
    return terms.length === 1 ? terms[0].node : { k: "add", terms };
  }

  private term(): Node {
    const factors: { op: "*" | "/" | ""; node: Node }[] = [
      { op: "", node: this.unary() },
    ];
    for (;;) {
      const t = this.peek();
      if (this.isOp("*") || this.isOp("/")) {
        this.i++;
        factors.push({ op: t.v as "*" | "/", node: this.unary() });
      } else if (
        t.t === "num" ||
        t.t === "ident" ||
        t.t === "func" ||
        this.isOp("(")
      ) {
        factors.push({ op: "", node: this.unary() });
      } else {
        break;
      }
    }
    return factors.length === 1 ? factors[0].node : { k: "mul", factors };
  }

  private unary(): Node {
    if (this.isOp("-")) {
      this.i++;
      return { k: "neg", node: this.unary() };
    }
    if (this.isOp("+")) {
      this.i++;
      return this.unary();
    }
    const base = this.atom();
    if (this.isOp("^")) {
      this.i++;
      return { k: "pow", base, exp: this.unary() };
    }
    return base;
  }

  private atom(): Node {
    const t = this.toks[this.i];
    if (t.t === "num") {
      this.i++;
      return { k: "num", v: t.v };
    }
    if (t.t === "ident") {
      this.i++;
      return { k: "var", v: t.v };
    }
    if (this.isOp("(")) {
      this.i++;
      const inner = this.expr();
      if (!this.isOp(")")) {
        throw new ExprError(this.peek().pos, "expected ')'");
      }
      this.i++;
      return inner;
    }
    if (t.t === "func") {
      // frac(a, b): the lexer guarantees the '('.
      this.i += 2;
      const num = this.expr();
      if (!this.isOp(",")) {
        throw new ExprError(
          this.peek().pos,
          "frac takes two arguments: frac(a, b)",
        );
      }
      this.i++;
      const den = this.expr();
      if (!this.isOp(")")) {
        throw new ExprError(
          this.peek().pos,
          "frac takes two arguments: frac(a, b)",
        );
      }
      this.i++;
      return {
        k: "mul",
        factors: [
          { op: "", node: num },
          { op: "/", node: den },
        ],
      };
    }
    if (t.t === "end") {
      throw new ExprError(t.pos, "unexpected end of expression");
    }
    throw new ExprError(t.pos, "expected a number, variable or '('");
  }
}

function varTex(name: string): string {
  const m = /^([A-Za-z])(?:([0-9]+)|_([A-Za-z0-9]+))?$/.exec(name)!;
  const sub = m[2] ?? m[3];
  return sub ? `${m[1]}_{${sub}}` : m[1];
}

const paren = (s: string) => `\\left(${s}\\right)`;

function tex(n: Node): string {
  switch (n.k) {
    case "num":
      return n.v;
    case "var":
      return varTex(n.v);
    case "neg": {
      const inner = tex(n.node);
      return `-${n.node.k === "add" ? paren(inner) : inner}`;
    }
    case "pow": {
      const atomic = n.base.k === "num" || n.base.k === "var";
      const base = atomic ? tex(n.base) : paren(tex(n.base));
      return `${base}^{${tex(n.exp)}}`;
    }
    case "add":
      return n.terms
        .map((t, idx) => {
          const body = tex(t.node);
          if (idx === 0) {
            return body;
          }
          const wrap = t.sign === "-" && t.node.k === "add";
          return ` ${t.sign} ${wrap ? paren(body) : body}`;
        })
        .join("");
    case "mul": {
      // Fold left so a/b*c is (a/b)*c, as the judge evaluates it.
      let out = "";
      // The running product without outer parentheses, while it is still a
      // single factor: (n^2+n)/2 typesets as a plain numerator.
      let bare: string | null = null;
      let prev: Node | null = null;
      for (const f of n.factors) {
        const body =
          f.node.k === "add" && f.op !== "/" ? paren(tex(f.node)) : tex(f.node);
        if (prev === null) {
          out = body;
          bare = tex(f.node);
        } else if (f.op === "/") {
          out = `\\frac{${bare ?? out}}{${tex(f.node)}}`;
          bare = null;
        } else if (f.op === "*" || f.node.k === "num") {
          out = `${out} \\cdot ${body}`;
          bare = null;
        } else {
          const gap = prev.k === "var" && f.node.k === "var" ? "\\," : "";
          out = `${out}${gap}${body}`;
          bare = null;
        }
        prev = f.node;
      }
      return out;
    }
  }
}

export interface Preview {
  latex?: string;
  error?: string;
  pos?: number;
  variables: string[];
}

export function previewExpression(src: string): Preview {
  try {
    const node = new Parser(lex(src)).parse();
    const vars = new Set<string>();
    const walk = (x: Node) => {
      switch (x.k) {
        case "var":
          vars.add(x.v);
          break;
        case "neg":
          walk(x.node);
          break;
        case "pow":
          walk(x.base);
          walk(x.exp);
          break;
        case "add":
          x.terms.forEach((t) => walk(t.node));
          break;
        case "mul":
          x.factors.forEach((f) => walk(f.node));
          break;
      }
    };
    walk(node);
    return { latex: tex(node), variables: [...vars].sort() };
  } catch (e) {
    if (e instanceof ExprError) {
      return { error: e.message, pos: e.pos, variables: [] };
    }
    throw e;
  }
}
