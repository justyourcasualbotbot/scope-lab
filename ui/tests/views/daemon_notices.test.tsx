// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { button, settle, text } from "./app_page";
import { fixture, lab, open, useLab } from "./config_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const banners = (): string => text(".scope-banners");
const RESTART = "Restart needed.";
const UNREAD = "Saved profiles not read.";

const unread = (readAtNs: number) => ({
  settings_profiles_unread: { message: "p.json: it is not a profile file", read_at_ns: readAtNs },
});

/** Opens the page on a daemon whose status says `extra`; a test changes it and reconnects. */
async function openWith(extra: Record<string, unknown>) {
  const status = fixture("status.json");
  const daemon = { says: extra };
  await open({
    prepare(prepared) {
      prepared.daemon.routes["GET /api/v1/status"] = () => ({
        body: { ...status, ...daemon.says },
      });
    },
  });
  return daemon;
}

async function reconnect(): Promise<void> {
  lab.page.sockets.current.drop();
  await vi.advanceTimersByTimeAsync(500);
  lab.page.sockets.current.hello("ws-2");
  await settle();
}

async function announce(fields: readonly string[]): Promise<void> {
  lab.page.sockets.current.event("config.requires_restart", { target: "system", fields });
  await settle();
}

async function dismiss(): Promise<void> {
  button("Dismiss", ".scope-banners").click();
  await settle();
}

describe("restart needed", () => {
  it("shows what the status lists, follows the events and goes with an empty list", async () => {
    const daemon = await openWith({ restart_required: ["transport.http_port"] });
    expect(banners()).toContain(RESTART);
    expect(banners()).toContain("transport.http_port");

    await announce(["hardware.driver"]);
    expect(banners()).toContain("hardware.driver");
    expect(banners()).not.toContain("transport.http_port");

    await announce([]);
    expect(banners()).not.toContain(RESTART);

    // A restarted daemon, or a change that happened while the page was away.
    daemon.says = { restart_required: ["hardware.driver"] };
    await reconnect();
    expect(banners()).toContain(RESTART);
    daemon.says = { restart_required: [] };
    await reconnect();
    expect(banners()).not.toContain(RESTART);
  });

  it("stays dismissed until the list changes", async () => {
    const daemon = await openWith({ restart_required: ["a.b"] });
    await dismiss();
    await announce(["a.b"]);
    await reconnect();
    expect(banners()).not.toContain(RESTART);

    daemon.says = { restart_required: ["a.b", "c.d"] };
    await reconnect();
    expect(banners()).toContain("a.b, c.d");
  });
});

describe("a profile file that could not be read", () => {
  it("is told with the reason, and once for each start of the daemon", async () => {
    const daemon = await openWith({ restart_required: [], ...unread(1) });
    expect(banners()).toContain(UNREAD);
    expect(banners()).toContain("works with Default. The old file was kept.");
    expect(banners()).toContain("p.json: it is not a profile file");

    await dismiss();
    await reconnect();
    expect(banners()).not.toContain(UNREAD);

    daemon.says = { restart_required: [], ...unread(2) };
    await reconnect();
    expect(banners()).toContain(UNREAD);
  });

  it("is no longer said after the profiles changed", async () => {
    await openWith({ restart_required: [], ...unread(1) });
    lab.page.sockets.current.event("settings_profiles.changed", { active: "Bench" });
    await settle();
    expect(banners()).not.toContain(UNREAD);
  });
});
