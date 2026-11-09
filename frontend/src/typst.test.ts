import { beforeAll, describe, expect, it } from "vitest";

import {
  katexLoaded,
  renderInline,
  renderTypst,
  typstMathToLatex,
} from "./typst";

// KaTeX loads in its own chunk.
beforeAll(() => katexLoaded);

describe("typstMathToLatex", () => {
  const cases: [string, string][] = [
    ["a^b mod p", "a^{b} \\bmod p"],
    ["a^(b+c)", "a^{b + c}"],
    ["x_(i j)", "x_{i j}"],
    ["x_i^2", "x_{i}^{2}"],
    ["(n+1)/2", "\\frac{n + 1}{2}"],
    ["a b/c", "a \\frac{b}{c}"],
    ["1/n^2", "\\frac{1}{n^{2}}"],
    ["sum_(k=1)^n k", "\\sum_{k = 1}^{n} k"],
    ["sqrt(x+1)", "\\sqrt{x + 1}"],
    ["root(3, x)", "\\sqrt[3]{x}"],
    ["binom(n, k)", "\\binom{n}{k}"],
    ["floor(x/2)", "\\left\\lfloor \\frac{x}{2} \\right\\rfloor"],
    ["abs(z)", "\\left| z \\right|"],
    ["gcd(a, b) = 1", "\\gcd \\left( a , b \\right) = 1"],
    ["alpha <= beta", "\\alpha \\le \\beta"],
    ["n in NN", "n \\in \\mathbb{N}"],
    ["f: A -> B", "f : A \\to B"],
    ['x "if" x > 0', "x \\text{if} x > 0"],
    ["1, 2, ..., n", "1 , 2 , \\dots , n"],
    ["plus.minus 1", "\\pm 1"],
    ["foo", "\\mathrm{foo}"],
    ["angle ABC = 90", "\\angle ABC = 90"],
    ["AB perp CD", "AB \\perp CD"],
    ["triangle ABM ~ triangle ACM", "\\triangle ABM \\sim \\triangle ACM"],
  ];
  it.each(cases)("%s", (src, want) => {
    expect(typstMathToLatex(src)).toBe(want);
  });

  it("escapes LaTeX specials inside text", () => {
    expect(typstMathToLatex('"50% & #1"')).toBe("\\text{50\\% \\& \\#1}");
  });

  it("tolerates dangling operators", () => {
    expect(() => typstMathToLatex("a^")).not.toThrow();
    expect(() => typstMathToLatex("/b")).not.toThrow();
    expect(() => typstMathToLatex("(a")).not.toThrow();
  });
});

describe("renderInline", () => {
  it("formats strong, emphasis and raw text", () => {
    expect(renderInline("*bold* and _it_ and `x<y`")).toBe(
      "<strong>bold</strong> and <em>it</em> and <code>x&lt;y</code>",
    );
  });

  it("escapes HTML outside math", () => {
    expect(renderInline("<script>alert(1)</script>")).toBe(
      "&lt;script&gt;alert(1)&lt;/script&gt;",
    );
  });

  it("supports escapes and literal dollars", () => {
    expect(renderInline("costs \\$5 \\*not bold\\*")).toBe(
      "costs $5 *not bold*",
    );
  });

  it("typesets inline and display math", () => {
    expect(renderInline("$x^2$")).toContain('class="katex"');
    expect(renderInline("$x^2$")).not.toContain("katex-display");
    expect(renderInline("$ x^2 $")).toContain("katex-display");
  });

  it("never lets math inject markup", () => {
    const html = renderInline('$"<img src=x onerror=alert(1)>"$');
    expect(html).not.toContain("<img");
  });
});

describe("renderTypst", () => {
  it("builds headings, paragraphs and lists", () => {
    const html = renderTypst(
      "= Task\nFind the sum.\nOver two lines.\n\n- first\n- second\n\n+ one\n+ two",
    );
    expect(html).toBe(
      [
        "<h3>Task</h3>",
        '<div class="p">Find the sum. Over two lines.</div>',
        "<ul><li>first</li><li>second</li></ul>",
        "<ol><li>one</li><li>two</li></ol>",
      ].join("\n"),
    );
  });

  it("continues indented list items and supports line breaks", () => {
    expect(renderTypst("- a long\n  item")).toBe(
      "<ul><li>a long item</li></ul>",
    );
    expect(renderTypst("one\\\ntwo")).toBe('<div class="p">one<br>two</div>');
  });
});
