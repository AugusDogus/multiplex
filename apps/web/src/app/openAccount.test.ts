import { afterEach, beforeEach, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect, Schema as S } from "effect";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient, type WebClient } from "../client/index";
import { openAccount } from "./openAccount";

/** How a server behaves: as it should, or answering each request with this status, or not at all. */
type Mode = "Up" | "Hangs" | number;
type Relay = { mode: Mode; delayMs: number; stop: () => void; readonly url: URL };

let emulator: ReturnType<typeof startEmulator>;
let plex: Relay;
let haus: Relay;
let cabin: Relay;
let client: WebClient;
let token: string;

/** Stands in front of the emulator as one of several machines, each with a will of its own. */
function relay(edit: (path: string, body: string) => string): Relay {
  const state: { mode: Mode; delayMs: number } = { mode: "Up", delayMs: 0 };
  const server = Bun.serve({
    port: 0,
    hostname: "127.0.0.1",
    async fetch(req): Promise<Response> {
      if (state.mode === "Hangs") await Bun.sleep(2_000);
      if (state.delayMs > 0) await Bun.sleep(state.delayMs);
      if (typeof state.mode === "number") return new Response("no", { status: state.mode });
      const url = new URL(req.url);
      const headers = new Headers(req.headers);
      headers.delete("host");
      headers.set("accept-encoding", "identity");
      const answer = await fetch(new URL(url.pathname + url.search, emulator.url), {
        method: req.method,
        headers,
      });
      return new Response(edit(url.pathname, await answer.text()), {
        status: answer.status,
        headers: { "Content-Type": answer.headers.get("Content-Type") ?? "text/plain" },
      });
    },
  });
  return Object.assign(state, { stop: () => void server.stop(true), url: server.url });
}

const Resources = S.fromJsonString(S.Array(S.Record(S.String, S.Json)));

beforeEach(async () => {
  emulator = startEmulator(0);
  haus = relay((_, body) => body);
  cabin = relay((_, body) => body.replaceAll("multiplex-local-pms", "cabin"));
  plex = relay((path, body) => {
    if (path !== "/api/v2/resources") return body;
    const [mine] = S.decodeUnknownSync(Resources)(body);
    const at = (name: string, id: string, { port, origin }: URL, owned: boolean) => ({
      ...mine,
      name,
      clientIdentifier: id,
      owned,
      connections: [
        {
          protocol: "http",
          address: "127.0.0.1",
          port: Number(port),
          uri: origin,
          local: true,
          relay: false,
        },
      ],
    });
    return JSON.stringify([
      at("Haus", "multiplex-local-pms", haus.url, true),
      at("Cabin", "cabin", cabin.url, false),
    ]);
  });
  const endpoints = Endpoints.emulator(plex.url.origin);
  client = createWebClient({ endpoints, identity: ClientIdentity.make("reach-test") });
  const pin = await Effect.runPromise(client.createPin());
  await fetch(new URL(`/emulate/pins/${pin.id}/approve`, emulator.url), { method: "POST" });
  token = await Effect.runPromise(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
});
afterEach(async () => {
  for (const server of [plex, haus, cabin]) server.stop();
  await emulator.stop();
});

const both = { preferred: "multiplex-local-pms" };
const haveServers = (hausUp: boolean, cabinUp: boolean) => [
  { machineIdentifier: "multiplex-local-pms", name: "Haus", reachable: hausUp },
  { machineIdentifier: "cabin", name: "Cabin", reachable: cabinUp },
];

test("a server that is off keeps the sign-in, and one that answers is only offered", async () => {
  haus.stop();
  expect(await openAccount(client, token, both)).toEqual({
    kind: "Failed",
    failure: {
      why: "Server",
      server: { machineIdentifier: "multiplex-local-pms", name: "Haus" },
      servers: haveServers(false, true),
    },
  });
  // Asked for, it opens.
  expect(await openAccount(client, token, { preferred: "cabin" })).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Cabin" } } } },
  });
});

test("a server that answers with an error keeps the sign-in, and opens once it is up", async () => {
  haus.mode = 503;
  cabin.mode = 500;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "ServerError", server: { name: "Haus" }, servers: haveServers(false, false) },
  });
  haus.mode = "Up";
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Haus" } } } },
  });
});

test("only a 401 gives the sign-in up, from the server or from plex.tv", async () => {
  // The server says who it is, and then refuses the token.
  const refusing = Bun.serve({
    port: 0,
    hostname: "127.0.0.1",
    fetch: (req) =>
      new URL(req.url).pathname === "/identity"
        ? Response.json({ MediaContainer: { machineIdentifier: "multiplex-local-pms" } })
        : new Response("no", { status: 401 }),
  });
  haus = { ...haus, url: refusing.url };
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  await refusing.stop(true);

  plex.mode = 401;
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  plex.mode = 403;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "PlexError" },
  });
});

test("a 401 from whatever sits at the server's address is not the server's", async () => {
  haus.mode = 401;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "ServerError", server: { name: "Haus" } },
  });
});

test("plex.tv answering with an error, or not at all, keeps the sign-in", async () => {
  plex.mode = 502;
  expect(await openAccount(client, token, both)).toMatchObject({ failure: { why: "PlexError" } });
  plex.stop();
  expect(await openAccount(client, token, both)).toMatchObject({ failure: { why: "Plex" } });
});

test("a slow server gets longer to answer each time", async () => {
  haus.delayMs = 2_700;
  const [first, second] = await Promise.all([
    openAccount(client, token, { ...both, tries: 0 }),
    openAccount(client, token, { ...both, tries: 1 }),
  ]);
  expect(first).toMatchObject({ kind: "Failed", failure: { why: "Server" } });
  expect(second).toMatchObject({ kind: "Opened" });
}, 15_000);
