import { fileURLToPath } from "node:url";

import tailwindcss from "@tailwindcss/vite";
import react from "@vitejs/plugin-react";
import { defineConfig } from "vitest/config";

// `npm run dev` proxies the API to a locally running stack, by default the
// one from docker/docker-compose.dev.yml. Override with HALMOS_STACK.
const stack = process.env.HALMOS_STACK ?? "https://localhost:8443";

// The API refuses state-changing requests from a foreign Origin, and the
// WebSocket wants its Origin to match the Host. Proxied requests therefore
// present the stack's own origin and host.
const toStack = (target: string) => ({
  target,
  changeOrigin: true,
  secure: false,
  ws: target.startsWith("wss:"),
  headers: { origin: `https://${new URL(stack).hostname}` },
});

// Content-hashed bundles land in dist/assets/, which nginx serves as
// immutable.
export default defineConfig({
  plugins: [react(), tailwindcss()],
  resolve: {
    alias: { "@": fileURLToPath(new URL("./src", import.meta.url)) },
  },
  build: {
    outDir: "dist",
    assetsDir: "assets",
    sourcemap: false,
  },
  server: {
    proxy: {
      "/api": toStack(stack),
      "/ws": toStack(stack.replace(/^https:/, "wss:")),
    },
  },
  test: {
    include: ["src/**/*.test.ts"],
  },
});
