import { describe, expect, it } from "vitest";

import type { ProofGraph } from "@/api";
import {
  branchItems,
  dependencies,
  layoutRight,
  prettyMath,
  wholeProofTree,
  layout,
  membership,
  parseSexpr,
  statementTree,
  treeSize,
} from "@/proofTree";

describe("parseSexpr", () => {
  it("reads operators, functions and leaves", () => {
    const t = parseSexpr("(+ (^ a 2) (* 2 (sqrt b)))")!;
    expect(t.label).toBe("+");
    expect(t.kind).toBe("op");
    expect(t.kids.map((k) => k.label)).toEqual(["^", "×"]);
    const sqrt = t.kids[1].kids[1];
    expect(sqrt).toMatchObject({ label: "√", kind: "fn", raw: "sqrt" });
    expect(t.kids[0].kids[1]).toMatchObject({ label: "2", kind: "num" });
    expect(t.kids[0].kids[0]).toMatchObject({ label: "a", kind: "var" });
  });

  it("keeps the index of a sum", () => {
    const t = parseSexpr("(sum i 1 n (^ i 2))")!;
    expect(t.label).toBe("Σ i");
    expect(t.kids).toHaveLength(3);
  });

  it("rejects malformed input", () => {
    expect(parseSexpr("(+ a")).toBeNull();
    expect(parseSexpr("a b")).toBeNull();
    expect(parseSexpr(")")).toBeNull();
  });
});

describe("statementTree", () => {
  it("puts a single relation at the root", () => {
    const t = statementTree({
      kind: "chain",
      any: [{ terms: ["(+ a b)", "c"], links: [[0, 1, "<="]], closure: null }],
    });
    expect(t).toMatchObject({ label: "≤", kind: "rel" });
    expect(t.kids).toHaveLength(2);
  });

  it("groups a chain and its modulus", () => {
    const t = statementTree({
      kind: "chain",
      any: [
        {
          terms: ["a", "b", "c"],
          links: [
            [0, 1, "="],
            [1, 2, "<"],
          ],
          closure: [0, 2, "<"],
          modulus: "5",
        },
      ],
    });
    expect(t.label).toBe("chain = <");
    expect(t.kids.map((k) => k.label)).toEqual(["a", "b", "c", "mod"]);
  });

  it("joins alternatives under or", () => {
    const one = { terms: ["x", "2"], links: [[0, 1, "="]], closure: null };
    const t = statementTree({
      kind: "chain",
      any: [one, { ...one, terms: ["x", "3"] }] as never,
    });
    expect(t.label).toBe("or");
    expect(treeSize(t)).toEqual({ nodes: 7, depth: 3 });
  });
});

describe("membership", () => {
  it("writes the number sets as symbols", () => {
    expect(membership(false, "ZZ")).toBe("∈ ℤ");
    expect(membership(true, "QQ")).toBe("∉ ℚ");
    expect(membership(false, "NN*")).toBe("∈ ℕ*");
  });
});

describe("prettyMath", () => {
  it("writes relations and sets as symbols", () => {
    expect(prettyMath("a >= 0 and b != 1")).toBe("a ≥ 0 and b ≠ 1");
    expect(prettyMath("x in ZZ, sqrt(2) notin QQ")).toBe("x ∈ ℤ, √(2) ∉ ℚ");
    expect(prettyMath("x^2 = 4 => x = 2")).toBe("x^2 = 4 ⇒ x = 2");
  });
});

