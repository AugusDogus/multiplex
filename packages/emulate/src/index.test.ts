import { afterEach, beforeEach, expect, test } from "bun:test";
import { Schema as S } from "effect";
import { startEmulator } from "./index";

let server: ReturnType<typeof startEmulator>;
beforeEach(() => {
  server = startEmulator(0);
});
afterEach(async () => {
  await server.stop();
});
function request(path: string, token = "", method = "GET", data?: unknown) {
  return fetch(new URL(path, server.url), {
    method,
    headers: { "X-Plex-Token": token },
    ...(data === undefined ? {} : { body: JSON.stringify(data) }),
  });
}
async function approve() {
  const pin = await request("/api/v2/pins", "", "POST");
  const { id } = S.decodeUnknownSync(S.Struct({ id: S.Int, authToken: S.Null }))(await pin.json());
  const path = `/api/v2/pins/${id}`;
  expect(await (await request(path)).json()).toMatchObject({ authToken: null });
  expect((await request(`/emulate/pins/${id}/approve`, "", "POST")).ok).toBe(true);
  return S.decodeUnknownSync(S.Struct({ authToken: S.NonEmptyString }))(
    await (await request(path)).json(),
  ).authToken;
}
const metadata = S.decodeUnknownSync(
  S.Struct({
    MediaContainer: S.Struct({
      Metadata: S.Array(S.Struct({ key: S.String, type: S.String, ratingKey: S.String })),
    }),
  }),
);
async function client(username: string, room: string, token: string, commandId = 0) {
  const socket = new WebSocket(`ws://127.0.0.1:${server.port}/ws?X-Plex-Token=${token}`);
  const frames: Record<string, S.Json>[] = [];
  let notify = Promise.withResolvers<void>();
  const parse = S.decodeUnknownSync(S.fromJsonString(S.Record(S.String, S.Json)));
  socket.addEventListener("message", (e) => {
    frames.push(parse(e.data));
    notify.resolve();
    notify = Promise.withResolvers<void>();
  });
  function send(frame: unknown) {
    socket.send(JSON.stringify(frame));
  }
  async function next(key: string) {
    for (;;) {
      const i = frames.findIndex((frame) => Object.hasOwn(frame, key));
      if (i >= 0) return frames.splice(i, 1)[0]?.[key];
      // Wait for the next frame before searching the queue again.
      // oxlint-disable-next-line no-await-in-loop
      await notify.promise;
    }
  }
  await new Promise<void>((resolve, reject) => {
    socket.addEventListener("open", () => resolve());
    socket.addEventListener("error", reject);
  });
  send({ Hello: { username, version: "1.6.4", room: { name: room } } });
  expect(await next("Hello")).toMatchObject({ username, version: "1.6.4" });
  expect(await next("State")).toMatchObject({ commandId });
  return { send, next, socket };
}
test("SyncPlay requires an approved token and membership even with a claimed user ID", async () => {
  const host = await approve();
  const stranger = await approve();
  const room = S.decodeUnknownSync(S.Struct({ id: S.String }))(
    await (await request("/rooms", host, "POST")).json(),
  );
  const anonymous = new WebSocket(`ws://127.0.0.1:${server.port}/ws`);
  const opened = await new Promise<boolean>((resolve) => {
    anonymous.addEventListener("open", () => resolve(true));
    anonymous.addEventListener("error", () => resolve(false));
  });
  anonymous.close();
  expect(opened).toBe(false);

  const socket = new WebSocket(`ws://127.0.0.1:${server.port}/ws?X-Plex-Token=${stranger}`);
  const code = await new Promise<number>((resolve, reject) => {
    socket.addEventListener("open", () =>
      socket.send(
        JSON.stringify({
          Hello: {
            username: JSON.stringify({ userID: "1" }),
            version: "1.6.4",
            room: { name: room.id },
          },
        }),
      ),
    );
    socket.addEventListener("message", () => reject(new Error("Nonmember received a room frame")));
    socket.addEventListener("close", (event) => resolve(event.code));
    socket.addEventListener("error", reject);
  });
  expect(code).toBe(1008);
  expect(await (await request("/emulate/status")).json()).toMatchObject({ clients: 0 });
});
test("PIN, discovery, five libraries, room, two SyncPlay peers and social fan-out", async () => {
  const preflight = await request("/api/v2/pins", "", "OPTIONS");
  expect(preflight.headers.get("Access-Control-Allow-Origin")).toBe("*");
  expect(preflight.headers.get("Access-Control-Allow-Headers")).toContain(
    "X-Plex-Client-Identifier",
  );
  expect((await request("/api/v2/resources")).status).toBe(401);
  const a = await approve(),
    b = await approve();
  expect(await (await request("/api/v2/user", a)).json()).toMatchObject({ id: 1 });
  const resources = await (await request("/api/v2/resources", a)).json();
  expect(resources).toMatchObject([
    {
      accessToken: a,
      clientIdentifier: "multiplex-local-pms",
      connections: [{ uri: server.url.origin }],
    },
  ]);
  expect(await (await request("/identity")).json()).toMatchObject({
    MediaContainer: { machineIdentifier: "multiplex-local-pms" },
  });
  const sections = S.decodeUnknownSync(
    S.Struct({
      MediaContainer: S.Struct({
        Directory: S.Array(S.Struct({ key: S.String, title: S.String })),
      }),
    }),
  )(await (await request("/library/sections", a)).json()).MediaContainer.Directory;
  expect(sections.map((s) => s.title)).toEqual([
    "Movies",
    "TV Shows",
    "Live TV",
    "Music",
    "Photos",
  ]);
  const libraries = await Promise.all(
    sections.map(
      async (section) =>
        metadata(await (await request(`/library/sections/${section.key}/all`, a)).json())
          .MediaContainer.Metadata,
    ),
  );
  const types = new Set(libraries.flat().map((item) => item.type));
  await Promise.all(
    libraries.flat().map(async (item) => {
      expect(metadata(await (await request(item.key, a)).json()).MediaContainer.Metadata).toEqual([
        item,
      ]);
    }),
  );
  expect([...types]).toEqual([
    "movie",
    "show",
    "season",
    "episode",
    "channel",
    "artist",
    "album",
    "track",
    "photoalbum",
    "photo",
  ]);
  const room = S.decodeUnknownSync(S.Struct({ id: S.String }))(
    await (await request("/rooms", a, "POST", { title: "Together" })).json(),
  );
  const path = "/rooms/" + room.id;
  expect(await (await request(path + "/join", b, "POST")).json()).toMatchObject({
    users: [{ id: 1 }, { id: 2 }],
  });
  expect(await (await request("/rooms", b)).json()).toMatchObject({ rooms: [room] });
  const [alice, bob] = await Promise.all([client("alice", room.id, a), client("bob", room.id, b)]);
  alice.send({ Set: { ready: { isReady: true } } });
  alice.send({ List: {} });
  expect(await alice.next("List")).toMatchObject({
    [room.id]: { alice: { isReady: true }, bob: { isReady: null } },
  });
  bob.send({ Ping: 123 });
  expect(await bob.next("Pong")).toBe(123);
  alice.send({
    State: {
      playstate: { paused: true, position: 42, doSeek: true },
      ignoringOnTheFly: { client: 1, server: 0 },
    },
  });
  expect(await bob.next("State")).toMatchObject({
    commandId: 1,
    playstate: { position: 42, setBy: "alice" },
    ignoringOnTheFly: { server: 1 },
  });
  expect(await alice.next("State")).toMatchObject({ ignoringOnTheFly: { client: 1 } });
  bob.send({ State: { commandId: 1, playstate: { paused: true, position: 0 } } });
  expect(await bob.next("State")).toMatchObject({ commandId: 1, playstate: { position: 42 } });
  alice.send({ Chat: { id: "m1", body: "Ready?" } });
  bob.send({ Reaction: { id: "r1", emoji: "popcorn" } });
  await Promise.all(
    [alice, bob].map(async (peer) => {
      expect(await peer.next("Chat")).toMatchObject({ body: "Ready?", userId: 1 });
      expect(await peer.next("Reaction")).toMatchObject({ emoji: "popcorn", userId: 2 });
    }),
  );
  // An observer joining late gets the latest state and deduplicated chat, never old bursts.
  alice.send({ Chat: { id: "m1", body: "Duplicate" } });
  alice.send({ Chat: { id: "m2", body: "Next" } });
  expect(await bob.next("Chat")).toMatchObject({ id: "m2", body: "Next" });
  const observer = await client("observer", room.id, a, 1);
  expect(await observer.next("Chat")).toMatchObject({ id: "m1", body: "Ready?" });
  expect(await observer.next("Chat")).toMatchObject({ id: "m2" });
  bob.send({ Reaction: { id: "r1", emoji: "duplicate" } });
  bob.send({ Reaction: { id: "r2", emoji: "wave" } });
  expect(await observer.next("Reaction")).toMatchObject({ id: "r2", emoji: "wave" });
  bob.send({ State: { playstate: { paused: false, position: 65 }, commandId: 2 } });
  expect(await alice.next("State")).toMatchObject({
    commandId: 2,
    playstate: { paused: false, setBy: "bob" },
  });
  expect((await request(path + "/leave", b, "POST")).ok).toBe(true);
  expect(await (await request(path, a)).json()).toMatchObject({ users: [{ id: 1 }] });
  expect((await request(path, a, "DELETE")).status).toBe(204);
  expect((await request(path, a)).status).toBe(404);
});
test("real segment bytes, precise offsets, tuner, live window, music and photos", async () => {
  const token = await approve();
  const manifest = await (
    await request("/video/:/transcode/universal/start.m3u8?waitForSegments=1&offset=5.5")
  ).text();
  expect(manifest).toContain("#EXT-X-MEDIA-SEQUENCE:2");
  expect(manifest).toContain("TIME-OFFSET=1.5");
  expect(manifest).toContain("#EXT-X-ENDLIST");
  const segment = manifest.split("\n").find((line) => line.endsWith(".ts"));
  expect(segment).toBe("/video/segments/2.ts");
  const bytes = await (await request(segment ?? "")).bytes();
  expect(bytes[0]).toBe(0x47);
  expect(bytes.length % 188).toBe(0);
  await Promise.all(
    [
      "/livetv/dvrs",
      "/tv.plex.providers.epg.xmltv:71/lineups/dvr/channels",
      "/tv.plex.providers.epg.xmltv:71/grid",
    ].map(async (path) => {
      expect(await (await request(path, token)).json()).toMatchObject({
        MediaContainer: { size: 1 },
      });
    }),
  );
  const live = await (await request("/livetv/301/live.m3u8")).text();
  expect(live).toContain("#EXTINF");
  expect(live).not.toContain("#EXT-X-ENDLIST");
  const reader = (await request("/livetv/301/live.ts")).body?.getReader();
  expect((await reader?.read())?.value?.[0]).toBe(0x47);
  await reader?.cancel();
  expect((await request("/fixtures/tone.mp3")).headers.get("Content-Type")).toContain("audio/mpeg");
  expect((await (await request("/fixtures/still.png")).bytes())[0]).toBe(137);
  expect(await (await request("/photo/:/transcode?width=99&height=55&blur=4")).text()).toMatch(
    /width="99" height="55".*stdDeviation="4"/,
  );
});
test("faults and reset are isolated to one server", async () => {
  const token = await approve();
  expect((await request("/emulate/fault", "", "POST", { latencyMs: -1 })).status).toBe(400);
  expect(
    (
      await request("/emulate/fault", "", "POST", {
        staleResources: true,
        dropNext: 1,
        latencyMs: 1,
      })
    ).ok,
  ).toBe(true);
  expect((await request("/identity")).status).toBe(503);
  expect(await (await request("/api/v2/resources", token)).json()).toMatchObject([
    { presence: false, connections: [{ port: 1 }] },
  ]);
  expect((await request("/emulate/reset", "", "POST")).ok).toBe(true);
  expect((await request("/api/v2/user", token)).status).toBe(401);
  expect(await (await request("/emulate/status")).json()).toMatchObject({
    rooms: 0,
    clients: 0,
    fault: {},
  });
});
