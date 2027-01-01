import { randomUUID } from "node:crypto";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { expect, type Locator, type Page, test } from "@playwright/test";
import { status, topButton } from "./support/app_plot_page";
import { startDaemon } from "./support/daemon";
import { plotStats } from "./support/frame_times";
import { tlsProxy } from "./support/proxy";
import { makeCertificate } from "./support/tls";

/** `lan` mode as another machine sees it: HTTPS, a token, and the list of allowed networks. */

// The certificate is made here and signed by nobody.
test.use({ ignoreHTTPSErrors: true });

const tokenDialog = (page: Page): Locator =>
  page.getByRole("dialog", { name: "Access token needed" });

/** Every address that the page asks, also of sockets. */
function addressesOf(page: Page): string[] {
  const addresses: string[] = [];
  page.on("request", (request) => addresses.push(request.url()));
  page.on("websocket", (socket) => addresses.push(socket.url()));
  return addresses;
}

async function signIn(page: Page, token: string): Promise<void> {
  await tokenDialog(page).locator("input").fill(token);
  await page.keyboard.press("Enter");
  await expect(tokenDialog(page)).toBeHidden();
}

/** Run, and pictures keep arriving over the encrypted socket. */
async function expectLive(page: Page, addresses: string[]): Promise<void> {
  await topButton(page, "Run").click();
  await expect(status(page)).toHaveAttribute("title", "Live");
  const drawn = async (): Promise<number> => (await plotStats(page))?.framesDrawn ?? 0;
  await expect.poll(drawn).toBeGreaterThan(20);
  const sockets = addresses.filter((address) => address.startsWith("ws"));
  expect(sockets.length).toBeGreaterThan(0);
  for (const address of sockets) {
    expect(address).toMatch(/^wss:\/\/127\.0\.0\.1:\d+\/ws\/stream\?ticket=.+/);
  }
  expect(addresses.filter((address) => !/^(https|wss):/.test(address))).toEqual([]);
}

/** Everything a page can keep, as one text. */
const stored = (page: Page): Promise<string> =>
  page.evaluate(async () =>
    JSON.stringify([
      { ...localStorage },
      { ...sessionStorage },
      document.cookie,
      location.href,
      await indexedDB.databases(),
      await caches.keys(),
    ]),
  );

test("native TLS: token dialog on a phone, live stream, and nothing keeps the token", async ({
  page,
}) => {
  const token = randomUUID();
  const daemon = await startDaemon({
    env: { SCOPED_API_TOKEN: token },
    settings: (dir) => {
      const { cert, key } = makeCertificate(dir);
      return {
        transport: {
          mode: "lan",
          tls_enabled: true,
          tls_cert_path: cert,
          tls_key_path: key,
          allowed_cidrs: ["127.0.0.0/8"],
        },
      };
    },
  });
  try {
    expect(daemon.url).toMatch(/^https:/);
    await page.setViewportSize({ width: 360, height: 800 });
    const addresses = addressesOf(page);
    await page.goto(daemon.url);
    const dialog = tokenDialog(page);
    const input = dialog.locator("input");
    await expect(input).toBeFocused();
    for (const part of [dialog, input, dialog.getByRole("button", { name: "Connect" })]) {
      await expect(part).toBeInViewport({ ratio: 1 });
    }
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(
      360,
    );

    // Tab goes around inside the dialog. The browser's own controls may come in between, which the
    // page sees as `body`; nothing of the page behind the dialog is ever reached. Only forwards is
    // the order checked: coming back from those controls, Firefox may skip the button.
    for (const key of ["Tab", "Shift+Tab"]) {
      const reached = new Set<string>();
      for (let press = 0; press < 6; press++) {
        await page.keyboard.press(key);
        reached.add(
          await page.evaluate(() => {
            const active = document.activeElement;
            if (active === null || active === document.body) return "browser";
            return active.closest("dialog") === null ? active.outerHTML : active.tagName;
          }),
        );
      }
      const outside = [...reached].filter((name) => name.startsWith("<"));
      expect(outside, key).toEqual([]);
      expect([...reached], key).toContain("INPUT");
      if (key === "Tab") expect([...reached]).toContain("BUTTON");
    }
    await page.keyboard.press("Escape");
    await expect(dialog).toBeVisible();

    await input.fill("wrong");
    await page.keyboard.press("Enter");
    await expect(dialog).toContainText("This token is wrong");
    await expect(input).toBeFocused();
    await expect(dialog).toBeVisible();

    await signIn(page, token);
    await expectLive(page, addresses);
    expect(addresses.join("\n")).not.toContain(token);
    expect(await stored(page)).not.toContain(token);

    await page.reload();
    await expect(dialog).toBeVisible();
  } finally {
    await daemon.dispose();
  }
});

test("behind a TLS proxy: the same page, encrypted by the proxy", async ({ page }) => {
  const token = randomUUID();
  const dir = await mkdtemp(path.join(tmpdir(), "sl-proxy-"));
  const daemon = await startDaemon({
    env: { SCOPED_API_TOKEN: token },
    settings: () => ({ transport: { mode: "lan", behind_tls_proxy: true } }),
  });
  const proxy = await tlsProxy(Number(new URL(daemon.url).port), makeCertificate(dir));
  try {
    const addresses = addressesOf(page);
    await page.goto(`https://127.0.0.1:${proxy.port}`);
    await signIn(page, token);
    await expectLive(page, addresses);
    expect(await stored(page)).not.toContain(token);
  } finally {
    await proxy.close();
    await daemon.dispose();
    await rm(dir, { recursive: true, force: true });
  }
});

test("a network that is not allowed gets no page at all", async ({ page }) => {
  const daemon = await startDaemon({
    env: { SCOPED_API_TOKEN: randomUUID() },
    settings: (dir) => {
      const { cert, key } = makeCertificate(dir);
      return {
        transport: {
          mode: "lan",
          tls_enabled: true,
          tls_cert_path: cert,
          tls_key_path: key,
          allowed_cidrs: ["192.0.2.0/24"],
        },
      };
    },
  });
  try {
    await expect(page.goto(daemon.url)).rejects.toThrow(/SSL|NS_ERROR|ERR_|secure connection/i);
    // Refused for the reason that was asked for, and the daemon says so.
    await expect.poll(() => daemon.log()).toContain("not in allowed_cidrs");
    // The daemon itself is fine.
    expect(await daemon.api("GET", "/api/v1/status")).toBeTruthy();
  } finally {
    await daemon.dispose();
  }
});