describe("wholeProofTree", () => {
  const g: ProofGraph = {
    branches: [
      {
        id: 0,
        parent: null,
        depth: 0,
        group: null,
        line: 0,
        kind: 0,
        label: "",
      },
      { id: 1, parent: 0, depth: 1, group: 0, line: 2, kind: 1, label: "" },
    ],
    groups: [{ id: 0, kind: 1, parent: 0, branches: [1], close_line: 3 }],
    claims: [
      {
        line: 1,
        col: 1,
        role: "derive",
        branch: 0,
        arrow: false,
        math: "a = 1",
        cite: null,
        statement: {
          kind: "chain",
          any: [{ terms: ["a", "1"], links: [[0, 1, "="]], closure: null }],
        },
      },
      {
        line: 2,
        col: 1,
        role: "case",
        branch: 1,
        arrow: false,
        math: "b = a",
        cite: null,
        statement: {
          kind: "chain",
          any: [{ terms: ["b", "a"], links: [[0, 1, "="]], closure: null }],
        },
      },
    ],
    qed_line: null,
    errors: [],
  };

  it("nests blocks and claims, with expressions under the claims", () => {
    const t = wholeProofTree(g, () => true);
    expect(t.kind).toBe("proof");
    expect(t.kids.map((k) => k.kind)).toEqual(["claim", "block"]);
    expect(t.kids[1].label).toBe("Contradiction · line 2");
    expect(t.kids[1].kids[0]).toMatchObject({ kind: "claim", claim: 1 });
    expect(t.kids[0].kids[0].label).toBe("=");
  });

  it("folds claims", () => {
    const t = wholeProofTree(g, (i) => i !== 0);
    expect(t.kids[0].kids).toHaveLength(0);
  });

  it("lays out to the right, children past their parent", () => {
    const { root, width, height } = layoutRight(wholeProofTree(g, () => true));
    const claim = root.kids[0];
    expect(claim.x - claim.w / 2).toBeGreaterThan(root.x + root.w / 2);
    expect(root.y).toBe(claim.y);
    expect(width).toBeGreaterThan(0);
    expect(height).toBeGreaterThan(0);
  });

  it("links a step to the claims on the lines it uses", () => {
    expect(dependencies(g, new Map([[1, [1]]]))).toEqual([[0, 1]]);
    expect(dependencies(g, new Map([[0, [2]]]))).toEqual([]);
  });
});

describe("layout", () => {
  it("centers parents over their children without overlap", () => {
    const { root, width } = layout(parseSexpr("(+ a (* b c))")!);
    const [a, mul] = root.kids;
    expect(root.x).toBeCloseTo((a.x + mul.x) / 2);
    expect(mul.y).toBeGreaterThan(root.y);
    const [b, c] = mul.kids;
    expect(c.x - c.w / 2).toBeGreaterThanOrEqual(b.x + b.w / 2);
    expect(width).toBeGreaterThan(0);
  });
});

describe("branchItems", () => {
  it("orders claims and case groups by line", () => {
    const g: ProofGraph = {
      branches: [
        {
          id: 0,
          parent: null,
          depth: 0,
          group: null,
          line: 0,
          kind: 0,
          label: "",
        },
        { id: 1, parent: 0, depth: 1, group: 0, line: 2, kind: 0, label: "1" },
        { id: 2, parent: 0, depth: 1, group: 0, line: 3, kind: 0, label: "2" },
      ],
      groups: [{ id: 0, kind: 0, parent: 0, branches: [1, 2], close_line: 4 }],
      claims: [
        {
          line: 1,
          col: 1,
          role: "derive",
          branch: 0,
          arrow: false,
          math: "a",
          cite: null,
          statement: { kind: "expr", expr: "a" },
        },
        {
          line: 2,
          col: 1,
          role: "case",
          branch: 1,
          arrow: false,
          math: "b",
          cite: null,
          statement: { kind: "expr", expr: "b" },
        },
        {
          line: 4,
          col: 1,
          role: "derive",
          branch: 0,
          arrow: false,
          math: "c",
          cite: null,
          statement: { kind: "expr", expr: "c" },
        },
      ],
      qed_line: null,
      errors: [],
    };
    expect(branchItems(g, 0).map((i) => i.type)).toEqual([
      "claim",
      "group",
      "claim",
    ]);
    expect(branchItems(g, 1)).toEqual([{ type: "claim", index: 1, line: 2 }]);
  });
});
