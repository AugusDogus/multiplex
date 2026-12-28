import { fileURLToPath, URL } from "node:url";
import tailwindcss from "@tailwindcss/vite";
import react from "@vitejs/plugin-react";
import { defineConfig, type Plugin } from "vite";
import { emulatorMark } from "./securityHeaders";

/** Names the HLS engine's file in the page, for `preloadEngine` to download early. */
const hlsEngineUrl = (): Plugin => ({
  name: "multiplex-hls-engine-url",
  transformIndexHtml: {
    order: "post",
    handler: (_html, { bundle }) =>
      Object.values(bundle ?? {}).flatMap((file) =>
        file.type === "chunk" && file.name === "hls"
          ? [{ tag: "meta", attrs: { name: "mpx-hls-engine", content: `/${file.fileName}` } }]
          : [],
      ),
  },
});

/** Says in the page that this build may talk to the local emulator, which `serve.ts` then allows. */
const markEmulatorBuild = (): Plugin => {
  let marked = false;
  return {
    name: "multiplex-emulator-build",
    configResolved: ({ env }) => {
      marked = env["VITE_MPX_EMULATOR"] === "1";
    },
    transformIndexHtml: (html) =>
      marked ? html.replace("</head>", `  ${emulatorMark} content="1" />\n  </head>`) : html,
  };
};

// Static SPA: no proxy and no server routes. Every request goes from the browser to Plex.
export default defineConfig({
  plugins: [tailwindcss(), react(), hlsEngineUrl(), markEmulatorBuild()],
  resolve: {
    alias: {
      "~": fileURLToPath(new URL("./src", import.meta.url)),
    },
  },
  // hls.js (~580 kB) is its own chunk, fetched when a title is opened or played.
  build: { target: "es2023", sourcemap: true, chunkSizeWarningLimit: 600 },
});
