import { randomUUID } from "node:crypto";
import { expect, test } from "@playwright/test";
import { status, topButton } from "./support/app_plot_page";
import { startDaemon } from "./support/daemon";

/** The token sign-in against a real daemon. Encrypted access (`lan` mode) follows in Stage 3.2. */
test("a protected daemon asks for its token, and the page never stores it", async ({ page }) => {
  const token = randomUUID();
  const daemon = await startDaemon({ env: { SCOPED_API_TOKEN: token } });
  try {
    const addresses: string[] = [];
    page.on("request", (request) => addresses.push(request.url()));
    page.on("websocket", (socket) => addresses.push(socket.url()));

    await page.goto(daemon.url);
    const dialog = page.getByRole("dialog", { name: "Access token needed" });
    const input = dialog.locator("input");
    await input.fill("wrong");
    await page.keyboard.press("Enter");
    await expect(dialog).toContainText("This token is wrong");

    await input.fill(token);
    await page.keyboard.press("Enter");
    await expect(dialog).toBeHidden();
    await topButton(page, "Run").click();
    await expect(status(page)).toHaveAttribute("title", "Live");

    const sockets = addresses.filter((address) => address.startsWith("ws"));
    expect(sockets.length).toBeGreaterThan(0);
    for (const address of sockets) {
      expect(address).toContain("/ws/stream?ticket=");
    }
    expect(addresses.join("\n")).not.toContain(token);
    const stored = await page.evaluate(() =>
      JSON.stringify([{ ...localStorage }, { ...sessionStorage }, document.cookie]),
    );
    expect(stored).not.toContain(token);

    await page.reload();
    await expect(dialog).toBeVisible();
  } finally {
    await daemon.dispose();
  }
});
