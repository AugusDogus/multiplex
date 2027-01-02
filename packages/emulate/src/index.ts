import { Result, Schema as S } from "effect";
import { serverActivity } from "./activity";
import { archiveIdentifier, ArchiveToken, auth, resources } from "./auth";
import type { EmulateFixture } from "./catalog";
import { type Films, readFilms } from "./films";
import { isPiece, library, machineIdentifier, songFile, streams } from "./media";
import { partFiles } from "./partFiles";
import { rooms } from "./rooms";

export type { EmulateFixture } from "./catalog";

export {
  FaultProfile,
  type FaultProxy,
  type FaultProxyOptions,
  type FaultProxyStats,
  InvalidFaultProfile,
  startFaultProxy,
} from "./faultProxy";

export const defaultPort = 32401;
const cors = {
  "Access-Control-Allow-Origin": "*",
  "Access-Control-Allow-Methods": "GET, HEAD, POST, PUT, DELETE, OPTIONS",
  "Access-Control-Allow-Headers":
    "Content-Type, Accept, Authorization, Range, X-Plex-Token, X-Plex-Client-Identifier, X-Plex-Product, X-Plex-Version, X-Plex-Platform, X-Plex-Platform-Version, X-Plex-Device, X-Plex-Device-Name, X-Plex-Session-Identifier, X-Plex-Provides, X-Plex-Language, X-Plex-Container-Start, X-Plex-Container-Size, X-Plex-Features, X-Plex-Model",
  "Access-Control-Expose-Headers": "Content-Length, Content-Range, Accept-Ranges",
};
const Fault = S.Struct({
  latencyMs: S.optionalKey(S.Int.check(S.isBetween({ minimum: 0, maximum: 10000 }))),
  dropNext: S.optionalKey(S.Int.check(S.isGreaterThanOrEqualTo(0))),
  staleResources: S.optionalKey(S.Boolean),
  /** Sends every file of the library in pieces, with this long between them. */
  pieceMs: S.optionalKey(S.Int.check(S.isBetween({ minimum: 1, maximum: 10000 }))),
});
/** Which song's file is replaced, by its address, and how long the new one is. */
const Replace = S.Struct({
  key: S.String,
  bytes: S.optionalKey(S.Int.check(S.isBetween({ minimum: 1, maximum: 10_000_000 }))),
});
const parseReplace = S.decodeUnknownResult(S.fromJsonString(Replace), {
  onExcessProperty: "error",
});
const parseFault = S.decodeUnknownResult(S.fromJsonString(Fault), { onExcessProperty: "error" });
export const Status = S.Struct({
  machineIdentifier: S.String,
  rooms: S.Int,
  clients: S.Int,
  activeTranscodes: S.Int,
  fault: Fault,
});

/** On the shared server. Its owner, who has the number 1 there, is nobody who signs in here. */
const sharedId = (id: number) => 1000 + id;

export interface EmulatorOptions {
  readonly fixture?: EmulateFixture;
  /** A folder of films to show in place of the made-up movies: see the README. */
  readonly films?: string;
  /** Adds a Guest to each Plex Home, a profile without a server: see the README. */
  readonly guest?: boolean;
}

