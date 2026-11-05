import { defineConfig } from "@playwright/test";

// Runs inside the Playwright container on the compose edge network (see
// ui.sh). Chromium resolves the public domain to the nginx container, so the
// browser talks TLS to the real edge exactly as a visitor would.
const domain = process.env.DOMAIN ?? "localhost";

export default defineConfig({
  testDir: ".",
  timeout: 120_000,
  expect: { timeout: 20_000 },
  retries: 0,
  workers: 1,
  reporter: [["list"]],
  use: {
    baseURL: `https://${domain}`,
    ignoreHTTPSErrors: true,
    timezoneId: "UTC",
    launchOptions: {
      args: [`--host-resolver-rules=MAP ${domain} nginx`],
    },
    screenshot: "only-on-failure",
    trace: "retain-on-failure",
  },
});
