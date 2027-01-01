import { expect, type Page } from "@playwright/test";
import type { Daemon } from "./daemon";

/** Leaves the page with exactly one banner. */
export async function showOneBanner(page: Page, daemon: Daemon): Promise<void> {
  await daemon.needRestart();
  await expect(page.getByText("Restart needed.")).toHaveCount(1);
}
