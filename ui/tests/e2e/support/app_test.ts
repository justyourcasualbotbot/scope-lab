import { test as base } from "@playwright/test";
import { type Daemon, startDaemon } from "./daemon";

/**
 * `test` with a real daemon. One per worker, started when a test first asks for it and disposed
 * also after a failure.
 */
export const test = base.extend<object, { daemon: Daemon }>({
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
