import { readFile, writeFile } from "node:fs/promises";
import path from "node:path";
import { expect, type Page } from "@playwright/test";
import type { Daemon } from "./daemon";

/** Leaves the page with exactly one banner. */
export async function showOneBanner(page: Page, daemon: Daemon): Promise<void> {
  await daemon.needRestart();
  await expect(page.getByText("Restart needed.")).toHaveCount(1);
}

/**
 * Adds the banner about settings in `ui.json` that `scoped` does not know; the more `keys`, the
 * longer it is. Returns what takes them out again, which also takes the banner away.
 */
export async function showSettingsBanner(
  page: Page,
  daemon: Daemon,
  keys: readonly string[],
): Promise<() => Promise<void>> {
  const file = path.join(daemon.dir, "config", "ui.json");
  const before = await readFile(file, "utf8");
  const unknown = Object.fromEntries(keys.map((key) => [key, 1]));
  await writeFile(file, JSON.stringify({ ...JSON.parse(before), ...unknown }));
  const text = page.getByText("Some display settings were not used.");
  // Where only one banner is open, it waits behind "1 more".
  const more = page.getByRole("button", { name: "1 more" });
  await expect(text.or(more)).toBeVisible();
  return async () => {
    await writeFile(file, before);
    await expect(text.or(more)).toHaveCount(0);
  };
}
