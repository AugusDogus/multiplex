/**
 * The emulator, made slow, large or absent on request, for test_journeys.c.
 *
 * POST /journey on the control port takes any of:
 *   delayMs      how long every answer takes
 *   away         true closes the server, false opens it again on the same port
 *   revoke       true refuses every token seen so far
 *   movies       how many movies library 1 holds
 *   broken       true refuses every segment of a video or a song
 *   place        where in the long track the viewer stopped listening earlier, in ms
 *   title        what its first movie is called, in place of "First Light"
 */
import { startEmulator } from "../../../packages/emulate/src/index";

type Settings = {
  delayMs?: number;
  movies?: number;
  away?: boolean;
  revoke?: boolean;
  broken?: boolean;
  title?: string;
  place?: number;
};
const field = (ask: object, name: string): unknown => Reflect.get(ask, name);
/** Only what test_journeys.c sends; anything else is a mistake in the test. */
function settings(ask: unknown): Settings {
  if (typeof ask !== "object" || ask === null) throw new Error("Send a JSON object of settings.");
  const parsed: Settings = {};
  for (const name of Object.keys(ask)) {
    const value = field(ask, name);
    if ((name === "delayMs" || name === "movies" || name === "place") && typeof value === "number")
      parsed[name] = value;
    else if (
      (name === "away" || name === "revoke" || name === "broken") &&
      typeof value === "boolean"
    )
      parsed[name] = value;
    else if (name === "title" && typeof value === "string") parsed[name] = value;
    else throw new Error(`Unknown setting "${name}".`);
  }
  return parsed;
}
/** The emulator's DVRs, whatever they hold. */
function dvrs(reply: unknown): readonly unknown[] {
  const container = typeof reply === "object" && reply !== null && field(reply, "MediaContainer");
  const list = typeof container === "object" && container !== null && field(container, "Dvr");
  return Array.isArray(list) ? list : [];
}

const emulator = startEmulator(0);
const state = { delayMs: 0, movies: 0, title: "", broken: false };
const seen = new Set<string>();
const revoked = new Set<string>();
let requests = 0;

const second = {
  key: "2",
  uuid: "dvr2",
  lineupTitle: "Cable",
  lineup: "cable",
  epgIdentifier: "tv.plex.providers.epg.xmltv:74",
  Device: [],
};
const cable = Array.from({ length: 3 }, (_, i) => ({
  key: `cable-${i + 1}`,
  title: `Cable ${i + 1}`,
  channelVcn: `${20 + i}`,
  callSign: `CBL${i + 1}`,
}));

function movies(url: URL) {
  const start = Number(url.searchParams.get("X-Plex-Container-Start") ?? 0);
  const size = Number(url.searchParams.get("X-Plex-Container-Size") ?? 50);
  const rows = Array.from(
    { length: Math.max(0, Math.min(size, state.movies - start)) },
    (_, i) => ({
      ratingKey: String(100000 + start + i),
      type: "movie",
      title: `Movie ${String(start + i + 1).padStart(4, "0")}`,
      year: 2000,
      duration: 5_400_000,
    }),
  );
  return Response.json({
    MediaContainer: { size: rows.length, totalSize: state.movies, offset: start, Metadata: rows },
  });
}

/** The emulator's catalog is in English, so one of its movies takes the new title. */
const original = "First Light";
function renamed(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(renamed);
  if (typeof value !== "object" || value === null) return value;
  return Object.fromEntries(
    Object.entries(value).map(([name, held]: [string, unknown]) => [
      name,
      name === "title" && held === original ? state.title : renamed(held),
    ]),
  );
}
/** Finds the movie by its new title, as the emulator does others: by any part of it. */
function retitle(url: URL) {
  const query = url.searchParams.get("query");
  if (state.title === "" || url.pathname !== "/hubs/search" || query === null) return;
  if (state.title.toLowerCase().includes(query.trim().toLowerCase()))
    url.searchParams.set("query", original);
}

async function answer(req: Request) {
  const url = new URL(req.url);
  const token = req.headers.get("X-Plex-Token") ?? url.searchParams.get("X-Plex-Token") ?? "";
  requests += 1;
  if (state.delayMs > 0) await Bun.sleep(state.delayMs);
  if (token !== "") seen.add(token);
  if (revoked.has(token)) return Response.json({ error: "Revoked" }, { status: 401 });
  if (state.broken && url.pathname.endsWith(".ts"))
    return Response.json({ error: "Broken" }, { status: 500 });
  if (state.movies > 0 && url.pathname === "/library/sections/1/all") return movies(url);
  if (url.pathname === "/livetv/epg/channels" && url.searchParams.get("lineup") === "cable")
    return Response.json({ MediaContainer: { size: cable.length, Channel: cable } });
  if (url.pathname.startsWith("/livetv/dvrs/2/channels/"))
    url.pathname = "/livetv/dvrs/1/channels/301/tune";
  retitle(url);
  const target = new URL(url.pathname + url.search, emulator.url);
  const headers = new Headers(req.headers);
  headers.delete("host");
  headers.set("accept-encoding", "identity");
  const init: RequestInit = { method: req.method, headers };
  if (req.method !== "GET" && req.method !== "HEAD") init.body = await req.arrayBuffer();
  const reply = await fetch(target, init);
  if (url.pathname === "/livetv/dvrs" && reply.ok) {
    const Dvr = [...dvrs(await reply.json()), second];
    return Response.json({ MediaContainer: { size: Dvr.length, Dvr } });
  }
  if (state.title !== "" && reply.headers.get("content-type")?.includes("json"))
    return Response.json(renamed(await reply.json()), { status: reply.status });
  return new Response(await reply.arrayBuffer(), { status: reply.status, headers: reply.headers });
}

const open = (port: number) => Bun.serve({ hostname: "127.0.0.1", port, fetch: answer });
let server: ReturnType<typeof open> | undefined = open(Number(process.argv[2] ?? 0));
const port = server.port ?? 0;

const control = Bun.serve({
  hostname: "127.0.0.1",
  port: 0,
  async fetch(req) {
    if (req.method === "POST") {
      const ask = settings(await req.json());
      state.delayMs = ask.delayMs ?? state.delayMs;
      state.movies = ask.movies ?? state.movies;
      state.title = ask.title ?? state.title;
      state.broken = ask.broken ?? state.broken;
      if (ask.place !== undefined) {
        const q = `ratingKey=409&state=stopped&time=${ask.place}&duration=5400000`;
        for (const token of seen)
          await fetch(`${emulator.url}/:/timeline?${q}`, { headers: { "X-Plex-Token": token } });
      }
      if (ask.revoke === true) for (const token of seen) revoked.add(token);
      if (ask.away === true) {
        await server?.stop(true);
        server = undefined;
      }
      if (ask.away === false) server ??= open(port);
    }
    return Response.json({ requests });
  },
});
console.log(`PORTS ${port} ${control.port} ${emulator.port}`);
