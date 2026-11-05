import { expect, test, type Page } from "@playwright/test";

const RUN = process.env.RUN ?? String(Date.now());
const PASSWORD = "correct-horse-battery";
const ADMIN = `alice_${RUN}`;
const PLAYER = `pia_${RUN}`;
const PROBLEM = `ui-${RUN}-tower`;
const CONTEST = `ui-${RUN}`;
const PROOF = `ui-${RUN}-proof`;
// A real 1x1 PNG, standing in for a phone photo of handwritten work.
const PAGE_PNG = Buffer.from(
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==",
  "base64",
);

test.describe.configure({ mode: "serial" });

// Every page must load without errors: in particular no Content Security
// Policy violations from KaTeX, fonts or the WebSocket.
function watchConsole(page: Page): string[] {
  const errors: string[] = [];
  page.on("console", (m) => {
    if (m.type() === "error") {
      errors.push(m.text());
    }
  });
  page.on("pageerror", (e) => errors.push(e.message));
  return errors;
}

async function signIn(page: Page, handle: string) {
  await page.goto("/login");
  await page.getByLabel("Handle or email").fill(handle);
  await page.getByLabel("Password").fill(PASSWORD);
  await page.getByRole("button", { name: "Sign in" }).click();
  await expect(page.locator(".account .handle")).toHaveText(handle);
}

// "YYYY-MM-DDTHH:mm" for <input type="datetime-local"> (browser is in UTC).
function localInput(d: Date): string {
  return d.toISOString().slice(0, 16);
}

function modpow(a: bigint, b: bigint, p: bigint): bigint {
  let r = 1n;
  a %= p;
  while (b > 0n) {
    if (b & 1n) {
      r = (r * a) % p;
    }
    a = (a * a) % p;
    b >>= 1n;
  }
  return r;
}

test("admin authors a problem and a running contest in the admin page", async ({
  page,
}) => {
  const errors = watchConsole(page);
  await signIn(page, ADMIN);
  await page.getByRole("link", { name: "Admin" }).click();

  await page.getByLabel(/^Slug/).fill(PROBLEM);
  await page.getByLabel(/^Title/).fill("Tower of Powers");
  await page.getByLabel(/^Solver key/).fill("modular_tower");
  await page.getByLabel(/^Difficulty/).fill("1200");
  await page.getByLabel(/^Tags/).fill("number-theory, ui-test");
  await page
    .getByPlaceholder("Compute $a^b mod p$.")
    .fill(
      "Compute $a^b mod p$, where $p$ is prime.\n\n- Answer with an integer.",
    );
  await expect(page.locator(".typst .katex").first()).toBeVisible();
  await page
    .locator("textarea.mono")
    .nth(1)
    .fill(
      JSON.stringify({
        a: { type: "int", min: 2, max: 50 },
        b: { type: "int", min: 1, max: 1000 },
        p: { type: "prime", min: 1000, max: 100000 },
      }),
    );
  await page.getByRole("button", { name: "Create problem" }).click();
  await expect(page.getByText("Created.")).toBeVisible();

  await page.getByRole("tab", { name: "Checkpoints" }).click();
  await page.getByLabel(/^Problem slug/).fill(PROBLEM);
  await page.getByLabel(/^Label/).fill("Sum of squares");
  await page.getByLabel(/^Reference expression/).fill("n(n+1)(2n+1)/6 + a*n");
  await expect(page.locator(".preview .katex")).toBeVisible();
  await page
    .getByLabel(/^Prompt/)
    .fill("Give $sum_(k=1)^n k^2 + a n$ in closed form.");
  await page.getByRole("button", { name: "Save checkpoint" }).click();
  await expect(page.getByText("Checkpoint 1 saved.")).toBeVisible();

  await page.getByRole("tab", { name: "Contest", exact: true }).click();
  const now = Date.now();
  await page.getByLabel(/^Slug/).fill(CONTEST);
  await page.getByLabel(/^Title/).fill("UI Round");
  await page.getByLabel(/^Starts/).fill(localInput(new Date(now - 60_000)));
  await page.getByLabel(/^Ends/).fill(localInput(new Date(now + 30 * 60_000)));
  await page.getByLabel("Published").check();
  await page.getByRole("button", { name: "Create contest" }).click();
  await expect(page.getByText("Created. Add problems below.")).toBeVisible();
  await page.getByLabel(/^Problem slug/).fill(PROBLEM);
  await page.getByLabel(/^Points/).fill("100");
  await page.getByRole("button", { name: "Set problem" }).click();
  await expect(page.getByText("Problem A set.")).toBeVisible();
  await expect(page.locator("td.mono", { hasText: PROBLEM })).toBeVisible();

  // A proof problem, authored the same way.
  await page.getByRole("tab", { name: "Problem", exact: true }).click();
  await page.getByLabel(/^Slug/).fill(PROOF);
  await page.getByLabel(/^Title/).fill("Irrational roots");
  await page.getByLabel(/^Kind/).selectOption("proof");
  await page
    .getByPlaceholder("Compute $a^b mod p$.")
    .fill("Prove that $sqrt(2)$ is irrational.");
  await page.getByLabel("Public (listed for practice)").check();
  await page.getByRole("button", { name: "Create problem" }).click();
  await expect(page.getByText("Created.")).toBeVisible();

  expect(errors, errors.join(" | ")).toEqual([]);
});

