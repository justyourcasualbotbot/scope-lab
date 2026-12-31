import { test as base } from "@playwright/test";
import { type Daemon, startDaemon } from "./daemon";

/**
 * `test` with a real daemon. One per worker, started when a test first asks for it and disposed
 * also after a failure.
 */
export const test = base.extend<object, { daemon: Daemon }>({
  // The daemon outlives the test, so Manual must not: Playwright's close does not tell the page.
  page: async ({ page, daemon }, use) => {
    await use(page);
    await page.close();
    const { mode, holder_id } = (await daemon.api("GET", "/api/v1/lock")) as {
      mode: string;
      holder_id?: string;
    };
    if (mode === "manual") {
      await daemon.api("POST", "/api/v1/lock", { action: "release", holder_id });
    }
  },
  daemon: [
    // biome-ignore lint/correctness/noEmptyPattern: Playwright reads fixture names from the pattern.
    async ({}, use) => {
      const daemon = await startDaemon();
      try {
        await use(daemon);
      } finally {
        await daemon.dispose();
      }
    },
    { scope: "worker" },
  ],
});

export { expect } from "@playwright/test";
