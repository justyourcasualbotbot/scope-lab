// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { button, setSize, settle, text } from "./app_page";
import { lab, lease, open, useLab } from "./config_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

describe("the button for the other banners", () => {
  it("keeps the focus when the display class changes how many are open", async () => {
    await open({}, false);
    await lease("claude");
    const socket = lab.page.sockets.current;
    socket.event("config.requires_restart", { fields: ["a"] });
    socket.event("config.rejected", { target: "ui", field_path: "ui.theme", reason: "no" });
    await settle();
    button("1 more", ".scope-banners").focus();
    setSize(400, 800);
    await settle();
    expect(document.activeElement).toBe(button("2 more", ".scope-banners"));
    setSize(1600, 900);
    await settle();
    expect(document.activeElement).toBe(button("1 more", ".scope-banners"));
    expect(text(".scope-banners")).toContain("Someone else is in control.");
  });
});