export function startEmulator(port = defaultPort, options?: EmulatorOptions) {
  const fixture: EmulateFixture =
    options?.fixture ?? (process.env["MPX_EMULATE_FIXTURE"] === "stress" ? "stress" : "default");
  const folder = options?.films ?? process.env["MPX_EMULATE_FILMS"];
  const films: Films | undefined = folder ? readFilms(folder) : undefined;
  const hasGuest = options?.guest ?? process.env["MPX_EMULATE_GUEST"] === "1";
  let session = auth(fixture, films, hasGuest);
  const transcodes = new Set<string>();
  /** A server calls its owner 1. */
  const localId = (id: number) => (session.isOwner(id) ? 1 : id);
  const newActivity = () => serverActivity(fixture, films, (stream) => transcodes.has(stream));
  let activity = newActivity();
  let catalog = library(fixture, films, activity, localId);
  /** The shared server has the same titles, and what was watched there is its own. */
  const newArchive = () => {
    const own = newActivity();
    const titles = library(fixture, films, own, sharedId);
    return (req: Request, url: URL, id: number) =>
      own.route(req, url, sharedId(id)) ?? titles(req, url, id);
  };
  let archive = newArchive();
  const watch = rooms();
  const decided = new Set<string>();
  const files = partFiles();
  let fault: typeof Fault.Type = {};
  function drop() {
    if (!fault.dropNext) return false;
    fault = { ...fault, dropNext: fault.dropNext - 1 };
    return true;
  }
  async function route(req: Request, url: URL, sent: string) {
    const { token, machineIdentifier: asked } = ArchiveToken.resolve(sent, fixture);
    const path = url.pathname;
    if (req.method === "OPTIONS") return new Response(null, { status: 204 });
    if (req.method === "POST" && path === "/emulate/reset") {
      session = auth(fixture, films, hasGuest);
      activity = newActivity();
      catalog = library(fixture, films, activity, localId);
      archive = newArchive();
      transcodes.clear();
      decided.clear();
      watch.reset();
      files.reset();
      fault = {};
      return Response.json({ reset: true });
    }
    if (req.method === "POST" && path === "/emulate/replace") {
      const parsed = parseReplace(await req.text());
      if (Result.isFailure(parsed))
        return Response.json({ error: "Invalid replacement" }, { status: 400 });
      const { key, bytes } = parsed.success;
      const song = songFile(key);
      if (!song) return Response.json({ error: "No song has this file" }, { status: 404 });
      return Response.json({ version: files.replace(song.part, bytes) });
    }
    if (req.method === "POST" && path === "/emulate/watching")
      return activity.pretend(await req.text());
    if (req.method === "POST" && path === "/emulate/fault") {
      const parsed = parseFault(await req.text());
      if (Result.isFailure(parsed))
        return Response.json({ error: "Invalid fault settings" }, { status: 400 });
      fault = parsed.success;
      return Response.json(fault);
    }
    if (req.method === "GET" && path === "/emulate/status")
      return Response.json({
        machineIdentifier,
        rooms: watch.all.size,
        activeTranscodes: transcodes.size,
        clients: Array.from(watch.all.values()).reduce((n, r) => n + r.peers.size, 0),
        fault,
      });
    if (drop()) return Response.json({ error: "Simulated drop" }, { status: 503 });
    if (fault.latencyMs) await Bun.sleep(fault.latencyMs);
    const pin = session.pin(req, path);
    if (pin) return pin;
    const read = req.method === "GET" || req.method === "HEAD";
    if (read) {
      if (path === "/identity") {
        const idForToken =
          fixture === "stress" && token === "stress-offline-nas" ? "multiplex-offline-nas" : asked;
        return Response.json({
          MediaContainer: { machineIdentifier: idForToken, size: 0, version: "1.40.0" },
        });
      }
      if (fixture === "stress" && token === "stress-offline-nas")
        return Response.json({ error: "Simulated unreachable stress server" }, { status: 503 });
      const media = await streams(
        url,
        req.method === "GET" ? { transcodes, decided } : undefined,
        req.headers.get("range"),
        films,
        req.headers.get("X-Plex-Client-Profile-Extra") ?? undefined,
      );
      if (media) return media;
    }
    const id = session.tokens.get(token);
    if (!id) return Response.json({ error: "Supply an approved X-Plex-Token" }, { status: 401 });
    const song = read ? songFile(path) : undefined;
    if (song)
      return files.answer(song.file, {
        part: song.part,
        account: id,
        range: req.headers.get("range"),
        ...(fault.pieceMs === undefined ? {} : { pieceMs: fault.pieceMs }),
      });
    if (path === "/:/timeline" && url.searchParams.get("state") === "stopped")
      await files.cutOff(id);
    if (read && path === "/api/v2/resources")
      return Response.json(
        session.isGuest(id) ? [] : resources(url, token, fault.staleResources ?? false, fixture),
      );
    return (
      (await session.account(req, url, id, token)) ??
      (asked === archiveIdentifier
        ? archive(req, url, id)
        : (activity.route(req, url, localId(id)) ?? catalog(req, url, id))) ??
      (await watch.route(req, url, id)) ??
      Response.json({ error: "Unknown path" }, { status: 404 })
    );
  }
  const server = Bun.serve<{ userId: number }>({
    hostname: "127.0.0.1",
    port,
    maxRequestBodySize: 65536,
    async fetch(req, listener) {
      const url = new URL(req.url);
      const token = req.headers.get("X-Plex-Token") ?? url.searchParams.get("X-Plex-Token") ?? "";
      if (url.pathname === "/ws") {
        const userId = session.tokens.get(token);
        if (userId !== undefined && listener.upgrade(req, { data: { userId } })) return;
      }
      const response = await route(req, url, token);
      // A real server leaves them out for a piece of a stream that it has forgotten, so that a
      // browser reports a lost network and no 404.
      const isHidden = response.status === 404 && isPiece(url.pathname);
      if (!isHidden)
        for (const [name, value] of Object.entries(cors)) response.headers.set(name, value);
      return response;
    },
    websocket: {
      maxPayloadLength: 65536,
      async message(ws, raw) {
        if (drop()) return;
        if (fault.latencyMs) await Bun.sleep(fault.latencyMs);
        watch.message(ws, raw.toString());
      },
      close: watch.close,
    },
  });
  const timer = setInterval(() => {
    for (const room of watch.all.values()) room.tick();
  }, 1000);
  return {
    url: server.url,
    port: server.port,
    stop() {
      clearInterval(timer);
      transcodes.clear();
      decided.clear();
      watch.reset();
      return server.stop(true);
    },
  };
}
