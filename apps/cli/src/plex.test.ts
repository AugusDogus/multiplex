import { afterEach, beforeEach, expect, spyOn, test } from "bun:test";
import { ConfigProvider, Effect, Schema as S } from "effect";
import { toCli, toHttpHandler, toMcpServer } from "@multiplex/capability";
import { startEmulator } from "@multiplex/emulate";
import { capabilities } from "./index";

let server: ReturnType<typeof startEmulator>;
beforeEach(() => {
  server = startEmulator(0);
});
afterEach(async () => {
  await server.stop();
});
const registry = capabilities();
const cli = toCli(registry);
const call = (name: string, ...args: string[]) =>
  cli([name, "--emulatorOrigin", server.url.origin, ...args, "--json"]);
const post = (name: string, input: unknown) =>
  toHttpHandler(registry)(
    new Request("http://localhost/capabilities/" + name, {
      method: "POST",
      body: JSON.stringify(input),
    }),
  );

test("discovery lists only verified machines and keeps account and resource credentials private", async () => {
  const result = await call("plex.servers");
  expect(result.exitCode).toBe(0);
  expect(result.stdout).not.toContain("local-token");
  expect(S.decodeUnknownSync(S.fromJsonString(S.Json))(result.stdout)).toEqual({
    servers: [
      {
        name: "Multiplex Local",
        machineIdentifier: "multiplex-local-pms",
        owned: true,
        uri: server.url.origin,
      },
    ],
  });
  const missing = await call(
    "plex.search",
    "--query",
    "First",
    "--machineIdentifier",
    "multiplex-archive-pms",
  );
  expect(missing.exitCode).toBe(1);
  expect(missing.stdout).toContain("NoVerifiedServer");
  await fetch(new URL("/emulate/fault", server.url), {
    method: "POST",
    body: JSON.stringify({ staleResources: true }),
  });
  const offline = await call("plex.servers");
  expect(offline.exitCode).toBe(1);
  expect(offline.stdout).toContain("NoVerifiedServer");
});

test("Plex Home and XML friends expose profile details without credentials", async () => {
  const home = await call("plex.homeUsers");
  expect(home.exitCode).toBe(0);
  expect(home.stdout).not.toContain("local-token");
  expect(S.decodeUnknownSync(S.fromJsonString(S.Json))(home.stdout)).toMatchObject({
    name: "Multiplex Home",
    users: [{ admin: true }, { protected: true, restricted: true }],
  });
  const friends = await call("plex.friends");
  expect(friends.exitCode).toBe(0);
  expect(S.decodeUnknownSync(S.fromJsonString(S.Json))(friends.stdout)).toEqual({
    friends: [
      { id: 81, title: "Sam & Jo", username: "samjo", thumb: "/fixtures/still.png" },
      { id: 82, title: "Alex", username: "alex", thumb: "/fixtures/still.png" },
    ],
  });
});

test("timeline changes are visible through Continue Watching and search across transports", async () => {
  const target = { emulatorOrigin: server.url.origin };
  const list = async () => (await post("plex.continueWatching", target)).json();
  expect(await list()).toMatchObject({
    items: [{ ratingKey: "101", title: "First Light", viewOffset: 30000 }],
  });
  expect(
    (
      await call(
        "plex.timeline",
        "--ratingKey",
        "203",
        "--time",
        "32000",
        "--duration",
        "120000",
        "--state",
        "paused",
      )
    ).exitCode,
  ).toBe(0);
  expect(await list()).toMatchObject({
    items: [{ ratingKey: "203", viewOffset: 32000 }, { ratingKey: "101" }],
  });
  const args = { ...target, ratingKey: "203" };
  expect((await post("plex.timeline", { ...args, action: "scrobble" })).status).toBe(200);
  expect(await list()).toMatchObject({ items: [{ ratingKey: "101" }] });
  const search = async () => (await post("plex.search", { ...target, query: "Orbit 1" })).json();
  const orbits = await (await post("plex.search", { ...target, query: "Orbit" })).json();
  expect(orbits).toMatchObject({ hubs: [{ type: "show" }, { type: "episode", size: 4 }, {}] });
  expect(await search()).toMatchObject({
    hubs: [
      { type: "episode", Metadata: [{ ratingKey: "203", viewCount: 1 }] },
      { type: "collection", Metadata: [] },
    ],
  });
  expect(
    (await call("plex.timeline", "--action", "unscrobble", "--ratingKey", "203")).exitCode,
  ).toBe(0);
  expect(await search()).toMatchObject({
    hubs: [
      { type: "episode", Metadata: [{ viewCount: 0 }] },
      { type: "collection", Metadata: [] },
    ],
  });
  expect((await post("plex.timeline", { ...args, state: "playing", time: 5 })).status).toBe(400);
  expect((await post("plex.timeline", { ...args, action: "scrobble", time: 5 })).status).toBe(400);
  expect(
    (await post("plex.timeline", { ...target, action: "scrobble", ratingKey: "999" })).status,
  ).toBe(422);
});

