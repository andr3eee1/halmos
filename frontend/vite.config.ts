import { fileURLToPath } from "node:url";

import tailwindcss from "@tailwindcss/vite";
import react from "@vitejs/plugin-react";
import { defineConfig } from "vitest/config";

// Content-hashed bundles land in dist/assets/, which nginx serves as
// immutable. `npm run dev` proxies the API to a locally running stack.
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
      "/api": { target: "https://localhost", secure: false },
      "/ws": { target: "wss://localhost", ws: true, secure: false },
    },
  },
  test: {
    include: ["src/**/*.test.ts"],
  },
});
