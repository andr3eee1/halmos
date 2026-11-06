import { describe, expect, it } from "vitest";

import { previewExpression } from "./mathexpr";

describe("previewExpression", () => {
  const cases: [string, string][] = [
    ["n(n+1)/2", "\\frac{n\\left(n + 1\\right)}{2}"],
    ["(n^2+n)/2 + 7n", "\\frac{n^{2} + n}{2} + 7n"],
    ["2^(n+1) - 1", "2^{n + 1} - 1"],
    ["-x^2", "-x^{2}"],
    ["a - (b + c)", "a - \\left(b + c\\right)"],
    ["a*b", "a \\cdot b"],
    ["ab", "a\\,b"],
    ["x2 + a_1 + a_bc", "x_{2} + a_{1} + a_{bc}"],
    ["(a+b)^2", "\\left(a + b\\right)^{2}"],
    ["2**10", "2^{10}"],
    ["0.5n^2", "0.5n^{2}"],
    ["a/b*c", "\\frac{a}{b} \\cdot c"],
    // Typst spellings, matching halmosd.
    ["frac(n(n+1), 2)", "\\frac{n\\left(n + 1\\right)}{2}"],
    ["a dot b", "a \\cdot b"],
    ["a times b", "a \\cdot b"],
    ["dots", "d\\,o\\,t\\,s"],
  ];
  it.each(cases)("%s", (src, want) => {
    expect(previewExpression(src).latex).toBe(want);
  });

  it("lists the variables used", () => {
    expect(previewExpression("n(n+1)/2 + m").variables).toEqual(["m", "n"]);
  });

  it("checks frac's arguments like halmosd", () => {
    expect(previewExpression("frac(1)")).toMatchObject({
      error: "frac takes two arguments: frac(a, b)",
      pos: 6,
    });
    expect(previewExpression("1, 2")).toMatchObject({
      error: "unexpected ','",
      pos: 1,
    });
  });

  it("reports errors with the same positions as halmosd", () => {
    expect(previewExpression("2+")).toMatchObject({
      error: "unexpected end of expression",
      pos: 2,
    });
    expect(previewExpression("(n")).toMatchObject({
      error: "expected ')'",
      pos: 2,
    });
    expect(previewExpression("n)")).toMatchObject({
      error: "unmatched ')'",
      pos: 1,
    });
    expect(previewExpression("2 $ 3")).toMatchObject({ pos: 2 });
    expect(previewExpression("1.")).toMatchObject({ pos: 1 });
    expect(previewExpression("")).toMatchObject({ error: "empty expression" });
  });
});
