import { expect, type Page } from "@playwright/test";
import type { Daemon } from "./daemon";

/**
 * Leaves the page without any banner. A daemon that just started may show "Restart needed" a
 * moment later, and only sometimes, so one is caused first: the earlier one has then arrived too.
 */
export async function clearBanners(page: Page, daemon: Daemon): Promise<void> {
  const notice = page.getByText("Restart needed.");
  await daemon.needRestart();
  await expect(notice.first()).toBeVisible();
  const dismiss = page.locator(".scope-banners").getByRole("button", { name: "Dismiss" });
  while ((await dismiss.count()) > 0) {
    await dismiss.first().click();
  }
  await expect(notice).toHaveCount(0);
}

/** Leaves the page with exactly one banner. */
export async function showOneBanner(page: Page, daemon: Daemon): Promise<void> {
  await clearBanners(page, daemon);
  await daemon.needRestart();
  await expect(page.getByText("Restart needed.")).toHaveCount(1);
}
