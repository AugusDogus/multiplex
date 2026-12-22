// Serves @multiplex/emulate over HTTPS and WSS for the Flycast smoke test.
// Usage: bun emulate-tls.ts <cert.pem> <key.pem> <artwork directory>
import { join } from "node:path";
import { startEmulator } from "../../../../packages/emulate/src/index";

const [cert = "", key = "", artwork = ""] = process.argv.slice(2);
const serve = Bun.serve;

// The emulator only listens in cleartext, and builds its resource and room URLs
// from the request scheme, so terminating TLS in front of it would advertise
// http. Adding the certificate to its own listener keeps both correct.
Object.assign(Bun, {
  serve(options: Bun.Serve.FetchOrRoutesWithWebSocket<{ userId: number }, never>) {
    const { fetch } = options;
    return serve({
      ...options,
      tls: { cert: Bun.file(cert), key: Bun.file(key) },
      async fetch(request, server) {
        // It answers artwork with SVG, but a Plex server sends JPEG.
        const url = new URL(request.url);
        if (url.pathname === "/photo/:/transcode") {
          const size = `${url.searchParams.get("width")}x${url.searchParams.get("height")}`;
          const jpeg = Bun.file(join(artwork, `art-${size}.jpg`));
          if (/^\d+x\d+$/.test(size) && (await jpeg.exists())) return new Response(jpeg);
        }
        return fetch?.call(server, request, server);
      },
    });
  },
});
console.log(`Multiplex emulator listening on ${startEmulator().url}`);
