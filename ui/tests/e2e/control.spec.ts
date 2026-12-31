import { execFile } from "node:child_process";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import { expect, type Locator, type Page, test } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { startDaemon } from "./support/daemon";

/** One user holds Manual: another tab, the command line, and the API can only watch. */

const GRACE_S = 2;
/** The daemon's own, so that only a release can free the lock sooner. */
const DEFAULT_GRACE_S = 15;
const CLI = path.resolve(
  fileURLToPath(new URL("../../..", import.meta.url)),
  process.env["SCOPE_CLI_BIN"] ?? "build/debug/scope-cli",
);
const run = promisify(execFile);

const control = (page: Page, mode: "Observe" | "Manual"): Locator =>
  page.getByRole("group", { name: "Control" }).getByRole("button", { name: new RegExp(mode) });
const lockedBanner = (page: Page): Locator =>
  page.locator(".scope-banners").getByText("Someone else is in control.");

interface Lease {
  mode: string;
  holder_id?: string;
  remaining_s?: number;
}

test("a second tab and the command line wait until Manual is free", async ({ context }) => {
  const daemon = await startDaemon({
    settings: () => ({ hardware: { ws_disconnect_grace_s: GRACE_S } }),
  });
  try {
    const lease = async (): Promise<Lease> => (await daemon.api("GET", "/api/v1/lock")) as Lease;
    const cli = () => run(CLI, ["--unix", `${daemon.dir}/s`, "capture", "--samples", "1000"]);

    const first = await context.newPage();
    await appPage(daemon).openLive(first);
    await first.getByRole("button", { name: "Switch to Manual" }).click();
    await expect(control(first, "Manual")).toHaveAttribute("aria-pressed", "true");
    // The countdown is in the holder's own tab, too.
    await expect(first.getByRole("group", { name: "Control" })).toContainText(/\d+:\d\d/);

    const second = await context.newPage();
    await appPage(daemon).openLive(second);
    await expect(lockedBanner(second)).toBeVisible();
    await expect(second.locator(".scope-banners")).toContainText(/Time left: \d+:\d\d/);
    const countdown = async (): Promise<number> => {
      const text = (await second.locator(".scope-banners").textContent()) ?? "";
      const shown = /Time left: (\d+):(\d\d)/.exec(text);
      return Number(shown?.[1]) * 60 + Number(shown?.[2]);
    };
    const left = await countdown();
    expect(Math.abs(left - ((await lease()).remaining_s ?? 0))).toBeLessThanOrEqual(2);
    // It runs, also while nothing else happens.
    await expect.poll(countdown).toBeLessThanOrEqual(left - 2);
    await expect(second.getByRole("combobox", { name: "Channel A range" })).toBeDisabled();
    await expect(second.getByText(/another browser tab holds Manual control/)).toBeVisible();
    await expect(topButton(second, "Single")).toBeDisabled();
    await expect(control(second, "Manual")).toBeDisabled();
    await expect(second.getByRole("button", { name: "Release USB" })).toBeDisabled();

    await expect(daemon.api("POST", "/api/v1/capture", {})).rejects.toThrow(
      /409 .*ManualLockActive/,
    );
    await expect(cli()).rejects.toMatchObject({
      stderr: expect.stringContaining("ManualLockActive"),
    });

    // As if its connection were cut: the release that closing sends does not arrive.
    await first.evaluate(() => {
      window.fetch = () => new Promise<Response>(() => {});
    });
    await first.close();
    const closedAt = Date.now();
    // Not at once: a short loss of the network must not cost the control.
    expect((await lease()).mode).toBe("manual");
    await expect(lockedBanner(second)).toBeHidden({ timeout: (GRACE_S + 5) * 1000 });
    expect(Date.now() - closedAt).toBeGreaterThan((GRACE_S - 0.5) * 1000);
    expect((await lease()).mode).toBe("observe");
    await cli();
    await topButton(second, "Single").click();
    await second.waitForURL(/\/captures\//);
    await expect(status(second)).toHaveAttribute("title", /^Capture /);
  } finally {
    await daemon.dispose();
  }
});

for (const leaving of ["reload", "close"] as const) {
  test(`${leaving} in Manual gives control back at once`, async ({ context }) => {
    const daemon = await startDaemon({
      settings: () => ({ hardware: { ws_disconnect_grace_s: DEFAULT_GRACE_S } }),
    });
    try {
      const page = await context.newPage();
      await appPage(daemon).openLive(page);
      await control(page, "Manual").click();
      await expect(control(page, "Manual")).toHaveAttribute("aria-pressed", "true");

      // As a user closes it; Playwright's plain `close` does not tell the page in every browser.
      await (leaving === "reload" ? page.reload() : page.close({ runBeforeUnload: true }));
      await expect
        .poll(async () => ((await daemon.api("GET", "/api/v1/lock")) as Lease).mode, {
          timeout: 2000,
        })
        .toBe("observe");
      if (leaving === "reload") {
        await control(page, "Manual").click({ timeout: 2000 });
        await expect(control(page, "Manual")).toHaveAttribute("aria-pressed", "true");
        await expect(lockedBanner(page)).toHaveCount(0);
      }
    } finally {
      await daemon.dispose();
    }
  });
}

test("staying on the page with unsaved changes keeps Manual", async ({ context }) => {
  const daemon = await startDaemon();
  try {
    const page = await context.newPage();
    await appPage(daemon).openLive(page);
    await control(page, "Manual").click();
    await page.getByRole("textbox", { name: "Trigger level in volts" }).fill("0.1");
    await expect(page.getByText("1 change")).toBeVisible();

    const asked = page.waitForEvent("dialog");
    await page.close({ runBeforeUnload: true });
    const dialog = await asked;
    expect(dialog.type()).toBe("beforeunload");
    await dialog.dismiss();
    // Long enough for a release that was sent to arrive.
    await page.waitForTimeout(500);
    expect(((await daemon.api("GET", "/api/v1/lock")) as Lease).mode).toBe("manual");
    await expect(control(page, "Manual")).toHaveAttribute("aria-pressed", "true");
  } finally {
    await daemon.dispose();
  }
});
