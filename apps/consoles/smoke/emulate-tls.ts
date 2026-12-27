// Serves @multiplex/emulate over HTTPS and WSS for the console smoke tests.
// Usage: bun emulate-tls.ts <cert.pem> <key.pem> <directory> <port> <address>
// The directory holds art-<w>x<h>.jpg and, optionally, clip<n>.ts to play
// instead of the emulator's small test clips.
import { join } from "node:path";
import { startEmulator } from "../../../packages/emulate/src/index";

const [cert = "", key = "", directory = "", port = "", hostname = ""] = process.argv.slice(2);
const serve = Bun.serve;
const clips = Array.from(new Bun.Glob("clip*.ts").scanSync(directory))
  .toSorted()
  .map((name) => Bun.file(join(directory, name)));

async function replaced(url: URL) {
  // It answers artwork with PNG, but a Plex server sends JPEG.
  if (url.pathname === "/photo/:/transcode") {
    const size = `${url.searchParams.get("width")}x${url.searchParams.get("height")}`;
    const jpeg = Bun.file(join(directory, `art-${size}.jpg`));
    if (/^\d+x\d+$/.test(size) && (await jpeg.exists())) return new Response(jpeg);
    console.log(`No JPEG of ${size}`);
  }
  const segment = /^\/video\/segments\/(\d+)\.ts$/.exec(url.pathname)?.[1];
  const clip = clips[Number(segment) % clips.length];
  return segment !== undefined && clip !== undefined ? new Response(clip) : undefined;
}

// The emulator only listens in cleartext, and builds its resource and room URLs
// from the request scheme, so terminating TLS in front of it would advertise
// http. Adding the certificate to its own listener keeps both correct.
Object.assign(Bun, {
  serve(options: Bun.Serve.FetchOrRoutesWithWebSocket<{ userId: number }, never>) {
    const { fetch } = options;
    return serve({
      ...options,
      hostname,
      tls: { cert: Bun.file(cert), key: Bun.file(key) },
      async fetch(request, server) {
        return (await replaced(new URL(request.url))) ?? fetch?.call(server, request, server);
      },
    });
  },
});
console.log(`Multiplex emulator listening on ${startEmulator(Number(port)).url}`);
