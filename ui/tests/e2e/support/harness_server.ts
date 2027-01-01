import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import tailwindcss from "@tailwindcss/vite";
import { build, preview } from "vite";
import solidPlugin from "vite-plugin-solid";

/** Builds the plot test page like the product and serves it on a free port. */
export default async function startHarness(): Promise<() => Promise<void>> {
  const root = fileURLToPath(new URL("../harness", import.meta.url));
  const outDir = await mkdtemp(path.join(tmpdir(), "scope-plot-page-"));
  const shared = { root, configFile: false, logLevel: "warn" } as const;
  await build({
    ...shared,
    plugins: [tailwindcss(), solidPlugin()],
    build: { outDir, emptyOutDir: true },
  });
  const server = await preview({
    ...shared,
    build: { outDir },
    preview: { host: "127.0.0.1", port: 0 },
  });
  const address = server.httpServer.address();
  if (address === null || typeof address === "string") {
    throw new Error("The plot test page has no port.");
  }
  process.env["SCOPE_PLOT_HARNESS_URL"] = `http://127.0.0.1:${address.port}`;
  return async () => {
    await server.close();
    await rm(outDir, { recursive: true, force: true });
  };
}
