import type { Page } from "@playwright/test";

/**
 * What the frame-time scenarios need from a page with the plot. `appPage` is the product; the
 * harness stays for what the product cannot show, such as the trigger marker so far.
 */
export interface PlotPage {
  /** Opens a page that shows 4 analog channels and 16 digital rows, 60 frames per second. */
  openLive(page: Page): Promise<void>;
  /** Opens a still picture. */
  openCapture(page: Page): Promise<void>;
  /** Changes the plot's size in every display frame, with frames still arriving. */
  resizeContinuously(page: Page, durationMs: number): Promise<void>;
}

export type HarnessOptions = Readonly<Record<string, string | number>>;

export async function openHarness(page: Page, options: HarnessOptions = {}): Promise<void> {
  const url = new URL(process.env["SCOPE_PLOT_HARNESS_URL"] ?? "");
  for (const [name, value] of Object.entries(options)) {
    url.searchParams.set(name, String(value));
  }
  await page.goto(url.href);
}

export function harnessPage(
  extra: HarnessOptions = {},
): Pick<PlotPage, "openLive" | "openCapture"> {
  return {
    openLive: (page) => openHarness(page, { live: 60, ...extra }),
    openCapture: (page) => openHarness(page, extra),
  };
}
