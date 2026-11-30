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

const GOOD_PROOF = [
  "Fie $x$ cu $x^2 - 5x + 6 = 0$.",
  "Atunci $(x - 2)(x - 3) = 0$.",
  "Cazul 1: $x - 2 = 0$, deci $x = 2$.",
  "Cazul 2: $x - 3 = 0$, deci $x = 3$.",
  "În ambele cazuri $x = 2$ sau $x = 3$.",
].join("\n");
// Line 1 uses x as an angle and a number at once, which only a reviewer can
// accept.
const REVIEW_PROOF = "Then $sin(x)^2 <= x^2$.\nDeci $x = 2$ sau $x = 3$.";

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

test("admin authors problems and a running contest in the admin panel", async ({
  page,
}) => {
  const errors = watchConsole(page);
  page.on("dialog", (d) => d.accept());
  await signIn(page, ADMIN);
  await page.getByRole("link", { name: "Admin" }).click();
  await expect(page.getByRole("heading", { name: "Overview" })).toBeVisible();
  await expect(
    page.getByRole("link", { name: /Awaiting review/ }),
  ).toBeVisible();

  // A numeric problem, then its first checkpoint on the edit page.
  await page.getByRole("link", { name: "New problem" }).click();
  await page.getByLabel(/^Slug/).fill(PROBLEM);
  await page.getByLabel(/^Title/).fill("Tower of Powers");
  await page.getByLabel(/^Solver/).selectOption("modular_tower");
  await page.getByLabel(/^Difficulty/).fill("1200");
  await page.getByLabel(/^Tags/).fill("number-theory, ui-test");
  await page
    .getByLabel("Statement", { exact: true })
    .fill(
      "Compute $a^b mod p$, where $p$ is prime.\n\n- Answer with an integer.",
    );
  await expect(page.locator(".typst .katex").first()).toBeVisible();
  await page.getByLabel(/^Parameter schema/).fill(
    JSON.stringify({
      a: { type: "int", min: 2, max: 50 },
      b: { type: "int", min: 1, max: 1000 },
      p: { type: "prime", min: 1000, max: 100000 },
    }),
  );
  await page.getByRole("button", { name: "Create problem" }).click();
  await expect(page).toHaveURL(new RegExp(`/admin/problems/${PROBLEM}$`));
  await expect(
    page.getByRole("heading", { name: "Tower of Powers" }),
  ).toBeVisible();

  await page.getByLabel(/^Label/).fill("Sum of squares");
  await page.getByLabel(/^Reference expression/).fill("n(n+1)(2n+1)/6 + a*n");
  await expect(page.locator(".preview .katex")).toBeVisible();
  await page.getByLabel(/^Free variables/).fill("n");
  await page.getByLabel(/^Points/).fill("3");
  await page
    .getByLabel(/^Prompt/)
    .fill("Give $sum_(k=1)^n k^2 + a n$ in closed form.");
  await page.getByRole("button", { name: "Add checkpoint" }).click();
  await expect(page.getByText("Checkpoint 1 saved.")).toBeVisible();
  await expect(
    page.getByRole("cell", { name: "n(n+1)(2n+1)/6 + a*n" }),
  ).toBeVisible();

  // A running contest with that problem.
  await page
    .getByRole("navigation", { name: "Admin" })
    .getByRole("link", { name: "Contests" })
    .click();
  await page.getByRole("link", { name: "New contest" }).click();
  const now = Date.now();
  await page.getByLabel(/^Slug/).fill(CONTEST);
  await page.getByLabel(/^Title/).fill("UI Round");
  await page.getByLabel(/^Starts/).fill(localInput(new Date(now - 60_000)));
  await page.getByLabel(/^Ends/).fill(localInput(new Date(now + 30 * 60_000)));
  await page.getByRole("switch", { name: "Published" }).click();
  await page.getByRole("button", { name: "Create contest" }).click();
  await expect(page).toHaveURL(new RegExp(`/admin/contests/${CONTEST}$`));
  await page.getByLabel(/^Problem slug/).fill(PROBLEM);
  await page.getByLabel(/^Points/).fill("100");
  await page.getByRole("button", { name: "Set problem" }).click();
  await expect(page.getByText("Problem A set.")).toBeVisible();
  await expect(
    page.getByRole("cell", { name: /Tower of Powers/ }),
  ).toBeVisible();

  // A proof problem checked automatically, with a hidden milestone.
  await page.goto("/admin/problems/new");
  await page.getByLabel(/^Slug/).fill(PROOF);
  await page.getByLabel(/^Title/).fill("Roots of a quadratic");
  await page.getByLabel(/^Kind/).selectOption("proof");
  await page
    .getByLabel("Statement", { exact: true })
    .fill("Solve $x^2 - 5x + 6 = 0$.");
  await page
    .getByRole("switch", { name: "Public (listed for practice)" })
    .click();
  await page
    .getByRole("switch", { name: "Check typed proofs automatically" })
    .click();
  await page.getByLabel(/^Hypotheses/).fill("x^2 - 5x + 6 = 0");
  await page.getByLabel(/^Goal/).fill("x = 2 or x = 3");
  await page.getByRole("button", { name: "Create problem" }).click();
  await expect(page).toHaveURL(new RegExp(`/admin/problems/${PROOF}$`));
  await page.getByLabel(/^Label/).fill("One root");
  await page.getByLabel(/^Equation/).fill("x = 2");
  await page.getByLabel(/^Points/).fill("3");
  await page.getByRole("button", { name: "Add milestone" }).click();
  await expect(page.getByText("Milestone 1 saved.")).toBeVisible();

  // Try the judge: a sample proof against the setup, nothing stored.
  await page
    .getByLabel("Sample proof")
    .fill("Factoring, $(x - 2)(x - 3) = 0$.\nSo $x = 2$ or $x = 3$.");
  await page.getByRole("button", { name: "Check with the judge" }).click();
  await expect(page.getByTestId("trial-outcome")).toHaveText("HALMOS 7/7", {
    timeout: 30000,
  });
  await expect(page.locator(".proof-report")).toBeVisible();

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

  // A typed proof is checked line by line, with a guide next to the box.
  await page.goto(`/problems/${PROOF}`);
  await page.getByText("How typed proofs are checked").click();
  await expect(
    page.getByText("In both cases $x = 2$ or $x = 3$."),
  ).toBeVisible();
  await page.locator("textarea[name=proof]").fill(GOOD_PROOF);
  await page.getByRole("button", { name: "Submit proof" }).click();
  await expect(page.locator(".problem-side .v-halmos")).toHaveCount(1);
  await page
    .locator(".problem-side tr", { has: page.locator(".v-halmos") })
    .getByRole("link")
    .click();
  await expect(page.getByText("Goal reached")).toBeVisible();
  await expect(page.locator('.proof-report [data-line="2"]')).toHaveAttribute(
    "data-status",
    "ok",
  );

  // A step the judge cannot check yet goes to a reviewer.
  await page.goto(`/problems/${PROOF}`);
  await page.locator("textarea[name=proof]").fill(REVIEW_PROOF);
  await page.getByRole("button", { name: "Submit proof" }).click();
  await expect(
    page.locator(".problem-side tr", { hasText: "proof" }),
  ).toHaveCount(3);

  expect(errors, errors.join(" | ")).toEqual([]);
});

