import { Result, Schema as S } from "effect";
import { auth, resources, user } from "./auth";
import { library, machineIdentifier, streams } from "./media";
import { rooms } from "./rooms";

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
});
const parseFault = S.decodeUnknownResult(S.fromJsonString(Fault), { onExcessProperty: "error" });
export const Status = S.Struct({
  machineIdentifier: S.String,
  rooms: S.Int,
  clients: S.Int,
  fault: Fault,
});

export function startEmulator(port = defaultPort) {
  let session = auth();
  const watch = rooms();
  let fault: typeof Fault.Type = {};
  function drop() {
    if (!fault.dropNext) return false;
    fault = { ...fault, dropNext: fault.dropNext - 1 };
    return true;
  }
  async function route(req: Request, url: URL, token: string) {
    const path = url.pathname;
    if (req.method === "OPTIONS") return new Response(null, { status: 204 });
    if (req.method === "POST" && path === "/emulate/reset") {
      session = auth();
      watch.reset();
      fault = {};
      return Response.json({ reset: true });
    }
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
        clients: Array.from(watch.all.values()).reduce((n, r) => n + r.peers.size, 0),
        fault,
      });
    if (drop()) return Response.json({ error: "Simulated drop" }, { status: 503 });
    if (fault.latencyMs) await Bun.sleep(fault.latencyMs);
    const pin = session.pin(req, path);
    if (pin) return pin;
    const read = req.method === "GET" || req.method === "HEAD";
    if (read) {
      if (path === "/identity")
        return Response.json({ MediaContainer: { machineIdentifier, size: 0, version: "1.40.0" } });
      const media = await streams(url);
      if (media) return media;
    }
    const id = session.tokens.get(token);
    if (!id) return Response.json({ error: "Supply an approved X-Plex-Token" }, { status: 401 });
    if (read) {
      if (path === "/api/v2/user") return Response.json(user(id, token));
      if (path === "/api/v2/resources")
        return Response.json(resources(url, token, fault.staleResources ?? false));
      const response = library(url);
      if (response) return response;
    }
    return (
      (await watch.route(req, url, id)) ?? Response.json({ error: "Unknown path" }, { status: 404 })
    );
  }
  const server = Bun.serve<{ userId: number | undefined }>({
    hostname: "127.0.0.1",
    port,
    maxRequestBodySize: 65536,
    async fetch(req, listener) {
      const url = new URL(req.url);
      const token = req.headers.get("X-Plex-Token") ?? url.searchParams.get("X-Plex-Token") ?? "";
      if (
        url.pathname === "/ws" &&
        (!token || session.tokens.has(token)) &&
        listener.upgrade(req, { data: { userId: session.tokens.get(token) } })
      )
        return;
      const response = await route(req, url, token);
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
      watch.reset();
      return server.stop(true);
    },
  };
}
