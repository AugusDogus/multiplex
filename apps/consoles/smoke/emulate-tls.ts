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

/** Every request with the time, and again if its answer is late, refused or no longer wanted. */
async function logged(request: Request, answer: () => Promise<Response | undefined>) {
  const { pathname, search } = new URL(request.url);
  const what = `${request.method} ${pathname}${search.slice(0, 60)}`;
  const say = (how: string) => console.log(new Date().toISOString().slice(11, 23), how, what);
  const began = performance.now();
  say("asked");
  request.signal.addEventListener("abort", () => say("hung up on"));
  const response = await answer();
  const ms = Math.round(performance.now() - began);
  const status = response?.status ?? 101;
  if (ms > 100 || status >= 400) say(`${status} after ${ms} ms for`);
  return response;
}

// With more clips than the emulator's own four, they are one long title or
// channel of continuous video, as a real transcode is.
const long = clips.length > 4;
const totalMs = clips.length * 2000;

/** The emulator's playlist, for all the clips. Live segments are numbered by the clock. */
function longPlaylist(text: string, offset: number) {
  if (!text.includes("#EXT-X-ENDLIST"))
    return text.replaceAll(
      /#EXT-X-DISCONTINUITY\n(?=(?:#.*\n)*\/video\/segments\/(\d+))/g,
      (line, n) => (Number(n) % clips.length === 0 ? line : ""),
    );
  const lines = ["#EXTM3U", "#EXT-X-VERSION:6", "#EXT-X-TARGETDURATION:2"];
  const first = Math.floor(offset / 2);
  lines.push(`#EXT-X-MEDIA-SEQUENCE:${first}`);
  if (offset % 2) lines.push(`#EXT-X-START:TIME-OFFSET=${offset % 2},PRECISE=YES`);
  for (let i = first; i < clips.length; i++)
    lines.push("#EXTINF:2.000,", `/video/segments/${i}.ts`);
  return [...lines, "#EXT-X-ENDLIST", ""].join("\n");
}

/** Answers of the emulator, whose title lasts two minutes, for a long one. */
async function lengthened(
  request: Request,
  answer: (request: Request) => Promise<Response | undefined>,
) {
  const url = new URL(request.url);
  const offset = Number(url.searchParams.get("offset") ?? 0);
  if (offset >= 120) url.searchParams.set("offset", "0");
  const response = await answer(offset >= 120 ? new Request(url, request) : request);
  if (response === undefined) return response;
  const type = response.headers.get("Content-Type") ?? "";
  const playlist = type.includes("mpegurl");
  if (!response.ok || !(playlist || type.includes("json"))) return response;
  const text = await response.text();
  const body = playlist
    ? longPlaylist(text, offset)
    : text
        .replaceAll('"duration":120000', `"duration":${totalMs}`)
        .replaceAll('Offset":100000', `Offset":${totalMs - 20000}`)
        .replaceAll('Offset":120000', `Offset":${totalMs}`);
  return new Response(body, { status: response.status, headers: { "Content-Type": type } });
}

/** Every second piece of a video from now on, this often, stops half way the first time it is asked for. */
let silences = 0;
const silenced = new Set<string>();
async function halfOf(response: Response) {
  const whole = new Uint8Array(await response.arrayBuffer());
  const half = whole.slice(0, whole.length / 2);
  return new Response(new ReadableStream({ start: (stream) => stream.enqueue(half) }), {
    headers: { "Content-Type": "video/mp2t" },
  });
}
function fallsSilent(pathname: string) {
  const piece = /^\/video\/segments\/(\d+)\.ts$/.exec(pathname)?.[1];
  if (piece === undefined || silences === 0 || Number(piece) % 2 === 1 || silenced.has(piece))
    return false;
  silences -= 1;
  silenced.add(piece);
  return true;
}

async function replaced(url: URL) {
  if (url.pathname === "/smoke/silence") {
    silences = Number(url.searchParams.get("pieces"));
    return new Response(null, { status: 204 });
  }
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
      // Longer than any console waits: a silent connection stays open.
      idleTimeout: 60,
      tls: { cert: Bun.file(cert), key: Bun.file(key) },
      async fetch(request, server) {
        const answer = async (asked: Request) => fetch?.call(server, asked, server);
        const upgrade = request.headers.has("upgrade");
        const { pathname } = new URL(request.url);
        return logged(request, async () => {
          const response =
            (await replaced(new URL(request.url))) ??
            (await (long && !upgrade ? lengthened(request, answer) : answer(request)));
          return response?.ok && fallsSilent(pathname) ? halfOf(response) : response;
        });
      },
    });
  },
});
console.log(`Multiplex emulator listening on ${startEmulator(Number(port)).url}`);