test("staff review proofs, rejudge and manage roles in the admin panel", async ({
  page,
}) => {
  const errors = watchConsole(page);
  page.on("dialog", (d) => d.accept());
  await signIn(page, ADMIN);

  // The proof with an unchecked step waits in the review queue, after
  // the photo-only proof.
  await page.goto("/admin/review");
  const rows = page.locator("tbody tr", { hasText: PLAYER });
  await expect(async () => {
    await page.reload();
    await expect(rows).toHaveCount(2, { timeout: 1000 });
  }).toPass();
  await rows.last().getByRole("link", { name: "Review" }).click();
  await expect(
    page.getByText(/could not verify this inequality/).first(),
  ).toBeVisible();
  await page.getByRole("checkbox", { name: "Accept line 1" }).click();
  await page
    .getByRole("button", { name: "Accept 1 line and re-check" })
    .click();
  await expect(page.locator(".v-halmos").first()).toBeVisible();
  await expect(
    page.locator(".proof-report").getByText("accepted by a reviewer"),
  ).toBeVisible();
  await expect(page.getByText(`${ADMIN} accepted line 1`)).toBeVisible();

  // The photo-only proof is graded by hand.
  await page.goto("/admin/review");
  await expect(rows).toHaveCount(1);
  await rows.getByRole("link", { name: "Review" }).click();
  await expect(page.getByAltText("Page 1 of the proof")).toBeVisible();
  await page.getByLabel(/^Verdict/).selectOption("partial");
  await page.getByLabel(/^Score/).fill("4");
  await page
    .getByLabel(/^Note to the contestant/)
    .fill("Missing the converse.");
  await page.getByRole("button", { name: "Save grade" }).click();
  await expect(page.locator(".v-partial").first()).toContainText("4/7");
  await expect(page.getByText("Missing the converse.").first()).toBeVisible();

  // Bulk rejudge from the submissions list.
  await page.goto(`/admin/submissions?problem=${PROBLEM}`);
  await expect(page.locator("tbody tr").first()).toBeVisible();
  await page.getByRole("checkbox", { name: "Select all" }).click();
  await page.getByRole("button", { name: "Rejudge selected" }).click();
  await expect(page.getByText(/re-queued/)).toBeVisible();

  // Judge statistics: the proofs of this run, by who decided them.
  await page.goto("/admin/stats");
  await expect(
    page.getByRole("heading", { name: "Judge statistics" }),
  ).toBeVisible();
  await expect(page.getByText("Decided by the judge").first()).toBeVisible();
  await expect(
    page.getByRole("img", {
      name: "Proofs per day, split by who decided them",
    }),
  ).toBeVisible();
  await page.getByRole("button", { name: "All time" }).click();
  await expect(page.getByRole("button", { name: "All time" })).toHaveAttribute(
    "aria-pressed",
    "true",
  );
  await expect(page.getByText("Verdicts of judged proofs")).toBeVisible();

  // Roles.
  await page.goto("/admin/users");
  await page.getByLabel("Search users").fill(PLAYER);
  await page.getByLabel(`Role of ${PLAYER}`).selectOption("setter");
  await expect(page.getByText(`${PLAYER} is now a setter.`)).toBeVisible();

  // The admin panel fits a phone: nothing scrolls sideways.
  await page.setViewportSize({ width: 375, height: 812 });
  for (const path of [
    "/admin",
    "/admin/submissions",
    "/admin/review",
    "/admin/stats",
  ]) {
    await page.goto(path);
    await expect(page.getByRole("heading", { level: 1 }).first()).toBeVisible();
    const overflow = await page.evaluate(
      () => document.documentElement.scrollWidth - window.innerWidth,
    );
    expect(overflow, `horizontal overflow on ${path}`).toBeLessThanOrEqual(0);
  }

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

test("photos for a proof are taken on a phone that is not signed in", async ({
  page,
  browser,
}) => {
  const errors = watchConsole(page);
  await signIn(page, PLAYER);
  await page.goto(`/problems/${PROOF}`);
  await page.getByRole("button", { name: "Use your phone" }).click();
  const panel = page.getByRole("region", {
    name: "Upload photos from your phone",
  });
  await expect(
    panel.getByRole("img", { name: "QR code for the phone upload link" }),
  ).toBeVisible();
  await expect(panel.getByTestId("handoff-code")).toHaveText(
    /^[A-Z2-9]{4}-[A-Z2-9]{4}$/,
  );
  const link = (await panel.getAttribute("data-link")) ?? "";
  expect(link).toMatch(/\/phone#t=[\w-]{40,}$/);

  // The phone: its own browser, no session, no navigation.
  const phone = await browser.newContext({
    viewport: { width: 390, height: 844 },
    isMobile: true,
    hasTouch: true,
  });
  const mobile = await phone.newPage();
  const phoneErrors = watchConsole(mobile);
  await mobile.goto(link);
  await expect(
    mobile.getByRole("heading", { name: "Photograph your handwritten proof" }),
  ).toBeVisible();
  expect(new URL(mobile.url()).hash, "the token is wiped from the URL").toBe(
    "",
  );
  await expect(mobile.getByRole("link")).toHaveCount(0);
  await expect(panel.getByText("Phone connected")).toBeVisible();

  await mobile.locator("input[name=photos]").setInputFiles([
    { name: "page-1.png", mimeType: "image/png", buffer: PAGE_PNG },
    { name: "page-2.png", mimeType: "image/png", buffer: PAGE_PNG },
  ]);
  await expect(mobile.getByText("2 of 6 photos sent")).toBeVisible();
  await expect(mobile.getByLabel("Photo 2: sent")).toBeVisible();

  // The PC: both photos joined the proof form live.
  await expect(page.getByAltText("Page 2")).toBeVisible();
  await expect(
    panel.getByText("2 photos received from your phone."),
  ).toBeVisible();
  await mobile.getByRole("button", { name: "Done" }).click();
  await expect(mobile.getByText("All done")).toBeVisible();

  // Submitting sends them with the proof and revokes the link.
  await page.getByRole("button", { name: "Submit proof" }).click();
  await expect(
    page.getByRole("button", { name: "Use your phone" }),
  ).toBeVisible();
  await expect(
    page.locator(".problem-side tr", { hasText: "proof" }),
  ).toHaveCount(4);
  const again = await phone.newPage();
  await again.goto(link);
  await expect(again.getByText("This link has expired")).toBeVisible();
  await page
    .locator(".problem-side tr", { hasText: "proof" })
    .first()
    .getByRole("link")
    .click();
  await expect(page.getByText("Page 1 of 2")).toBeVisible();

  expect(errors, errors.join(" | ")).toEqual([]);
  expect(phoneErrors, phoneErrors.join(" | ")).toEqual([]);
  await phone.close();
});
