/**
 * The emulator, made slow, large or absent on request, for test_journeys.c.
 *
 * POST /journey on the control port takes any of:
 *   delayMs      how long every answer takes
 *   away         true closes the server, false opens it again on the same port
 *   moved        true closes the server and opens it on another port
 *   offline      true closes plex.tv, which has a port of its own, false opens it
 *   failing      true answers every request to the server with a 500
 *   revoke       true refuses every token seen so far
 *   serverless   true tells every managed profile that it has no server
 *   alone        true lists only one profile
 *   movies       how many movies library 1 holds
 *   broken       true refuses every segment of a video or a song
 *   fixed        true refuses to change the tracks of a title
 *   holdMs       how long the next segment takes, and only that one
 *   silent       true never answers the next segment, on that connection
 *   place        where in the long track the viewer stopped listening earlier, in ms
 *   title        what its first movie is called, in place of "First Light"
 */
import { startEmulator } from "../../../packages/emulate/src/index";

type Settings = {
  delayMs?: number;
  movies?: number;
  away?: boolean;
  moved?: boolean;
  offline?: boolean;
  failing?: boolean;
  revoke?: boolean;
  serverless?: boolean;
  alone?: boolean;
  broken?: boolean;
  silent?: boolean;
  fixed?: boolean;
  holdMs?: number;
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
    if (
      (name === "delayMs" || name === "movies" || name === "place" || name === "holdMs") &&
      typeof value === "number"
    )
      parsed[name] = value;
    else if (
      (name === "away" ||
        name === "moved" ||
        name === "offline" ||
        name === "failing" ||
        name === "revoke" ||
        name === "serverless" ||
        name === "alone" ||
        name === "broken" ||
        name === "silent" ||
        name === "fixed") &&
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
const state = {
  delayMs: 0,
  movies: 0,
  title: "",
  broken: false,
  failing: false,
  serverless: false,
  alone: false,
  silent: false,
  fixed: false,
  holdMs: 0,
};
const seen = new Set<string>();
/** The tokens handed out to profiles that do not run their Home. */
const managed = new Set<string>();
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

/** Where plex.tv says the servers are: the one under test, and one that never fails. */
function placed(value: unknown): unknown {
  if (!Array.isArray(value)) return value;
  return value.map((entry: unknown) =>
    typeof entry === "object" && entry !== null
      ? {
          ...entry,
          connections: [
            {
              uri: `http://127.0.0.1:${field(entry, "name") === "Multiplex Local" ? serverPort : other.port}`,
            },
          ],
        }
      : entry,
  );
}

async function answer(req: Request) {
  const url = new URL(req.url);
  const token = req.headers.get("X-Plex-Token") ?? url.searchParams.get("X-Plex-Token") ?? "";
  requests += 1;
  if (state.delayMs > 0) await Bun.sleep(state.delayMs);
  if (token !== "") seen.add(token);
  if (revoked.has(token)) return Response.json({ error: "Revoked" }, { status: 401 });
  if (state.holdMs > 0 && url.pathname.endsWith(".ts")) {
    const ms = state.holdMs;
    state.holdMs = 0;
    await Bun.sleep(ms);
  }
  if (state.silent && url.pathname.endsWith(".ts")) {
    state.silent = false;
    await Bun.sleep(60_000);
  }
  if (state.broken && url.pathname.endsWith(".ts"))
    return Response.json({ error: "Broken" }, { status: 500 });
  if (state.fixed && url.pathname.startsWith("/library/parts/"))
    return Response.json({ error: "Fixed" }, { status: 500 });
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
  if (url.pathname.endsWith("/switch") && reply.ok) {
    const profile: unknown = await reply.clone().json();
    if (typeof profile === "object" && profile !== null && field(profile, "admin") === false)
      managed.add(String(field(profile, "authToken")));
  }
  if (state.alone && url.pathname === "/api/v2/home/users" && reply.ok) {
    const home: unknown = await reply.json();
    const users = typeof home === "object" && home !== null && field(home, "users");
    return Response.json({ users: Array.isArray(users) ? users.slice(0, 1) : [] });
  }
  if (state.title !== "" && reply.headers.get("content-type")?.includes("json"))
    return Response.json(renamed(await reply.json()), { status: reply.status });
  return new Response(await reply.arrayBuffer(), { status: reply.status, headers: reply.headers });
}

const listen = (port: number, fetch: (req: Request) => Promise<Response>) =>
  Bun.serve({ hostname: "127.0.0.1", port, idleTimeout: 120, fetch });
const open = (port: number) =>
  listen(port, async (req) =>
    state.failing ? Response.json({ error: "Starting" }, { status: 500 }) : answer(req),
  );
let server: ReturnType<typeof open> | undefined = open(Number(process.argv[2] ?? 0));
let serverPort = server.port ?? 0;
const other = listen(0, async (req) =>
  new URL(req.url).pathname === "/identity"
    ? Response.json({
        MediaContainer: { machineIdentifier: "multiplex-archive-pms", version: "1.40.0" },
      })
    : answer(req),
);
const openPlex = (port: number) =>
  listen(port, async (req) => {
    const reply = await answer(req);
    if (new URL(req.url).pathname !== "/api/v2/resources" || !reply.ok) return reply;
    const none = state.serverless && managed.has(req.headers.get("X-Plex-Token") ?? "");
    return Response.json(none ? [] : placed(await reply.json()));
  });
let plex: ReturnType<typeof openPlex> | undefined = openPlex(0);
const plexPort = plex.port ?? 0;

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
      state.silent = ask.silent ?? state.silent;
      state.fixed = ask.fixed ?? state.fixed;
      state.holdMs = ask.holdMs ?? state.holdMs;
      if (ask.place !== undefined) {
        const q = `ratingKey=409&state=stopped&time=${ask.place}&duration=5400000`;
        for (const token of seen)
          await fetch(`${emulator.url}/:/timeline?${q}`, { headers: { "X-Plex-Token": token } });
      }
      if (ask.revoke === true) for (const token of seen) revoked.add(token);
      state.failing = ask.failing ?? state.failing;
      state.serverless = ask.serverless ?? state.serverless;
      state.alone = ask.alone ?? state.alone;
      if (ask.away === true || ask.moved === true) {
        await server?.stop(true);
        server = undefined;
      }
      if (ask.moved === true) {
        server = open(0);
        serverPort = server.port ?? 0;
      }
      if (ask.offline === true) {
        await plex?.stop(true);
        plex = undefined;
      }
      if (ask.offline === false) plex ??= openPlex(plexPort);
      if (ask.away === false) server ??= open(serverPort);
    }
    return Response.json({ requests });
  },
});
console.log(`PORTS ${serverPort} ${control.port} ${emulator.port} ${plexPort}`);