test("a new contestant registers, solves live and lands on the scoreboard", async ({
  page,
}) => {
  const errors = watchConsole(page);
  await page.goto("/register");
  await page.getByLabel("Handle").fill(PLAYER);
  await page.getByLabel("Email").fill(`${PLAYER}@halmos.test`);
  await page.getByLabel("Password").fill(PASSWORD);
  await page.getByRole("button", { name: "Create account" }).click();
  await expect(page.locator(".account .handle")).toHaveText(PLAYER);

  // Members get their home page at "/", not the landing page.
  await page.goto("/");
  await expect(
    page.getByRole("heading", { level: 1, name: PLAYER }),
  ).toBeVisible();
  await expect(page.getByText("Welcome back")).toBeVisible();
  await expect(page.locator("#pricing")).toHaveCount(0);

  await page.goto(`/contests/${CONTEST}`);
  await expect(page.getByRole("heading", { name: "UI Round" })).toBeVisible();
  await page.getByRole("button", { name: "Register" }).click();
  await expect(
    page.getByRole("button", { name: "Registered ✓" }),
  ).toBeVisible();
  await page.getByRole("link", { name: "Tower of Powers" }).click();
  await expect(page).toHaveURL(new RegExp(`contest=${CONTEST}`));
  await expect(page.locator(".statement .katex").first()).toBeVisible();

  // The instance parameters are typeset; KaTeX keeps the source in MathML.
  const tex = await page.locator(".params annotation").textContent();
  const m = /a = (\d+).*b = (\d+).*p = (\d+)/.exec(tex ?? "");
  expect(m).not.toBeNull();
  const [a, b, p] = [BigInt(m![1]), BigInt(m![2]), BigInt(m![3])];

  await page.locator("input[name=answer]").fill(String(modpow(a, b, p)));
  await page.getByRole("button", { name: "Submit", exact: true }).click();
  // The verdict arrives over the WebSocket; no reload.
  await expect(page.locator(".problem-side .v-halmos")).toHaveCount(1);

  const cp = page.locator("input[name=checkpoint-1]");
  await cp.fill(`(2n^3+3n^2+n)/6 + ${a}n`);
  await expect(page.locator(".checkpoint .preview .katex")).toBeVisible();
  await page.getByRole("button", { name: "Check" }).click();
  await expect(page.locator(".problem-side .v-halmos")).toHaveCount(2);

  await cp.fill("n^2");
  await page.getByRole("button", { name: "Check" }).click();
  await expect(page.locator(".problem-side .v-wrong_answer")).toHaveCount(1);
  await page
    .locator(".problem-side tr", { has: page.locator(".v-wrong_answer") })
    .getByRole("link")
    .click();
  await expect(page.getByText("differs from the reference")).toBeVisible();

  await page.goto(`/contests/${CONTEST}/standings`);
  const row = page.locator("table.standings tbody tr", { hasText: PLAYER });
  await expect(row).toHaveClass(/me/);
  await expect(row.locator("td.cell.solved")).toBeVisible();
  await expect(row.locator("td.num.strong")).toHaveText("100");

  await page.getByRole("link", { name: PLAYER }).first().click();
  await expect(page.getByRole("heading", { name: PLAYER })).toBeVisible();
  await expect(page.getByText("No rated contests yet.")).toBeVisible();

  // Handwritten proof: attach a photo (on a phone, "Take photo" opens the
  // camera), submit, and see it on the submission page.
  await page.goto(`/problems/${PROOF}`);
  await page.locator("input[name=photos]").setInputFiles({
    name: "page-1.png",
    mimeType: "image/png",
    buffer: PAGE_PNG,
  });
  await expect(page.getByAltText("Page 1")).toBeVisible();
  await page.getByRole("button", { name: "Submit proof" }).click();
  const proofRow = page.locator(".problem-side tr", { hasText: "proof" });
  await expect(proofRow).toHaveCount(1);
  await proofRow.getByRole("link").click();
  const shown = page.getByAltText("Page 1 of the proof");
  await expect(shown).toBeVisible();
  await expect
    .poll(() => shown.evaluate((img: HTMLImageElement) => img.naturalWidth))
    .toBeGreaterThan(0);
  await expect(page.getByText("Page 1 of 1")).toBeVisible();

  expect(errors, errors.join(" | ")).toEqual([]);
});

