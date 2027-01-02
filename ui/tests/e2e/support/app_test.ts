import { test as base } from "@playwright/test";
import { type Daemon, startDaemon } from "./daemon";

/** Ends Manual on behalf of whoever holds it. */
export async function releaseManual(daemon: Daemon): Promise<void> {
  const holder = async (): Promise<string | undefined> =>
    ((await daemon.api("GET", "/api/v1/lock")) as { holder_id?: string }).holder_id;
  const holder_id = await holder();
  if (holder_id === undefined) {
    return;
  }
  try {
    await daemon.api("POST", "/api/v1/lock", { action: "release", holder_id });
  } catch (error) {
    // A page that was just closed can be faster, and then there is nothing left to release.
    if ((await holder()) !== undefined) {
      throw error;
    }
  }
}

/** Until then every page says "Restart needed", also those of later tests. */
async function restartIfNeeded(daemon: Daemon): Promise<void> {
  const status = (await daemon.api("GET", "/api/v1/status")) as { restart_required: string[] };
  if (status.restart_required.length > 0) {
    await daemon.stop();
    await daemon.start();
  }
}

/**
 * `test` with a real daemon. One per worker, started when a test first asks for it and disposed
 * also after a failure.
 */
export const test = base.extend<object, { daemon: Daemon }>({
  // The daemon outlives the test, so Manual must not: Playwright's close does not always tell the
  // page.
  page: async ({ page, daemon }, use) => {
    await use(page);
    await page.close();
    await releaseManual(daemon);
    await restartIfNeeded(daemon);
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