test("search finds a collection by its title", async () => {
  const target = { emulatorOrigin: server.url.origin };
  const found = await post("plex.search", { ...target, query: "Sci-Fi Classics" });
  expect(await found.json()).toMatchObject({
    hubs: [
      {
        type: "collection",
        size: 1,
        Metadata: [
          { ratingKey: "901", title: "Sci-Fi Classics", key: "/library/collections/901/children" },
        ],
      },
    ],
  });
});

test("active rooms are discoverable through MCP and every operation has an OpenAPI contract", async () => {
  const pin = await fetch(new URL("/api/v2/pins", server.url), { method: "POST" });
  const { id } = S.decodeUnknownSync(S.Struct({ id: S.Int }))(await pin.json());
  const approved = await fetch(new URL(`/emulate/pins/${id}/approve`, server.url), {
    method: "POST",
  });
  const { authToken } = S.decodeUnknownSync(S.Struct({ authToken: S.String }))(
    await approved.json(),
  );
  const room = await fetch(new URL("/rooms", server.url), {
    method: "POST",
    headers: { "X-Plex-Token": authToken },
    body: JSON.stringify({ title: "Orbit Night" }),
  });
  expect(room.ok).toBe(true);
  const mcp = toMcpServer(registry);
  const result = await mcp.handle({
    jsonrpc: "2.0",
    id: 1,
    method: "tools/call",
    params: { name: "rooms.list", arguments: { emulatorOrigin: server.url.origin } },
  });
  expect(result).toMatchObject({
    result: {
      isError: false,
      content: [{ type: "text", text: expect.stringContaining("Orbit Night") }],
    },
  });
  const tools = JSON.stringify(await mcp.handle({ jsonrpc: "2.0", id: 2, method: "tools/list" }));
  const spec = await (
    await toHttpHandler(registry)(new Request("http://localhost/openapi.json"))
  ).json();
  for (const name of [
    "plex.homeUsers",
    "plex.friends",
    "plex.servers",
    "plex.continueWatching",
    "plex.search",
    "plex.timeline",
    "rooms.list",
  ]) {
    expect(spec).toMatchObject({
      openapi: "3.1.0",
      paths: { ["/capabilities/" + name]: { post: { operationId: name } } },
    });
    expect(tools).toContain(name);
  }
});

test("rejects non-loopback emulators and missing live credentials before discovery", async () => {
  expect((await post("plex.servers", { emulatorOrigin: "https://example.invalid" })).status).toBe(
    400,
  );
  const error = await Effect.runPromise(
    registry
      .invoke("plex.servers", {})
      .pipe(Effect.provide(ConfigProvider.layer(ConfigProvider.fromUnknown({}))), Effect.flip),
  );
  expect(error).toMatchObject({ kind: "CapabilityFailed", detail: { reason: "MissingToken" } });
});

