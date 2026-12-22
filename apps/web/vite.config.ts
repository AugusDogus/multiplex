import { fileURLToPath, URL } from "node:url";
import tailwindcss from "@tailwindcss/vite";
import react from "@vitejs/plugin-react";
import { defineConfig } from "vite";

// Static SPA: no proxy and no server routes. Every request goes from the browser to Plex.
export default defineConfig({
  plugins: [tailwindcss(), react()],
  resolve: {
    alias: {
      "~": fileURLToPath(new URL("./src", import.meta.url)),
    },
  },
  // hls.js (~580 kB) is its own lazily loaded chunk, fetched only when HLS playback starts.
  build: { target: "es2023", sourcemap: true, chunkSizeWarningLimit: 600 },
});
