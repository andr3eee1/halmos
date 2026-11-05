import { describe, expect, it } from "vitest";

import { formatCountdown, formatDuration, ratingTier, signed } from "./format";

describe("format", () => {
  it("formats durations", () => {
    expect(formatDuration(0)).toBe("0:00");
    expect(formatDuration(65)).toBe("1:05");
    expect(formatDuration(3725)).toBe("1:02:05");
    expect(formatDuration(-5)).toBe("0:00");
  });

  it("formats countdowns", () => {
    expect(formatCountdown(90_000)).toBe("1:30");
    expect(formatCountdown(2 * 86_400_000 + 3 * 3_600_000)).toBe("2d 3h");
  });

  it("maps ratings to tiers", () => {
    expect(ratingTier(800).name).toBe("Lemma");
    expect(ratingTier(1200).name).toBe("Conjecture");
    expect(ratingTier(1500).name).toBe("Corollary");
    expect(ratingTier(1617).name).toBe("Proposition");
    expect(ratingTier(2400).name).toBe("Halmos");
  });

  it("signs deltas", () => {
    expect(signed(17)).toBe("+17");
    expect(signed(-3)).toBe("-3");
    expect(signed(0)).toBe("0");
  });
});