test("live requests separate account, discovery and server credentials and redact failures", async () => {
  const calls: Array<[string, string | null]> = [];
  function fake(input: Parameters<typeof fetch>[0], init?: RequestInit) {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push([url.origin + url.pathname, new Headers(init?.headers).get("X-Plex-Token")]);
    switch (url.pathname) {
      case "/api/v2/resources":
        return Promise.resolve(
          Response.json([
            {
              name: "Remote",
              provides: "server",
              owned: false,
              clientIdentifier: "remote",
              accessToken: "synthetic-server",
              connections: [{ uri: "http://insecure.invalid" }, { uri: "https://secure.invalid" }],
            },
          ]),
        );
      case "/identity":
        return Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: "remote" } }));
      case "/hubs/continueWatching":
        return Promise.resolve(
          Response.json({
            MediaContainer: {
              Hub: [
                {
                  Metadata: [
                    {
                      ratingKey: "101",
                      key: "/library/metadata/101",
                      title: "First Light",
                      type: "movie",
                    },
                  ],
                },
              ],
            },
          }),
        );
      case "/rooms":
        return Promise.resolve(
          Response.json({ rooms: [{ id: "1", title: "Movie", accessToken: "synthetic-account" }] }),
        );
      default:
        return Promise.resolve(new Response("synthetic-server", { status: 401 }));
    }
  }
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: fetch.preconnect }),
  );
  try {
    const config = ConfigProvider.layer(
      ConfigProvider.fromUnknown({ MPX_PLEX_TOKEN: "synthetic-account" }),
    );
    const error = await Effect.runPromise(
      registry.invoke("plex.search", { query: "test" }).pipe(Effect.provide(config), Effect.flip),
    );
    expect(error).toMatchObject({ kind: "CapabilityFailed", detail: { reason: "Rejected" } });
    expect(JSON.stringify(error)).not.toContain("synthetic-");
    const rooms = await Effect.runPromise(
      registry.invoke("rooms.list", {}).pipe(Effect.provide(config)),
    );
    expect(rooms).toEqual({ rooms: [{ id: "1", title: "Movie" }] });
    expect(calls).toEqual([
      ["https://plex.tv/api/v2/resources", "synthetic-account"],
      ["https://secure.invalid/identity", null],
      ["https://secure.invalid/hubs/search", "synthetic-server"],
      ["https://together.plex.tv/rooms", "synthetic-account"],
    ]);
    const watching = await Effect.runPromise(
      registry.invoke("plex.continueWatching", {}).pipe(Effect.provide(config)),
    );
    expect(watching).toMatchObject({ items: [{ ratingKey: "101" }] });
  } finally {
    spy.mockRestore();
  }
});

function liveQuirksFake(input: string | URL | Request) {
  const url = new URL(
    typeof input === "string" ? input : input instanceof URL ? input.href : input.url,
  );
  switch (url.pathname) {
    case "/api/v2/home/users":
      return Promise.resolve(
        Response.json({
          subscription: false,
          users: [
            {
              id: 835383679,
              uuid: "7d735ac528f513fb",
              title: "multiplextest2",
              username: "multiplextest2",
              friendlyName: null,
              thumb: null,
              protected: false,
              admin: true,
              restricted: false,
            },
          ],
        }),
      );
    case "/api/v2/resources":
      return Promise.resolve(
        Response.json([
          {
            name: "Home",
            provides: "server",
            clientIdentifier: "pms-live",
            accessToken: "synthetic-server",
            owned: false,
            connections: [
              { protocol: "https", uri: "https://secure.invalid", local: false, relay: false },
            ],
          },
        ]),
      );
    case "/identity":
      return Promise.resolve(Response.json({ MediaContainer: { machineIdentifier: "pms-live" } }));
    case "/hubs/search":
      return Promise.resolve(
        Response.json({
          MediaContainer: {
            Hub: [
              {
                title: "Movies",
                type: "movie",
                size: 1,
                Metadata: [
                  {
                    ratingKey: "383633",
                    key: "/library/metadata/383633",
                    title: "12 Angry Men",
                    type: "movie",
                  },
                ],
              },
              { title: "Shows", type: "show", size: 0 },
            ],
          },
        }),
      );
    default:
      return Promise.resolve(new Response("not found", { status: 404 }));
  }
}

test("live Plex homeUsers without Plex Home and search with empty hubs decode cleanly", async () => {
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(liveQuirksFake, { preconnect: fetch.preconnect }),
  );
  try {
    const config = ConfigProvider.layer(
      ConfigProvider.fromUnknown({ MPX_PLEX_TOKEN: "synthetic-account" }),
    );
    const home = await Effect.runPromise(
      registry.invoke("plex.homeUsers", {}).pipe(Effect.provide(config)),
    );
    expect(home).toMatchObject({
      users: [{ id: 835383679, title: "multiplextest2", username: "multiplextest2" }],
    });
    const found = await Effect.runPromise(
      registry.invoke("plex.search", { query: "12 Angry" }).pipe(Effect.provide(config)),
    );
    expect(found).toEqual({
      hubs: [
        {
          title: "Movies",
          type: "movie",
          size: 1,
          Metadata: [
            {
              ratingKey: "383633",
              key: "/library/metadata/383633",
              title: "12 Angry Men",
              type: "movie",
            },
          ],
        },
        { title: "Shows", type: "show", size: 0, Metadata: [] },
      ],
    });
  } finally {
    spy.mockRestore();
  }
});
