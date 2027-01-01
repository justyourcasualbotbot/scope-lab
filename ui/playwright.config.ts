import { defineConfig, devices } from "@playwright/test";

export default defineConfig({
  testDir: "./tests/e2e",
  globalSetup: "./tests/e2e/support/harness_server.ts",
  // The suite takes about four minutes; shared CI machines are slower.
  globalTimeout: process.env["CI"] ? 1_200_000 : 480_000,
  timeout: 30_000,
  // Frame times are only meaningful when nothing else runs.
  workers: 1,
  forbidOnly: Boolean(process.env["CI"]),
  retries: 0,
  reporter: [["list"], ["html", { open: "never", outputFolder: "playwright-report" }]],
  outputDir: "test-results",
  use: {
    // Tracing records every frame and would slow down what is measured.
    trace: "off",
    screenshot: "only-on-failure",
  },
  projects: [
    {
      name: "chromium",
      use: { ...devices["Desktop Chrome"] },
    },
    {
      name: "firefox",
      use: {
        ...devices["Desktop Firefox"],
        // Firefox rounds performance.now() to 1 ms by default.
        launchOptions: { firefoxUserPrefs: { "privacy.reduceTimerPrecision": false } },
      },
    },
  ],
});
