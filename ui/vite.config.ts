import tailwindcss from "@tailwindcss/vite";
import { defineConfig } from "vite";
import solidPlugin from "vite-plugin-solid";

const devHost = process.env["VITE_DEV_HOST"] ?? "127.0.0.1";
const devPort = Number.parseInt(process.env["VITE_DEV_PORT"] ?? "20710", 10);
const apiTarget = process.env["SCOPED_PROXY_TARGET"] ?? "http://127.0.0.1:20700";

export default defineConfig({
  plugins: [tailwindcss(), solidPlugin()],
  server: {
    host: devHost,
    port: devPort,
    strictPort: true,
    proxy: {
      "/api": {
        target: apiTarget,
        changeOrigin: false,
      },
      "/ws": {
        target: apiTarget,
        ws: true,
        changeOrigin: false,
      },
    },
  },
  build: {
    outDir: "dist",
    emptyOutDir: true,
    // The release leaves the maps out, so the code must not point at them.
    sourcemap: "hidden",
    target: "es2022",
    rollupOptions: {
      output: {
        entryFileNames: "assets/[name]-[hash].js",
        chunkFileNames: "assets/[name]-[hash].js",
        assetFileNames: "assets/[name]-[hash][extname]",
      },
    },
  },
});
