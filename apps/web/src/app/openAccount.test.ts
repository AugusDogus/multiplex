import { afterEach, beforeEach, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect, Schema as S } from "effect";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient, type WebClient } from "../client/index";
import { openAccount } from "./openAccount";
import { Route } from "./router";

/** How a server behaves: as it should, or answering each request with this status, or not at all. */
type Mode = "Up" | "Hangs" | number;
type Relay = {
  mode: Mode;
  delayMs: number;
  /** Refuses each request with an access token this one does not know; it says who it is to anybody. */
  knows: (accessToken: string | null) => boolean;
  stop: () => void;
  readonly url: URL;
};

let emulator: ReturnType<typeof startEmulator>;
let plex: Relay;
let haus: Relay;
let cabin: Relay;
let client: WebClient;
let token: string;
/** The access token of each server that plex.tv hands out, given how often it was asked before. */
let accessToken: (asked: number) => string;

/** Stands in front of the emulator as one of several machines, each with a will of its own. */
function relay(edit: (path: string, body: string) => string): Relay {
  const state: Pick<Relay, "mode" | "delayMs" | "knows"> = {
    mode: "Up",
    delayMs: 0,
    knows: () => true,
  };
  const server = Bun.serve({
    port: 0,
    hostname: "127.0.0.1",
    async fetch(req): Promise<Response> {
      if (state.mode === "Hangs") await Bun.sleep(2_000);
      if (state.delayMs > 0) await Bun.sleep(state.delayMs);
      if (typeof state.mode === "number") return new Response("no", { status: state.mode });
      const url = new URL(req.url);
      const headers = new Headers(req.headers);
      if (url.pathname !== "/identity" && !state.knows(headers.get("X-Plex-Token")))
        return new Response("no", { status: 401 });
      // The emulator itself only knows the account's token.
      if (token !== "" && headers.has("X-Plex-Token")) headers.set("X-Plex-Token", token);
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
  token = "";
  accessToken = () => "access";
  let asked = 0;
  haus = relay((_, body) => body);
  // Another machine with other titles under the same numbers.
  cabin = relay((_, body) =>
    body.replaceAll("multiplex-local-pms", "cabin").replaceAll("Afterglow", "Low Tide"),
  );
  plex = relay((path, body) => {
    if (path !== "/api/v2/resources") return body;
    const [mine] = S.decodeUnknownSync(Resources)(body);
    const access = accessToken(asked++);
    const at = (name: string, id: string, { port, origin }: URL, owned: boolean) => ({
      ...mine,
      accessToken: access,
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

/** The server and title a link opens for this account, which used Haus last. */
const titleAt = async (link: string) => {
  const route = Route.parse(`https://multiplex.gg${link}`);
  const opened = await openAccount(client, token, {
    preferred: Route.server(route),
    otherwise: "multiplex-local-pms",
  });
  if (opened.kind !== "Opened" || route?.kind !== "Item") return undefined;
  const { server } = opened.value.ready.catalog;
  const { title } = await Effect.runPromise(client.details(server, route.ratingKey));
  return [server.name, title];
};

test("a link opens its title on the server it names, not the same number on the last one", async () => {
  expect(await titleAt("/item/102?server=cabin")).toEqual(["Cabin", "Low Tide"]);
  expect(await titleAt("/item/102?server=multiplex-local-pms")).toEqual(["Haus", "Afterglow"]);
  // An old link means the server used last, as before.
  expect(await titleAt("/item/102")).toEqual(["Haus", "Afterglow"]);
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

test("only a 401 from plex.tv gives the sign-in up", async () => {
  plex.mode = 401;
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  // Whatever the server says of it.
  haus.knows = () => false;
  expect(await openAccount(client, token, both)).toMatchObject({ kind: "Rejected" });
  plex.mode = 403;
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Failed",
    failure: { why: "PlexError" },
  });
});

test("a server that refuses its access token opens with the new one that plex.tv has", async () => {
  accessToken = (asked) => (asked === 0 ? "old" : "new");
  haus.knows = (access) => access === "new";
  expect(await openAccount(client, token, both)).toMatchObject({
    kind: "Opened",
    value: { ready: { catalog: { server: { name: "Haus", accessToken: "new" } } } },
  });
});

test("a server that goes on refusing keeps the sign-in, and says so", async () => {
  haus.knows = () => false;
  expect(await openAccount(client, token, both)).toEqual({
    kind: "Failed",
    failure: {
      why: "Refused",
      server: { machineIdentifier: "multiplex-local-pms", name: "Haus" },
      servers: haveServers(false, true),
    },
  });
});

test("a server that refuses while plex.tv does not answer is plex.tv's to explain", async () => {
  haus.knows = () => {
    // It answered once, with where the server is.
    plex.mode = 502;
    return false;
  };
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
