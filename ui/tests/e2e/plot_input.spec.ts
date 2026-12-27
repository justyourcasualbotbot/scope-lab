import { expect, type Locator, test } from "@playwright/test";
import { openHarness } from "./support/plot_page";
import { cursorHandle, plotRegion } from "./support/scenarios";

const currentValue = async (slider: Locator): Promise<number> =>
  Number(await slider.getAttribute("aria-valuenow"));

test("cursors and trigger level work with the keyboard", async ({ page }) => {
  await openHarness(page);
  const cursor = cursorHandle(page, "T1");
  await cursor.focus();
  await expect(cursor).toHaveAttribute("aria-valuetext", "20 µs");
  await page.keyboard.press("ArrowRight");
  await expect(cursor).toHaveAttribute("aria-valuetext", "21 µs");
  await page.keyboard.press("Shift+ArrowLeft");
  await expect(cursor).toHaveAttribute("aria-valuetext", "11 µs");

  const trigger = page.getByRole("slider", { name: "Trigger marker" });
  await trigger.focus();
  await page.keyboard.press("Shift+ArrowUp");
  await expect(trigger).toHaveAttribute("aria-valuetext", "0.200 V, channel A");
});

test("a tap places the cursor that was tapped before", async ({ page }) => {
  await openHarness(page);
  const plot = await plotRegion(page).boundingBox();
  const cursor = cursorHandle(page, "T2");
  const handle = await cursor.boundingBox();
  if (plot === null || handle === null) throw new Error("not visible");
  await page.mouse.click(handle.x + handle.width / 2, plot.y + 12);
  await expect(cursor).toBeFocused();
  expect(await currentValue(cursor)).toBe(120_000);
  await page.mouse.click(plot.x + plot.width * 0.8, plot.y + plot.height / 2);
  await expect.poll(() => currentValue(cursor)).toBeGreaterThan(250_000);
  await expect(cursor).toBeFocused();
});

test("dragging the trigger marker changes its level", async ({ page }) => {
  await openHarness(page);
  const trigger = page.getByRole("slider", { name: "Trigger marker" });
  await expect(trigger).toBeVisible();
  const box = await trigger.boundingBox();
  if (box === null) throw new Error("not visible");
  const x = box.x + box.width / 2;
  const y = box.y + box.height / 2;
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x, y - 20, { steps: 4 });
  await page.mouse.up();
  await expect.poll(() => currentValue(trigger)).toBeGreaterThan(0.5);
});

test("too many channels scroll inside the plot", async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 400 });
  await openHarness(page);
  const scroller = page.getByRole("group", { name: "Oscilloscope plot" });
  const scrollTop = (): Promise<number> => scroller.evaluate((element) => element.scrollTop);
  await expect
    .poll(() => scroller.evaluate((element) => element.scrollHeight - element.clientHeight))
    .toBeGreaterThan(50);
  await page.mouse.move(180, 200);
  await page.keyboard.down("Shift");
  await page.mouse.wheel(0, 100);
  await page.keyboard.up("Shift");
  await expect.poll(scrollTop).toBeGreaterThan(50);
  // The trigger's lane is scrolled away, and its marker with it.
  await expect(page.getByRole("slider", { name: "Trigger marker" })).toBeHidden();
  expect(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth)).toBe(
    true,
  );
});

test("resizing never shows an empty plot", async ({ page }) => {
  await openHarness(page);
  await expect(cursorHandle(page, "T1")).toBeVisible();
  const { emptyPictures, newCanvases } = await page.evaluate(async () => {
    const box = document.getElementById("box") as HTMLElement;
    const canvas = document.querySelector("[data-plot-layer=traces]") as HTMLCanvasElement;
    const context = canvas.getContext("2d") as CanvasRenderingContext2D;
    /**
     * Resolves after the browser painted the frame that reports the new size, and before the next
     * one: a task posted from a resize report runs then, whoever observed first.
     */
    const painted = (): Promise<void> =>
      new Promise((resolve) => {
        const channel = new MessageChannel();
        channel.port1.onmessage = () => resolve();
        const observer = new ResizeObserver(() => {
          observer.disconnect();
          channel.port2.postMessage(null);
        });
        observer.observe(box);
      });
    let emptyPictures = 0;
    let newCanvases = 0;
    // To less than half and back: both times the canvases are allocated again, which clears them.
    for (const width of ["35vw", "100vw", "35vw", "100vw", "35vw", "100vw"]) {
      await new Promise((resolve) => requestAnimationFrame(resolve));
      const before = canvas.width;
      box.style.width = width;
      await painted();
      if (canvas.width !== before) newCanvases += 1;
      const { data } = context.getImageData(0, 0, canvas.width, canvas.height);
      if (!data.some((value) => value !== 0)) emptyPictures += 1;
    }
    return { emptyPictures, newCanvases };
  });
  // Without new canvases this test could not fail.
  expect(newCanvases).toBe(6);
  expect(emptyPictures).toBe(0);
});