test("anonymous visitors can browse but must sign in to submit", async ({
  browser,
}) => {
  const context = await browser.newContext();
  const page = await context.newPage();
  const errors = watchConsole(page);

  await page.goto("/");
  await expect(page.getByRole("heading", { level: 1 })).toContainText(
    "judged to the last",
  );

  // Landing page for visitors: its sections, the FAQ and link previews.
  for (const name of [
    "From statement to verdict",
    "Three kinds of answers, one standard",
    "Free to compete",
    "Questions, answered",
  ]) {
    await expect(page.getByRole("heading", { level: 2, name })).toBeVisible();
  }
  const faq = page.getByRole("button", {
    name: "Can I hand in a handwritten proof?",
  });
  await expect(faq).toHaveAttribute("aria-expanded", "false");
  await faq.click();
  await expect(faq).toHaveAttribute("aria-expanded", "true");
  await expect(page.getByText("Up to six pages per proof.")).toBeVisible();
  await expect(page.locator('meta[property="og:image"]')).toHaveAttribute(
    "content",
    "https://halmos.gg/og.png",
  );
  const ogType = await page.evaluate(() =>
    fetch("/og.png").then((r) => r.headers.get("content-type")),
  );
  expect(ogType).toBe("image/png");
  await page.locator("#pricing").getByRole("link").click();
  await expect(page).toHaveURL(/\/register$/);
  await page.goto("/");

  // Theme: follows the system (light here) until toggled; the choice survives
  // a reload and is applied before paint.
  const html = page.locator("html");
  await expect(html).not.toHaveClass(/dark/);
  await page.getByRole("button", { name: "Switch to dark theme" }).click();
  await expect(html).toHaveClass(/dark/);
  await page.reload();
  await expect(html).toHaveClass(/dark/);
  await page.getByRole("button", { name: "Switch to light theme" }).click();
  await expect(html).not.toHaveClass(/dark/);
  const header = page.getByRole("banner");
  await header.getByRole("link", { name: "Contests", exact: true }).click();
  await page.getByRole("link", { name: "UI Round" }).first().click();
  await page.getByRole("link", { name: "Tower of Powers" }).click();
  await expect(
    page.getByText("Sign in to get your personal instance and submit."),
  ).toBeVisible();
  await expect(page.locator(".params")).toHaveCount(0);

  await header.getByRole("link", { name: "Leaderboard" }).click();
  await expect(
    page.getByRole("heading", { name: "Leaderboard" }),
  ).toBeVisible();
  await page.goto("/no-such-page");
  await expect(page.getByText("This page does not exist")).toBeVisible();

  // Phone width: nothing may force sideways scrolling.
  await page.setViewportSize({ width: 375, height: 812 });
  for (const path of ["/", `/problems/${PROOF}`, "/leaderboard"]) {
    await page.goto(path);
    await expect(page.getByRole("heading").first()).toBeVisible();
    const overflow = await page.evaluate(
      () => document.documentElement.scrollWidth - window.innerWidth,
    );
    expect(overflow, `horizontal overflow on ${path}`).toBeLessThanOrEqual(0);
  }

  expect(errors, errors.join(" | ")).toEqual([]);
  await context.close();
});
