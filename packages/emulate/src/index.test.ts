import { afterEach, beforeEach, expect, test } from "bun:test";
import { Schema as S } from "effect";
import { crc32, inflateSync } from "node:zlib";
import recording from "../../../spec/conformance/real-room-2026-12-28.json";
import { catalogFor } from "./catalog";
import { startEmulator, Status } from "./index";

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
    headers: { "X-Plex-Token": token, "X-Plex-Client-Identifier": "test" },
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
const Songs = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.Array(
      S.Struct({ Media: S.Array(S.Struct({ Part: S.Array(S.Struct({ key: S.String })) })) }),
    ),
  }),
});
const RoomId = S.Struct({ id: S.String });
const isHello = S.is(S.Struct({ Hello: S.Struct({ username: S.String }) }));
const isAnnouncement = S.is(
  S.Struct({ ignoringOnTheFly: S.Struct({ server: S.Int.check(S.isGreaterThan(0)) }) }),
);
const Trace = S.Struct({
  frames: S.Array(
    S.Struct({
      dir: S.Literals(["A<", "A>", "B<", "B>"]),
      position: S.Finite,
      doSeek: S.optionalKey(S.Boolean),
      setBy: S.optionalKey(S.String),
      client: S.optionalKey(S.Int),
      server: S.optionalKey(S.Int),
    }),
  ),
});
const trace = S.decodeUnknownSync(Trace)(recording);
async function client(
  username: string,
  room: string,
  token: string,
  commandId = 0,
  joinedAs = username,
) {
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
  async function next(key: string, matches: (value: unknown) => boolean = () => true) {
    for (;;) {
      const i = frames.findIndex((frame) => Object.hasOwn(frame, key) && matches(frame[key]));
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
  expect(await next("Hello")).toMatchObject({ username: joinedAs, version: "1.6.4" });
  expect(await next("State")).toMatchObject({ commandId });
  return { send, next, socket };
}
test("Plex Home switches only authorized profiles and friends are Plex XML", async () => {
  const path = "/api/v2/home/users";
  expect((await request(path)).status).toBe(401);
  expect((await request("/api/users")).status).toBe(401);
  const token = await approve();
  const profile = S.Struct({ uuid: S.NonEmptyString, protected: S.Boolean, admin: S.Boolean });
  const {
    users: [owner, managed],
  } = S.decodeUnknownSync(
    S.Struct({ id: S.Int, name: S.String, users: S.Tuple([profile, profile]) }),
  )(await (await request(path, token)).json());
  expect(owner).toMatchObject({ admin: true, protected: false });
  expect(managed).toMatchObject({ admin: false, protected: true });
  const switchTo = `${path}/${managed.uuid}/switch`;
  expect((await request(switchTo, token, "POST")).status).toBe(403);
  expect((await request(switchTo + "?pin=9999", token, "POST")).status).toBe(403);
  expect((await request(switchTo + "?pin=1234", await approve(), "POST")).status).toBe(404);
  const switched = await (await request(switchTo + "?pin=1234", token, "POST")).json();
  expect(switched).toMatchObject({ uuid: managed.uuid, restricted: true });
  const { authToken } = S.decodeUnknownSync(S.Struct({ authToken: S.NonEmptyString }))(switched);
  expect(await (await request("/api/v2/user", authToken)).json()).toMatchObject({
    uuid: managed.uuid,
    restricted: true,
    homeAdmin: false,
  });
  expect((await request(`${path}/${owner.uuid}/switch`, authToken, "POST")).ok).toBe(true);
  const friends = await request("/api/users", token);
  expect(friends.headers.get("content-type")).toContain("application/xml");
  expect(Bun.XML.parse(await friends.text())).toMatchObject({
    MediaContainer: { User: [{ "@title": "Sam & Jo" }, { "@title": "Alex" }] },
  });
});

const tokenOf = async (reply: Response) =>
  S.decodeUnknownSync(S.Struct({ authToken: S.NonEmptyString }))(await reply.json()).authToken;

test("the Guest of a Plex Home needs no PIN, has no server, and can switch back", async () => {
  const home = startEmulator(0, { guest: true });
  try {
    const ask = (path: string, token = "", method = "GET") =>
      fetch(new URL(path, home.url), { method, headers: { "X-Plex-Token": token } });
    await ask("/api/v2/pins", "", "POST");
    const token = await tokenOf(await ask("/emulate/pins/1/approve", "", "POST"));
    const path = "/api/v2/home/users";
    const { users } = S.decodeUnknownSync(
      S.Struct({ users: S.Array(S.Struct({ uuid: S.String, title: S.String })) }),
    )(await (await ask(path, token)).json());
    expect(users.map((user) => user.title)).toEqual(["Viewer 1", "Viewer 1999999999", "Guest"]);
    const guest = await tokenOf(await ask(`${path}/${users[2]?.uuid}/switch`, token, "POST"));
    expect(await (await ask("/api/v2/user", guest)).json()).toMatchObject({
      title: "Guest",
      guest: true,
      homeSize: 3,
    });
    expect(await (await ask("/api/v2/resources", guest)).json()).toEqual([]);
    expect(await (await ask("/api/v2/resources", token)).json()).not.toEqual([]);
    const back = await tokenOf(await ask(`${path}/${users[0]?.uuid}/switch`, guest, "POST"));
    expect(back).toBe(token);
  } finally {
    await home.stop();
  }
});

/** The hubs of people that a search answers with. */
const searchPeople = async (query: string) => {
  const path = `/hubs/search?query=${encodeURIComponent(query)}`;
  const reply = await request(path, await approve());
  return S.decodeUnknownSync(
    S.Struct({
      MediaContainer: S.Struct({
        Hub: S.Array(
          S.Struct({
            type: S.String,
            Directory: S.optionalKey(
              S.Array(S.Struct({ tag: S.String, key: S.String, librarySectionTitle: S.String })),
            ),
          }),
        ),
      }),
    }),
  )(await reply.json()).MediaContainer.Hub.filter((hub) => hub.Directory !== undefined);
};

test("search lists a person once for each library they are in", async () => {
  expect(await searchPeople("ana reyes")).toEqual([
    {
      type: "actor",
      Directory: [
        {
          tag: "Ana Reyes",
          key: "/library/sections/1/all?actor=10",
          librarySectionTitle: "Movies",
        },
        {
          tag: "Ana Reyes",
          key: "/library/sections/2/all?actor=10",
          librarySectionTitle: "TV Shows",
        },
      ],
    },
  ]);
  expect((await searchPeople("mara")).map((hub) => hub.type)).toEqual(["director"]);
  expect(await searchPeople("nobody by this name")).toEqual([]);
});

test("library browsing offers filters, sorts and categories, and only a full item has credits", async () => {
  const token = await approve();
  const get = async (path: string) => (await request(path, token)).json();
  const Rows = S.Struct({
    MediaContainer: S.Struct({
      Metadata: S.Array(
        S.Struct({ ratingKey: S.String, type: S.String, Genre: S.optionalKey(S.Json) }),
      ),
    }),
  });
  const rows = async (path: string) =>
    S.decodeUnknownSync(Rows)(await get(path)).MediaContainer.Metadata;

  expect(await get("/library/sections/1/all?includeMeta=1")).toMatchObject({
    MediaContainer: { Meta: { Type: [{ title: "Movies", Sort: { length: 7 } }] } },
  });
  expect(await get("/library/sections/1/categories")).toMatchObject({
    MediaContainer: { size: 4, Directory: [{ type: "directory" }, {}, {}, {}] },
  });
  expect((await rows("/library/sections/1/all?year=2024")).map((r) => r.ratingKey)).toEqual([
    "101",
  ]);
  expect(await get("/library/sections/1/all")).not.toHaveProperty("MediaContainer.Metadata.0.Role");
  expect(await get("/library/metadata/101")).toMatchObject({
    MediaContainer: {
      Metadata: [{ librarySectionID: 1, Director: [{ tag: "Mara Voss" }], Role: { length: 6 } }],
    },
  });
  // The second of the cast is in one of the two films, and a library lists what they are in.
  expect(await get("/library/metadata/102")).toMatchObject({
    MediaContainer: {
      Metadata: [
        {
          Role: expect.arrayContaining([
            expect.objectContaining({ tag: "Tom Okafor", filter: "actor=11" }),
          ]),
        },
      ],
    },
  });
  expect((await rows("/library/sections/1/all?actor=11")).map((r) => r.ratingKey)).toEqual(["102"]);
  expect((await rows("/library/sections/1/all?actor=99")).length).toBe(0);
  // A library of shows lists only those until it is asked for something else.
  expect((await rows("/library/sections/2/all")).every((r) => r.type === "show")).toBe(true);
  expect(await get("/library/metadata/201")).toMatchObject({
    MediaContainer: { Metadata: [{ childCount: 2, leafCount: 4 }] },
  });
  expect(await get("/hubs")).toMatchObject({
    MediaContainer: {
      Hub: [{ title: "Recently Added Movies" }, { title: "Recently Added TV" }],
    },
  });
});

test("release dates sort rows, and a show leaves Unwatched once every episode is watched", async () => {
  const token = await approve();
  const keys = async (path: string) =>
    metadata(await (await request(path, token)).json()).MediaContainer.Metadata.map(
      (row) => row.ratingKey,
    );
  expect(await keys("/library/sections/1/all?type=1&sort=originallyAvailableAt:desc")).toEqual([
    "102",
    "101",
  ]);

  const unwatchedShows = "/library/sections/2/all?type=2&unwatchedLeaves=1";
  const scrobble = (key: string) =>
    request(`/:/scrobble?key=${key}&identifier=com.plexapp.plugins.library`, token);
  await Promise.all(["203", "204", "206"].map(scrobble));
  expect(await keys(unwatchedShows)).toEqual(["201"]);
  await scrobble("207");
  expect(await keys(unwatchedShows)).toEqual([]);
});

test("literal-colon EPG grid and on-now hub include the live program", async () => {
  const token = await approve();
  const provider = "/tv.plex.providers.epg.xmltv:73";
  await Promise.all(
    ["/grid?type=1,4", "/grid?channelGridKey=301", "/hubs/onnow/all"].map(async (suffix) => {
      const response = await request(provider + suffix, token);
      expect(response.status).toBe(200);
      expect(await response.json()).toMatchObject({
        MediaContainer: { Metadata: [{ onAir: true, Media: [{ channelID: 301 }] }] },
      });
    }),
  );
  // Movies only, another channel, or no question at all: nothing, as on a real server.
  await Promise.all(
    ["/grid?type=1", "/grid?channelGridKey=9", "/grid"].map(async (suffix) => {
      expect(await (await request(provider + suffix, token)).json()).toMatchObject({
        MediaContainer: { size: 0 },
      });
    }),
  );
});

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
test("a username already connected gets underscores, in any room and whatever its case", async () => {
  const token = await approve();
  const create = async () =>
    S.decodeUnknownSync(RoomId)(await (await request("/rooms", token, "POST")).json()).id;
  const [first, second] = [await create(), await create()];
  const open: WebSocket[] = [];
  const join = async (username: string, room: string) => {
    const socket = new WebSocket(`ws://127.0.0.1:${server.port}/ws?X-Plex-Token=${token}`);
    open.push(socket);
    const { promise, resolve } = Promise.withResolvers<string>();
    socket.addEventListener("message", ({ data }) => {
      const frame: unknown = JSON.parse(String(data));
      if (isHello(frame)) resolve(frame.Hello.username);
    });
    socket.addEventListener("open", () =>
      socket.send(JSON.stringify({ Hello: { username, version: "1.6.4", room: { name: room } } })),
    );
    return promise;
  };
  expect(await join("alice", first)).toBe("alice");
  expect(await join("alice", first)).toBe("alice_");
  expect(await join("Alice", second)).toBe("Alice__");
  // A client that asks again for the name it was given starts from the bare one.
  expect(await join("alice_", second)).toBe("alice___");
  for (const socket of open) socket.close();
});
test("changes are announced and acknowledged as Plex's real server did", async () => {
  const token = await approve();
  const room = S.decodeUnknownSync(RoomId)(await (await request("/rooms", token, "POST")).json());
  const connections = [
    { name: "A", peer: await client("alice", room.id, token) },
    { name: "B", peer: await client("alice", room.id, token, 0, "alice_") },
  ];
  // Everything but the ticks, which come when they come.
  const frames = trace.frames.filter((frame) => frame.dir.endsWith(">") || frame.server);
  let announced = 0;
  for (const { dir, position, doSeek = false, setBy, client: own, server: theirs } of frames) {
    const peer = connections.find(({ name }) => dir.startsWith(name))?.peer;
    if (dir.endsWith(">")) {
      peer?.send({
        State: {
          playstate: { paused: true, position, doSeek },
          ignoringOnTheFly: { client: own, server: theirs },
        },
      });
      // Two sockets have no order between them, the recording does.
      peer?.send({ Ping: 1 });
      // oxlint-disable-next-line no-await-in-loop
      await peer?.next("Pong");
      continue;
    }
    announced += 1;
    // oxlint-disable-next-line no-await-in-loop
    const state = await peer?.next("State", isAnnouncement);
    expect(state).toMatchObject({
      playstate: { paused: true, position, doSeek, setBy },
      ignoringOnTheFly: { client: own ?? 0, server: theirs },
    });
  }
  expect(announced).toBe(14);
  for (const { peer } of connections) peer.socket.close();
});
test("PIN, discovery, five libraries, room, two SyncPlay peers and a late observer", async () => {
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
      name: "Multiplex Local",
      owned: true,
      accessToken: a,
      clientIdentifier: "multiplex-local-pms",
      connections: [{ uri: server.url.origin }],
    },
    {
      name: "Multiplex Archive",
      owned: false,
      clientIdentifier: "multiplex-archive-pms",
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
  expect([...types]).toEqual(["movie", "show", "channel", "artist", "photoalbum", "photo", "clip"]);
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
  // Each has to acknowledge the change before the server listens to it again.
  const acknowledge = {
    State: {
      playstate: { paused: true, position: 42 },
      ignoringOnTheFly: { client: 0, server: 1 },
    },
  };
  alice.send(acknowledge);
  bob.send(acknowledge);
  bob.send({ State: { commandId: 1, playstate: { paused: true, position: 0 } } });
  expect(await bob.next("State")).toMatchObject({ commandId: 1, playstate: { position: 42 } });
  // An observer joining late gets the latest confirmed playback state.
  const observer = await client("observer", room.id, a, 1);
  observer.send({ List: {} });
  expect(await observer.next("List")).toMatchObject({
    [room.id]: { alice: { isReady: true }, bob: { isReady: null }, observer: { isReady: null } },
  });
  bob.send({ State: { playstate: { paused: false, position: 65 }, commandId: 2 } });
  expect(await alice.next("State")).toMatchObject({
    commandId: 2,
    playstate: { paused: false, setBy: "bob" },
  });
  expect((await request(path, b, "DELETE")).status).toBe(204);
  expect(await (await request(path, a)).json()).toMatchObject({ users: [{ id: 1 }] });
  expect((await request(path, a, "DELETE")).status).toBe(204);
  expect((await request(path, a)).status).toBe(404);
});
test("real segment bytes, precise offsets, tuner, live window, music and photos", async () => {
  const token = await approve();
  const manifest = await (
    await request("/video/:/transcode/universal/start.m3u8?waitForSegments=1&offset=5.5")
  ).text();
  expect(manifest).toContain("#EXT-X-MEDIA-SEQUENCE:0");
  expect(manifest).toContain("TIME-OFFSET=5.5");
  expect(manifest).toContain("#EXT-X-ENDLIST");
  const segment = manifest.split("\n").find((line) => line.endsWith(".ts"));
  expect(segment).toBe("/video/segments/0.ts");
  const bytes = await (await request(segment ?? "")).bytes();
  expect(bytes[0]).toBe(0x47);
  expect(bytes.length % 188).toBe(0);
  await Promise.all(
    [
      "/livetv/dvrs",
      "/tv.plex.providers.epg.xmltv:71/lineups/dvr/channels",
      "/tv.plex.providers.epg.xmltv:71/grid?type=1,4",
    ].map(async (path) => {
      expect(await (await request(path, token)).json()).toMatchObject({
        MediaContainer: { size: 1 },
      });
    }),
  );
  const live = await (await request("/livetv/301/live.m3u8")).text();
  expect(live).toContain("#EXTINF");
  expect(live).not.toContain("#EXT-X-ENDLIST");
  const newest = [...live.matchAll(/#EXT-X-PROGRAM-DATE-TIME:(.+)/g)].at(-1);
  const broadcast = Date.parse(newest?.[1] ?? "");
  expect(Math.abs(Date.now() - broadcast)).toBeLessThan(15_000);
  const reader = (await request("/livetv/301/live.ts")).body?.getReader();
  expect((await reader?.read())?.value?.[0]).toBe(0x47);
  await reader?.cancel();
  expect((await request("/fixtures/tone.mp3")).headers.get("Content-Type")).toContain("audio/mpeg");
  expect((await (await request("/fixtures/still.png")).bytes())[0]).toBe(137);
  const svg = await request("/fixtures/photo.svg?width=99&height=55&blur=4");
  expect(svg.headers.get("Content-Type")).toBe("image/svg+xml");
  expect(await svg.text()).toMatch(/width="99" height="55".*stdDeviation="4"/);
});
/** Decodes as a client would: signature, chunk checksums, dimensions and one index per pixel. */
const size = (data: Buffer) => {
  expect(data.subarray(0, 8)).toEqual(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]));
  const chunks = new Map<string, Buffer>();
  for (let at = 8; at < data.length;) {
    const end = at + 8 + data.readUInt32BE(at);
    expect(data.readUInt32BE(end)).toBe(crc32(data.subarray(at + 4, end)));
    chunks.set(data.toString("latin1", at + 4, at + 8), data.subarray(at + 8, end));
    at = end + 4;
  }
  expect([...chunks.keys()]).toEqual(["IHDR", "PLTE", "IDAT", "IEND"]);
  const header = chunks.get("IHDR") ?? Buffer.alloc(8);
  const [width, height] = [header.readUInt32BE(0), header.readUInt32BE(4)];
  expect(inflateSync(chunks.get("IDAT") ?? Buffer.alloc(0))).toHaveLength((width + 1) * height);
  return [width, height];
};

test("photo transcodes are deterministic PNGs at the requested size, distinct per item", async () => {
  const transcoded = async (source: string, width = 200, height = 300) => {
    const query = new URLSearchParams({ url: source, width: `${width}`, height: `${height}` });
    const response = await request(`/photo/:/transcode?${query}`);
    expect(response.headers.get("Content-Type")).toBe("image/png");
    return Buffer.from(await response.arrayBuffer());
  };
  const thumbs = catalogFor("stress").map((entry) => entry.thumb);
  const art = await Promise.all(thumbs.map((source) => transcoded(source)));
  expect(new Set(thumbs).size).toBe(thumbs.length);
  expect(new Set(art.map((data) => data.toString("base64"))).size).toBe(thumbs.length);
  for (const data of art) expect(size(data)).toEqual([200, 300]);

  const source = "/library/metadata/101/thumb/1700000000";
  expect(await transcoded(source)).toEqual(await transcoded(source));
  // A token or absolute address on the source names the same artwork.
  expect(await transcoded(`http://127.0.0.1:32401${source}?X-Plex-Token=t`)).toEqual(
    await transcoded(source),
  );
  expect(size(await transcoded(source, 99, 55))).toEqual([99, 55]);
  expect(size(await transcoded(source, 8192, 4096))).toEqual([1280, 640]);
  const direct = await request(source);
  expect(direct.headers.get("Content-Type")).toBe("image/png");
  expect(size(Buffer.from(await direct.arrayBuffer()))).toEqual([400, 600]);
  expect((await request("/photo/:/transcode?width=0&height=55")).status).toBe(400);
});
test("a library names no picture, and has its mosaic at an address of its own", async () => {
  const listing = (await (await request("/library/sections", await approve())).json())
    .MediaContainer.Directory;
  for (const { key, type, updatedAt, ...section } of listing) {
    expect(section).not.toHaveProperty("art");
    expect(section).not.toHaveProperty("composite");
    const mosaic = await request(`/library/sections/${key}/composite/${updatedAt}`);
    expect(mosaic.headers.get("Content-Type") === "image/png").toBe(type !== "livetv");
  }
});
test("a movie lists its chapters when asked", async () => {
  const token = await approve();
  const chapters = async (query: string) =>
    JSON.stringify(await (await request(`/library/metadata/101${query}`, token)).json());
  expect(await chapters("?includeChapters=1")).toContain('"tag":"The Signal"');
  expect(await chapters("")).not.toContain("The Signal");
});
test("one title has a logo on a clear background, scaled to fit", async () => {
  const logo = "/library/metadata/102/clearLogo/1700000000";
  const query = new URLSearchParams({ url: logo, width: "768", height: "84", format: "png" });
  const data = Buffer.from(await (await request(`/photo/:/transcode?${query}`)).arrayBuffer());
  const [width, height, type] = [data.readUInt32BE(16), data.readUInt32BE(20), data[25]];
  expect([width <= 768, height <= 84, type]).toEqual([true, true, 6]);
  const listed = JSON.stringify(
    await (await request("/library/sections/1/all", await approve())).json(),
  );
  expect(listed).toContain(logo);
  expect(listed).not.toContain("/library/metadata/101/clearLogo");
});
test.each([
  ["jpg", "jpeg"],
  ["jpeg", "jpeg"],
  ["png", "png"],
])("a photo transcode asked for as %s is one", async (format, type) => {
  const query = new URLSearchParams({
    url: "/library/metadata/101/thumb/1700000000",
    width: "200",
    height: "300",
    format,
  });
  const response = await request(`/photo/:/transcode?${query}`);
  expect(response.headers.get("Content-Type")).toBe(`image/${type}`);
  expect(await new Bun.Image(await response.bytes()).metadata()).toMatchObject({
    format: type,
    width: 200,
    height: 300,
  });
});
test("user experience sidebarSettings.pinnedSources reads and updates via /api/v2/user/settings", async () => {
  const token = await approve();
  const UserSettings = S.Struct({
    settings: S.Array(
      S.Struct({ id: S.String, type: S.String, value: S.String, hidden: S.Boolean }),
    ),
  });
  const ExperienceJson = S.fromJsonString(
    S.Struct({
      sidebarSettings: S.Struct({
        pinnedSources: S.Array(S.Struct({ directoryID: S.String, title: S.String })),
      }),
      recentSearches: S.optionalKey(S.Array(S.Struct({ query: S.String }))),
    }),
  );
  const initial = S.decodeUnknownSync(UserSettings)(
    await (await request("/api/v2/user?includeSettings=1&includeSharedSettings=1", token)).json(),
  );
  const exp = initial.settings.find((s) => s.id === "experience");
  expect(exp).toBeDefined();
  const parsed = S.decodeUnknownSync(ExperienceJson)(exp?.value ?? "{}");
  expect(parsed.sidebarSettings.pinnedSources.map((p) => p.directoryID)).toEqual(["1", "2"]);

  const nextExperience = JSON.stringify({
    sidebarSettings: {
      hasCompletedSetup: true,
      pinnedSources: [
        {
          key: "/library/sections/2/all",
          sourceType: "show",
          machineIdentifier: "multiplex-local-pms",
          providerIdentifier: "com.plexapp.plugins.library",
          directoryID: "2",
          title: "TV Shows",
          serverFriendlyName: "Multiplex Local",
          isFullOwnedServer: true,
        },
      ],
    },
    recentSearches: [{ query: "orbital", pivot: "all" }],
  });
  const bad = await request("/api/v2/user/settings?sharedSettings=1", token, "POST", {
    value: "{",
  });
  expect(bad.status).toBe(400);
  const save = await request("/api/v2/user/settings?sharedSettings=1", token, "POST", {
    value: JSON.stringify([
      { id: "experience", type: "json", value: nextExperience, hidden: true },
    ]),
  });
  expect(save.ok).toBe(true);
  const after = S.decodeUnknownSync(UserSettings)(
    await (await request("/api/v2/user?includeSettings=1&includeSharedSettings=1", token)).json(),
  );
  const updatedExp = S.decodeUnknownSync(ExperienceJson)(
    after.settings.find((s) => s.id === "experience")?.value ?? "{}",
  );
  expect(updatedExp.sidebarSettings.pinnedSources.map((p) => p.directoryID)).toEqual(["2"]);
  expect(updatedExp.recentSearches?.[0]?.query).toBe("orbital");
});
test("video and music transcodes close independently without leaking sessions", async () => {
  const video = "/video/:/transcode/universal";
  const music = "/music/:/transcode/universal";
  const profile = encodeURIComponent(
    "add-transcode-target(type=musicProfile&context=streaming&protocol=hls&container=mpegts&audioCodec=aac)",
  );
  const active = async () =>
    S.decodeUnknownSync(Status)(await (await request("/emulate/status")).json()).activeTranscodes;
  const decide = (root: string, session: string) =>
    request(
      `${root}/decision?session=${session}&X-Plex-Client-Profile-Extra=${root === music ? profile : ""}`,
    ).then((r) => r.status);
  // As on a real PMS, music is only converted to a format that the client named.
  expect(await (await request(`${music}/decision?session=silent`)).text()).toContain(
    "No conversion profile",
  );
  expect((await request(`${music}/start.m3u8?session=silent`)).status).toBe(400);
  // As on a real PMS, a decision for another session does not count.
  expect(await decide(video, "bad")).toBe(200);
  expect((await request(video + "/start.m3u8?session=film")).status).toBe(400);
  expect(await decide(video, "film")).toBe(200);
  expect(await decide(music, "track")).toBe(200);
  expect((await request(video + "/start.m3u8?session=bad&offset=120")).status).toBe(416);
  expect((await request(video + "/start.m3u8?session=probe", "", "HEAD")).status).toBe(200);
  expect(await active()).toBe(0);
  expect((await request(video + "/start.m3u8?session=film")).status).toBe(200);
  expect((await request(video + "/start.m3u8?session=film")).status).toBe(200);
  expect(await active()).toBe(1);
  expect(await (await request(music + "/start.m3u8?session=track")).text()).toContain("#EXTM3U");
  expect(await active()).toBe(2);
  expect((await request(video + "/stop")).status).toBe(400);
  expect((await request(video + "/stop?session=film")).status).toBe(200);
  expect((await request(video + "/stop?session=film")).status).toBe(200);
  expect(await active()).toBe(1);
  expect((await request(music + "/stop?session=track")).status).toBe(200);
  expect(await active()).toBe(0);
});

test("a piece of a stream that is no more is a 404 that no page can read", async () => {
  const root = "/video/:/transcode/universal";
  const cors = "Access-Control-Allow-Origin";
  await request(`${root}/decision?session=gone`);
  const playlist = await (await request(`${root}/start.m3u8?session=gone`)).text();
  const piece = playlist.split("\n").find((line) => line.includes(".ts")) ?? "";
  const there = await request(piece);
  expect([there.status, there.headers.get(cors)]).toEqual([200, "*"]);
  await request(`${root}/stop?session=gone`);
  const gone = await request(piece);
  expect([gone.status, gone.headers.get(cors)]).toEqual([404, null]);
  // The same name can be used again, after another decision.
  await request(`${root}/decision?session=gone`);
  await request(`${root}/start.m3u8?session=gone&offset=4`);
  expect((await request(piece)).status).toBe(200);
});

test("faults and reset are isolated to one server", async () => {
  await request("/video/:/transcode/universal/decision?session=film");
  await request("/video/:/transcode/universal/start.m3u8?session=film");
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
    activeTranscodes: 0,
    fault: {},
  });
});

test("timeline persists progress, orders recent items and marks watched at 90%", async () => {
  const token = await approve();
  const hub = async () => (await request("/hubs/continueWatching", token)).json();
  expect(await hub()).toMatchObject({
    MediaContainer: { size: 1, Metadata: [{ ratingKey: "101", viewOffset: 30000 }] },
  });
  const update = (key: string, state: string, time: number, method = "GET") =>
    request(
      `/:/timeline?ratingKey=${key}&state=${state}&time=${time}&duration=120000`,
      token,
      method,
    );
  expect((await update("204", "playing", 2000)).ok).toBe(true);
  expect((await update("203", "paused", 107999, "POST")).ok).toBe(true);
  expect(await hub()).toMatchObject({
    MediaContainer: {
      size: 3,
      Metadata: [
        { ratingKey: "203", viewOffset: 107999, viewCount: 0, lastViewedAt: expect.any(Number) },
        { ratingKey: "204", viewOffset: 2000 },
        { ratingKey: "101" },
      ],
    },
  });
  expect((await update("203", "stopped", 108000)).ok).toBe(true);
  expect(await (await request("/library/metadata/203", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 0 }] },
  });
  expect(await hub()).toMatchObject({ MediaContainer: { size: 2 } });
  await request("/emulate/reset", "", "POST");
  expect(await (await request("/hubs/continueWatching", await approve())).json()).toMatchObject({
    MediaContainer: { size: 1, Metadata: [{ ratingKey: "101" }] },
  });
});

test("a buffering report is accepted and changes no progress, completion or order", async () => {
  const token = await approve();
  const tick = (key: string, state: string, time: number, extra = "") =>
    request(
      `/:/timeline?ratingKey=${key}&state=${state}&time=${time}&duration=100&session=A${extra}`,
      token,
    );
  const progress = async (viewCount: number, viewOffset: number) => {
    expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
      MediaContainer: { Metadata: [{ viewCount, viewOffset }] },
    });
  };
  await tick("101", "playing", 40, "&sequence=1");
  await tick("102", "playing", 10);
  for (const time of [0, 40, 95]) {
    // oxlint-disable-next-line no-await-in-loop
    expect((await tick("101", "buffering", time, "&sequence=2")).status).toBe(200);
    // oxlint-disable-next-line no-await-in-loop
    await progress(0, 40);
  }
  expect(await (await request("/hubs/continueWatching", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ ratingKey: "102" }, { ratingKey: "101" }] },
  });
  // Playback carries on from the buffering report, and a finished item stays finished.
  await tick("101", "playing", 50, "&sequence=3");
  await progress(0, 50);
  await tick("101", "stopped", 95, "&sequence=4");
  await progress(1, 0);
  expect((await tick("101", "buffering", 30, "&sequence=5")).status).toBe(200);
  await progress(1, 0);
  expect((await tick("101", "rewinding", 30)).status).toBe(400);
  expect((await request("/:/timeline?ratingKey=101&state=buffering&time=1", token)).status).toBe(
    400,
  );
});

test.each([
  ["anonymous", "", "", 89],
  ["same ID", "&session=first", "&session=first", 0],
  ["missing ID on retry", "&X-Plex-Session-Identifier=first", "", 89],
] as const)(
  "a late playing report brings a place back, unless its session has stopped (%s)",
  async (_scenario, session, retry, place) => {
    const token = await approve();
    const tick = (state: string, time: number, params: string) =>
      request(`/:/timeline?ratingKey=101&state=${state}&time=${time}&duration=100${params}`, token);
    const progress = async (viewCount: number, viewOffset: number) => {
      expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
        MediaContainer: { Metadata: [{ viewCount, viewOffset }] },
      });
    };

    expect((await tick("playing", 89, session)).status).toBe(200);
    await progress(0, 89);
    expect((await tick("stopped", 95, session)).status).toBe(200);
    await progress(1, 0);
    expect((await tick("playing", 89, retry)).status).toBe(200);
    await progress(1, place);
    expect(
      (await request("/:/scrobble?identifier=com.plexapp.plugins.library&key=101", token)).status,
    ).toBe(200);
    await progress(2, 0);
  },
);

test.each([
  ["B", "B", "&session=B", ""],
  ["B", "A", "&session=B", ""],
  ["unscoped", "B", "", ""],
  ["sequenced B", "B", "&session=B&sequence=1", "&sequence=5"],
] as const)(
  "%s scrobble and the viewing %s finishes are two views",
  async (_name, stopper, params, sequence) => {
    const token = await approve();
    const tick = (session: string, state: "playing" | "stopped", time: number, extra = "") =>
      request(
        `/:/timeline?ratingKey=101&state=${state}&time=${time}&duration=100&session=${session}${extra}`,
        token,
      );
    const progress = async (viewCount: number, viewOffset: number) => {
      expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
        MediaContainer: { Metadata: [{ viewCount, viewOffset }] },
      });
    };
    expect((await tick("A", "playing", 40, sequence)).ok).toBe(true);
    await progress(0, 40);
    const mark = `/:/scrobble?identifier=com.plexapp.plugins.library&key=101${params}`;
    expect((await request(mark, token)).ok).toBe(true);
    await progress(1, 0);
    expect((await tick(stopper, "stopped", 95)).ok).toBe(true);
    await progress(2, 0);
    expect((await tick("A", "playing", 89)).ok).toBe(true);
    await progress(2, 0);
    expect((await tick("C", "playing", 40)).ok).toBe(true);
    await progress(2, 40);
    expect((await tick("C", "stopped", 95)).ok).toBe(true);
    await progress(3, 0);
  },
);

test("an unseen session's late stop retires its delayed playing reports", async () => {
  const token = await approve();
  const mark = "/:/scrobble?identifier=com.plexapp.plugins.library&key=101&session=B&sequence=1";
  const timeline = "/:/timeline?ratingKey=101&duration=100&session=A";
  expect((await request(mark, token)).status).toBe(200);
  expect((await request(timeline + "&state=stopped&time=95&sequence=2", token)).status).toBe(200);
  expect((await request(timeline + "&state=playing&time=94&sequence=1", token)).status).toBe(200);
  expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 0 }] },
  });
});

test("a paused replay updates progress only from a newer report", async () => {
  const token = await approve();
  const last = "/:/timeline?ratingKey=101&duration=100&session=B&state=stopped&time=95";
  await request(last, token);
  const timeline = "/:/timeline?ratingKey=101&duration=100&session=A";
  await request(timeline + "&state=paused&time=95&sequence=2", token);
  await request(timeline + "&state=playing&time=94&sequence=1", token);
  await request(timeline + "&state=paused&time=30&sequence=3", token);
  expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 30 }] },
  });
});

test("sequenced restarts reject late updates and retired session IDs", async () => {
  const token = await approve();
  const tick = (time: number, sequence: number, session = "") =>
    request(
      `/:/timeline?ratingKey=101&state=playing&duration=100&time=${time}&sequence=${sequence}&session=${session}`,
      token,
    );
  const movie = async () => (await request("/library/metadata/101", token)).json();
  await tick(95, 2);
  await tick(3, 1);
  await tick(10, 3);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 10 }] },
  });
  await tick(9, 4);
  await tick(95, 2);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 9 }] },
  });
  await tick(95, 1, "first");
  await tick(89, 1, "second");
  await tick(95, 2, "first");
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 89 }] },
  });
});

test("a viewing counts once, and a scrobble during it counts one more", async () => {
  const token = await approve();
  const tick = (state: string, time: number) =>
    request(`/:/timeline?ratingKey=101&state=${state}&time=${time}&duration=100`, token);
  const mark = () => request("/:/scrobble?identifier=com.plexapp.plugins.library&key=101", token);
  const movie = async () => (await request("/library/metadata/101", token)).json();

  expect((await tick("playing", 90)).ok).toBe(true);
  expect((await mark()).ok).toBe(true);
  expect((await tick("stopped", 100)).ok).toBe(true);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 0 }] },
  });
  // Seeking back keeps the new place, and reaching the end from there is another view.
  await tick("playing", 50);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 50 }] },
  });
  await mark();
  await tick("playing", 92);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 4, viewOffset: 0 }] },
  });
});

/** What an untouched item holds after `steps`, each a report or a mark. */
const afterSteps = async (key: string, steps: readonly (readonly [string, number])[]) => {
  await request("/emulate/reset", "", "POST");
  const auth = await approve();
  for (const [state, time] of steps)
    // oxlint-disable-next-line no-await-in-loop
    await request(
      state === "scrobble"
        ? `/:/scrobble?identifier=com.plexapp.plugins.library&key=${key}`
        : `/:/timeline?ratingKey=${key}&state=${state}&time=${time}&duration=1000`,
      auth,
    );
  return (await request(`/library/metadata/${key}`, auth)).json();
};

const left = (viewCount: number, viewOffset: number) => ({
  MediaContainer: { Metadata: [{ viewCount, viewOffset }] },
});

test("views and places come out as on a real server", async () => {
  const mark = ["scrobble", 0] as const;
  const start = ["playing", 0] as const;
  const half = ["playing", 500] as const;
  const end = ["stopped", 1000] as const;
  // Untouched items: a film and a song. Each row was measured on a real server.
  const film = "102";
  const song = "403";
  const same = [
    [[start, half, end], left(1, 0)],
    [[start, half, end, end], left(1, 0)],
    [[start, half, end, start, half, end], left(2, 0)],
    [[start, ["playing", 1], end], left(1, 0)],
    [[start, half, ["playing", 900], mark, end], left(2, 0)],
    // Nothing was heard of it between its start and its end.
    [[end], left(0, 0)],
    [[start, end], left(0, 0)],
    [[["stopped", 400]], left(0, 400)],
    [[["stopped", 400], end], left(1, 0)],
  ] as const;
  const films = [
    [[["stopped", 950]], left(0, 0)],
    [[start, half, ["playing", 870]], left(0, 870)],
    [[start, half, ["playing", 920]], left(1, 0)],
    [[start, half, ["playing", 950], ["playing", 300]], left(1, 300)],
    [[start, half, ["playing", 950], ["playing", 300], ["playing", 950], end], left(2, 0)],
  ] as const;
  // Audio keeps its place almost to the end. A mark drops it, and a later report brings it back.
  const songs = [
    [[["stopped", 950]], left(0, 950)],
    [[half, ["stopped", 970]], left(0, 970)],
    [[half, ["stopped", 991]], left(1, 0)],
    [[half, ["playing", 900], mark, ["stopped", 940]], left(1, 940)],
  ] as const;
  const rows = [
    ...[...same, ...films].map((row) => [film, ...row] as const),
    ...[...same, ...songs].map((row) => [song, ...row] as const),
  ];
  for (const [key, steps, expected] of rows)
    // oxlint-disable-next-line no-await-in-loop
    expect(await afterSteps(key, steps)).toMatchObject(expected);
});

test("a new Plex session retires the one before it", async () => {
  const token = await approve();
  const tick = (id: string, time: number) =>
    request(
      `/:/timeline?ratingKey=101&state=playing&time=${time}&duration=100&X-Plex-Session-Identifier=${id}`,
      token,
    );
  await tick("first", 50);
  await tick("first", 91);
  await tick("next", 40);
  await tick("first", 91);
  expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 40 }] },
  });
  await tick("next", 90);
  expect(await (await request("/library/metadata/101", token)).json()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 0 }] },
  });
});

test("scrobble and unscrobble handle both verbs and reject malformed updates", async () => {
  const token = await approve();
  const mark = (action: string, method: string) =>
    request(`/:/${action}?identifier=com.plexapp.plugins.library&key=101`, token, method);
  const movie = async () => (await request("/library/metadata/101", token)).json();
  expect((await mark("scrobble", "GET")).ok).toBe(true);
  expect((await mark("scrobble", "POST")).ok).toBe(true);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 2, viewOffset: 0 }] },
  });
  expect((await mark("unscrobble", "POST")).ok).toBe(true);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 0, viewOffset: 0 }] },
  });
  expect((await mark("scrobble", "POST")).ok).toBe(true);
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 1, viewOffset: 0 }] },
  });
  expect((await mark("unscrobble", "GET")).ok).toBe(true);
  expect((await request("/:/timeline?ratingKey=101&state=playing&time=2&duration=10")).status).toBe(
    401,
  );
  expect((await request("/:/scrobble?key=101&identifier=wrong", token)).status).toBe(400);
  expect(
    (await request("/:/scrobble?key=999&identifier=com.plexapp.plugins.library", token)).status,
  ).toBe(404);
  await Promise.all(
    [
      "state=invalid&time=10&duration=10",
      "state=playing&time=-1&duration=10",
      "state=playing&time=1&duration=10&sequence=-1",
      "state=stopped&time=1&duration=0",
      "state=playing&duration=1",
    ].map(async (query) => {
      expect((await request(`/:/timeline?ratingKey=101&${query}`, token)).status).toBe(400);
    }),
  );
  expect(await movie()).toMatchObject({
    MediaContainer: { Metadata: [{ viewCount: 0, viewOffset: 0 }] },
  });
});

test("search groups matching titles across the catalog", async () => {
  const token = await approve();
  const search = async (query: string) =>
    (await request("/hubs/search?query=" + query, token)).json();
  expect(await search("ORbit")).toMatchObject({
    MediaContainer: {
      size: 3,
      Hub: [
        { type: "show", title: "TV Shows", size: 1, Metadata: [{ title: "Orbital" }] },
        // Three of each kind, as nobody asked for more.
        { type: "episode", title: "Episodes", size: 3, Metadata: { length: 3 } },
        { type: "collection", size: 0 },
      ],
    },
  });
  await Promise.all(
    [
      ["First", "movie"],
      ["Harmonic", "track"],
      ["Aperture", "photo"],
      ["Multiplex", "channel"],
    ].map(async ([query, type]) => {
      expect(await search(query ?? "")).toMatchObject({
        MediaContainer: {
          Hub: [
            { type, size: 1 },
            { type: "collection", size: 0 },
          ],
        },
      });
    }),
  );
  expect(await search("absent")).toEqual({
    MediaContainer: { size: 1, Hub: [{ type: "collection", title: "Collections", size: 0 }] },
  });
});

test("search answers with as many of each kind as it is asked for", async () => {
  const token = await approve();
  const sizes = async (query: string) =>
    S.decodeUnknownSync(
      S.Struct({
        MediaContainer: S.Struct({ Hub: S.Array(S.Struct({ type: S.String, size: S.Int })) }),
      }),
    )(await (await request("/hubs/search?query=" + query, token)).json()).MediaContainer.Hub.map(
      (hub) => [hub.type, hub.size],
    );
  expect(await sizes("orbit&limit=20")).toEqual([
    ["show", 1],
    ["episode", 4],
    ["collection", 0],
  ]);
  expect(await sizes("orbit&limit=1")).toContainEqual(["episode", 1]);
  // People come once for each library, and each entry counts.
  expect(await sizes("ana%20reyes&limit=1")).toContainEqual(["actor", 1]);
});

test("search always lists a collection hub and fills it only when asked to", async () => {
  const token = await approve();
  const search = async (query: string) =>
    (await request("/hubs/search?query=" + query, token)).json();
  const empty = {
    MediaContainer: { size: 1, Hub: [{ type: "collection", title: "Collections", size: 0 }] },
  };
  expect(await search("sci-fi%20classics")).toEqual(empty);
  expect(await search("sci-fi%20classics&includeCollections=0")).toEqual(empty);
  expect(await search("sci-fi%20classics&includeCollections=1")).toMatchObject({
    MediaContainer: {
      Hub: [
        {
          type: "collection",
          size: 1,
          Metadata: [{ ratingKey: "901", type: "collection", childCount: 2 }],
        },
      ],
    },
  });
  expect(await search("absent&includeCollections=1")).toEqual(empty);
});

test("stream selection requires authentication, persists per part and resets", async () => {
  const token = await approve();
  const path = "/library/parts/203?audioStreamID=3&subtitleStreamID=5&allParts=1";
  const stream = S.Struct({ id: S.Int, selected: S.optionalKey(S.Boolean) });
  const part = S.Struct({ Stream: S.Array(stream) });
  const media = S.Struct({ Part: S.Tuple([part]) });
  const entry = S.Struct({ Media: S.Tuple([media]) });
  const decode = S.decodeUnknownSync(
    S.Struct({ MediaContainer: S.Struct({ Metadata: S.Tuple([entry]) }) }),
  );
  const selected = async (key: string, auth = token) => {
    const response = await request(`/library/metadata/${key}`, auth);
    const { MediaContainer } = decode(await response.json());
    const { Stream } = MediaContainer.Metadata[0].Media[0].Part[0];
    return Stream.filter((s) => s.selected).map((s) => s.id);
  };
  expect((await request(path, "", "PUT")).status).toBe(401);
  expect((await request("/library/parts/999?audioStreamID=3", token, "PUT")).status).toBe(404);
  expect((await request(path, token, "PUT")).status).toBe(200);
  expect(await selected("203")).toEqual([1, 3, 5]);
  expect(await selected("101")).toEqual([1, 2]);
  const invalid = "/library/parts/203?audioStreamID=2&subtitleStreamID=3";
  expect((await request(invalid, token, "PUT")).status).toBe(400);
  expect(await selected("203")).toEqual([1, 3, 5]);
  expect((await request("/library/parts/203?subtitleStreamID=0", token, "PUT")).status).toBe(200);
  expect(await selected("203")).toEqual([1, 3]);
  expect((await request("/emulate/reset", "", "POST")).ok).toBe(true);
  expect(await selected("203", await approve())).toEqual([1, 2]);
});

test("sections sort before paging and episodes expose streams, art and markers", async () => {
  const token = await approve();
  const page = await fetch(new URL("/library/sections/5/all?sort=titleSort:asc", server.url), {
    headers: { "X-Plex-Token": token, "X-Plex-Container-Start": "1", "X-Plex-Container-Size": "1" },
  });
  expect(await page.json()).toMatchObject({
    MediaContainer: { size: 1, offset: 1, totalSize: 4, Metadata: [{ title: "Harbor Walk" }] },
  });
  const read = async (path: string) => (await request(path, token)).json();
  expect(
    await read(
      "/library/sections/5/all?sort=title:desc&X-Plex-Container-Start=3&X-Plex-Container-Size=5",
    ),
  ).toMatchObject({
    MediaContainer: { size: 1, totalSize: 4, offset: 3, Metadata: [{ title: "Aperture" }] },
  });
  expect((await request("/library/sections/1/all?X-Plex-Container-Size=-1", token)).status).toBe(
    400,
  );
  expect(
    await read("/library/sections/1/all?sort=year:desc&X-Plex-Container-Size=1"),
  ).toMatchObject({
    MediaContainer: { size: 1, totalSize: 2, Metadata: [{ title: "Afterglow" }] },
  });
  expect(
    await read("/library/sections/1/all?sort=addedAt:desc&X-Plex-Container-Size=1"),
  ).toMatchObject({
    MediaContainer: { size: 1, totalSize: 2, Metadata: [{ title: "First Light" }] },
  });
  expect(await read("/library/metadata/201/children")).toMatchObject({
    MediaContainer: { Metadata: [{ ratingKey: "202" }, { ratingKey: "205" }] },
  });
  const Marker = [
    { type: "intro", startTimeOffset: 5000, endTimeOffset: 45000 },
    { type: "credits", startTimeOffset: 100000, endTimeOffset: 120000 },
  ];
  expect(await read("/library/metadata/205/children?includeMarkers=1")).toMatchObject({
    MediaContainer: {
      Metadata: [
        {
          ratingKey: "206",
          grandparentThumb: "/library/metadata/201/thumb/1700000000",
          grandparentArt: "/library/metadata/201/thumb/1700000000",
          Marker,
        },
        { ratingKey: "207", Marker },
      ],
    },
  });
  expect(await read("/library/metadata/101")).toMatchObject({
    MediaContainer: {
      Metadata: [
        {
          Marker,
          Media: [
            {
              Part: [
                {
                  Stream: [
                    { streamType: 1, codec: "h264", height: 1080 },
                    { streamType: 2, codec: "ac3", language: "English", channels: 6 },
                    { streamType: 2, codec: "aac", language: "Japanese", channels: 2 },
                    { streamType: 3, codec: "srt", language: "English" },
                    { streamType: 3, forced: true },
                  ],
                },
              ],
            },
          ],
        },
      ],
    },
  });
  expect(await read("/livetv/epg/channels")).toMatchObject({
    MediaContainer: {
      Channel: [{ key: "301", title: "Multiplex TV", channelVcn: "1", callSign: "MPX" }],
    },
  });
});

test("leaving a room takes out only whoever asks, and the room ends with the last of them", async () => {
  const [host, guest] = [await approve(), await approve()];
  const start = async () =>
    `/rooms/${
      S.decodeUnknownSync(RoomId)(
        await (await request("/rooms", host, "POST", { users: [2] })).json(),
      ).id
    }`;
  const ask = async (path: string, token: string, method = "GET") =>
    (await request(path, token, method)).status;

  const first = await start();
  expect(await ask(first, guest, "DELETE")).toBe(204);
  expect(await ask(first, guest)).toBe(403);
  expect(await ask(first, guest, "DELETE")).toBe(404);
  expect(await (await request("/rooms", guest)).json()).toEqual({ rooms: [] });
  expect(await (await request(first, host)).json()).toMatchObject({ users: [{ id: 1 }] });
  expect(await ask(first, host, "DELETE")).toBe(204);
  expect(await ask(first, host)).toBe(404);

  const second = await start();
  expect(await ask(second, host, "DELETE")).toBe(204);
  expect(await ask(second, host)).toBe(403);
  expect(await (await request(second, guest)).json()).toMatchObject({ users: [{ id: 2 }] });
  expect(await ask(second, guest, "DELETE")).toBe(204);
  expect(await ask(second, guest)).toBe(404);
});

test("the host invites Plex friends into an existing room; SyncPlay takes List and Set.file", async () => {
  const host = await approve();
  const friend = await approve();
  const room = S.decodeUnknownSync(S.Struct({ id: S.String }))(
    await (await request("/rooms", host, "POST", { title: "Together" })).json(),
  );
  const path = `/rooms/${room.id}/invite`;
  expect((await request(path, friend, "POST", { users: [2] })).status).toBe(403);
  expect((await request(path, host, "POST", { users: [] })).status).toBe(400);
  expect((await request(path, host, "POST", { users: ["x"] })).status).toBe(400);
  expect(await (await request(path, host, "POST", { users: [2] })).json()).toMatchObject({
    users: [{ id: 1 }, { id: 2 }],
  });
  expect(await (await request("/rooms", friend)).json()).toMatchObject({ rooms: [room] });
  const guest = await client("guest", room.id, friend);
  guest.send({
    Set: { file: { name: JSON.stringify({ ads: { playing: false }, uri: "server://pms/1" }) } },
  });
  guest.send({ List: {} });
  expect(await guest.next("List")).toMatchObject({ [room.id]: { guest: { isReady: null } } });
  guest.socket.close();
});

test("removeFromContinueWatching, section hubs, collections, playlists, watchlist, and community friends", async () => {
  const token = await approve();

  // Remove from Continue Watching
  const cwBefore = await (await request("/hubs/continueWatching", token)).json();
  expect(cwBefore).toMatchObject({ MediaContainer: { Metadata: [{ ratingKey: "101" }] } });
  expect(
    (await request("/actions/removeFromContinueWatching?ratingKey=101", token, "PUT")).status,
  ).toBe(200);
  const cwAfter = await (await request("/hubs/continueWatching", token)).json();
  expect(cwAfter).toMatchObject({ MediaContainer: { size: 0, Metadata: [] } });

  // The tabs of each library
  const tabbed = expect.arrayContaining([
    expect.objectContaining({
      id: "5",
      Pivot: ["recommended", "library", "playlists"].map((id) => expect.objectContaining({ id })),
    }),
  ]);
  expect(await (await request("/media/providers", token)).json()).toMatchObject({
    MediaContainer: {
      MediaProvider: [{ Feature: [{ Directory: tabbed }, { type: "search" }] }],
    },
  });

  // Section hubs
  const hubsRes = await request("/hubs/sections/1?count=5", token);
  expect(hubsRes.status).toBe(200);
  expect(await hubsRes.json()).toMatchObject({
    MediaContainer: { Hub: [{ hubIdentifier: "movie.recentlyadded.1", more: false }] },
  });
  expect(await (await request("/hubs/sections/1?count=1", token)).json()).toMatchObject({
    MediaContainer: { Hub: [{ hubIdentifier: "movie.recentlyadded.1", size: 1, more: true }] },
  });

  // Collections + children
  const colsRes = await request("/library/sections/1/collections", token);
  expect(colsRes.status).toBe(200);
  expect(await colsRes.json()).toMatchObject({
    MediaContainer: { Metadata: [{ ratingKey: "901", title: "Sci-Fi Classics" }] },
  });
  const colChildren = await request("/library/collections/901/children", token);
  expect(colChildren.status).toBe(200);
  expect(await colChildren.json()).toMatchObject({
    MediaContainer: { size: 2, Metadata: [{ ratingKey: "101" }, { ratingKey: "102" }] },
  });

  // Playlists list, create, add, items, delete
  const plList = await request("/playlists", token);
  expect(plList.status).toBe(200);
  expect(await plList.json()).toMatchObject({
    MediaContainer: { Metadata: [{ ratingKey: "801", title: "Friday Night" }] },
  });
  const created = await (
    await request(
      "/playlists?type=video&title=Weekend&smart=0&uri=server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/101",
      token,
      "POST",
    )
  ).json();
  const createdSchema = S.Struct({
    MediaContainer: S.Struct({ Metadata: S.Array(S.Struct({ ratingKey: S.String })) }),
  });
  const newPlKey =
    S.decodeUnknownSync(createdSchema)(created).MediaContainer.Metadata[0]?.ratingKey;
  expect(newPlKey).toBeDefined();
  expect(
    (
      await request(
        `/playlists/${newPlKey}/items?uri=server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/102`,
        token,
        "PUT",
      )
    ).status,
  ).toBe(200);
  expect(await (await request(`/playlists/${newPlKey}/items`, token)).json()).toMatchObject({
    MediaContainer: { size: 2 },
  });
  expect(await (await request(`/playlists/${newPlKey}`, token)).json()).toMatchObject({
    MediaContainer: { size: 1, Metadata: [{ title: "Weekend", leafCount: 2 }] },
  });
  expect((await request("/playlists/9999", token)).status).toBe(404);

  // Rename, and move by the numbers its entries have there
  expect((await request(`/playlists/${newPlKey}?title=Sunday`, token, "PUT")).status).toBe(200);
  expect((await request(`/playlists/${newPlKey}?title=`, token, "PUT")).status).toBe(400);
  const listed = S.Struct({
    MediaContainer: S.Struct({
      Metadata: S.Array(S.Struct({ ratingKey: S.String, playlistItemID: S.Int })),
    }),
  });
  const entries = async () =>
    S.decodeUnknownSync(listed)(await (await request(`/playlists/${newPlKey}/items`, token)).json())
      .MediaContainer.Metadata;
  const [first, second] = await entries();
  const move = async (id: number | undefined, after = "") =>
    (await request(`/playlists/${newPlKey}/items/${id}/move${after}`, token, "PUT")).status;
  expect(await move(second?.playlistItemID)).toBe(200);
  expect(await entries()).toMatchObject([{ ratingKey: "102" }, { ratingKey: "101" }]);
  expect(await move(second?.playlistItemID, `?after=${first?.playlistItemID}`)).toBe(200);
  expect(await entries()).toMatchObject([{ ratingKey: "101" }, { ratingKey: "102" }]);
  expect(await move(first?.playlistItemID, "?after=1")).toBe(404);
  const taken = `/playlists/${newPlKey}/items/${first?.playlistItemID}`;
  expect((await request(taken, token, "DELETE")).status).toBe(200);
  expect(await entries()).toMatchObject([{ ratingKey: "102" }]);
  expect((await request(taken, token, "DELETE")).status).toBe(404);
  expect((await request(`/playlists/${newPlKey}`, token, "DELETE")).status).toBe(200);

  // Discover Watchlist
  expect(await (await request("/library/sections/watchlist/all", token)).json()).toMatchObject({
    MediaContainer: { librarySectionID: "watchlist", Metadata: [{ ratingKey: "102" }] },
  });
  expect((await request("/actions/addToWatchlist?ratingKey=101", token, "PUT")).status).toBe(200);
  expect(await (await request("/library/sections/watchlist/all", token)).json()).toMatchObject({
    MediaContainer: { size: 2 },
  });
  expect((await request("/actions/removeFromWatchlist?ratingKey=101", token, "PUT")).status).toBe(
    200,
  );
  expect(await (await request("/library/sections/watchlist/all", token)).json()).toMatchObject({
    MediaContainer: { size: 1 },
  });

  // Community Friends GraphQL
  const gqlRes = await request("/community/api", token, "POST", {
    query: "query GetAllFriends { allFriendsV2 { user { idRaw } } }",
  });
  expect(gqlRes.status).toBe(200);
  expect(await gqlRes.json()).toMatchObject({
    data: {
      allFriendsV2: [{ user: { idRaw: 81 } }, { user: { idRaw: 83, displayName: "Jordan" } }],
    },
  });

  // Per-user playlist isolation + Watchlist pagination
  const other = await approve();
  const mine = await (
    await request(
      "/playlists?type=video&title=Private&smart=0&uri=server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/101",
      token,
      "POST",
    )
  ).json();
  const privateKey = S.decodeUnknownSync(createdSchema)(mine).MediaContainer.Metadata[0]?.ratingKey;
  expect(privateKey).toBeDefined();
  expect((await request(`/playlists/${privateKey}`, other, "DELETE")).status).toBe(404);
  expect((await request(`/playlists/${privateKey}/items`, token)).status).toBe(200);
  expect((await request("/actions/addToWatchlist?ratingKey=101", token, "PUT")).status).toBe(200);
  expect(
    await (
      await request(
        "/library/sections/watchlist/all?X-Plex-Container-Start=1&X-Plex-Container-Size=1",
        token,
      )
    ).json(),
  ).toMatchObject({
    MediaContainer: { offset: 1, totalSize: 2, size: 1, Metadata: [{ ratingKey: "102" }] },
  });
});

const decodePin = S.decodeUnknownSync(S.Struct({ id: S.Int, authToken: S.NullOr(S.String) }));
const decodeBegun = S.decodeUnknownSync(
  S.Struct({ MediaContainer: S.Struct({ Metadata: S.Array(S.Struct({ ratingKey: S.String })) }) }),
);
const decodeServers = S.decodeUnknownSync(
  S.Array(S.Struct({ name: S.String, clientIdentifier: S.String, accessToken: S.String })),
);

test("the stress fixture's shared server answers as itself with its own token", async () => {
  const stress = startEmulator(0, { fixture: "stress" });
  try {
    const at = (path: string, token: string, method = "GET") =>
      fetch(new URL(path, stress.url), { method, headers: { "X-Plex-Token": token } });
    const pin = decodePin(await (await at("/api/v2/pins", "", "POST")).json());
    const { authToken } = decodePin(
      await (await at(`/emulate/pins/${pin.id}/approve`, "", "POST")).json(),
    );
    const servers = decodeServers(await (await at("/api/v2/resources", authToken ?? "")).json());
    const archive = servers.find((entry) => entry.name === "Multiplex Archive");
    expect(archive).toBeDefined();
    const token = archive?.accessToken ?? "";
    expect(await (await at("/identity", token)).json()).toMatchObject({
      MediaContainer: { machineIdentifier: archive?.clientIdentifier },
    });
    expect((await at("/library/sections", token)).status).toBe(200);
    expect((await at("/library/sections", "archive.made-up")).status).toBe(401);
    // What is watched there stays there, and a list can be kept to some libraries.
    const begun = async (as: string, query = "") =>
      decodeBegun(
        await (await at(`/hubs/continueWatching${query}`, as)).json(),
      ).MediaContainer.Metadata.map(({ ratingKey }) => ratingKey);
    expect(await begun(token)).toEqual(["104", "213", "101"]);
    await at("/actions/removeFromContinueWatching?ratingKey=104", token, "PUT");
    expect(await begun(token)).toEqual(["213", "101"]);
    expect(await begun(token, "?contentDirectoryID=1")).toEqual(["101"]);
    expect(await begun(token, "?contentDirectoryID=1,2")).toEqual(["213", "101"]);
    expect(await begun(authToken ?? "")).toEqual(["104", "213", "101"]);
  } finally {
    await stress.stop();
  }
});

const decodeCounts = S.decodeUnknownSync(
  S.Struct({
    MediaContainer: S.Struct({
      Metadata: S.Array(
        S.Struct({ ratingKey: S.String, leafCount: S.Int, viewedLeafCount: S.Int }),
      ),
    }),
  }),
);

test("shows and seasons count their watched episodes", async () => {
  const token = await approve();
  const seasons = async () =>
    decodeCounts(await (await request("/library/metadata/201/children", token)).json())
      .MediaContainer.Metadata[0];
  expect(await seasons()).toMatchObject({ viewedLeafCount: 0 });
  await request("/:/scrobble?identifier=com.plexapp.plugins.library&key=203", token);
  expect(await seasons()).toMatchObject({ viewedLeafCount: 1 });
  const shows = decodeCounts(await (await request("/library/sections/2/all?type=2", token)).json())
    .MediaContainer.Metadata;
  expect(shows.find((show) => show.ratingKey === "201")?.viewedLeafCount).toBe(1);
});

test("pages Continue Watching, related titles, leaves and letters as a real server does", async () => {
  const token = await approve();
  const get = async (path: string) => (await request(path, token)).json();
  await request("/:/timeline?ratingKey=101&state=paused&time=20000&duration=120000", token);
  expect(
    await get("/hubs/continueWatching/items?X-Plex-Container-Start=0&X-Plex-Container-Size=1"),
  ).toMatchObject({ MediaContainer: { totalSize: 1, Metadata: [{ ratingKey: "101" }] } });
  expect(await get("/library/metadata/101/related")).toMatchObject({
    MediaContainer: { Hub: [{ Metadata: [{ ratingKey: "102" }] }] },
  });
  expect(await get("/library/metadata/201/allLeaves?X-Plex-Container-Size=1")).toMatchObject({
    MediaContainer: { totalSize: 4, Metadata: [{ ratingKey: "203" }] },
  });
  expect(await get("/library/sections/1/firstCharacter?type=1")).toMatchObject({
    MediaContainer: {
      Directory: [
        { title: "A", size: 1 },
        { title: "F", size: 1 },
      ],
    },
  });
});

test("tunes a channel by its guide key and streams the session through the transcoder", async () => {
  const token = await approve();
  const tune = async (key: string) =>
    (await request(`/livetv/dvrs/1/channels/${key}/tune`, token, "POST")).json();
  expect(await tune("1")).toMatchObject({
    MediaContainer: { message: expect.stringContaining("Could not tune") },
  });
  const tuned = await tune("301");
  const key = tuned.MediaContainer.MediaSubscription[0].MediaGrabOperation[0].Metadata.key;
  expect(key).toStartWith("/livetv/sessions/");
  const query = `path=${encodeURIComponent(key)}&session=live`;
  await request(`/video/:/transcode/universal/decision?${query}`);
  const playlist = await (await request(`/video/:/transcode/universal/start.m3u8?${query}`)).text();
  expect(playlist).not.toContain("#EXT-X-ENDLIST");
  expect((await request(`${key}/index.m3u8`, token)).status).toBe(404);
  const unknown = `${query}&X-Plex-Platform=linux`;
  expect((await request(`/video/:/transcode/universal/start.m3u8?${unknown}`)).status).toBe(400);
});

test("a tuned channel holds its tuner until it is reported stopped, in a window of its own", async () => {
  const token = await approve();
  const provider = "/tv.plex.providers.epg.xmltv:73";
  const tune = async () => {
    const reply = await (await request("/livetv/dvrs/1/channels/301/tune", token, "POST")).json();
    return reply.MediaContainer.MediaSubscription[0].MediaGrabOperation[0].Metadata;
  };
  const listed = async (path: string) =>
    (await (await request(path, token)).json()).MediaContainer.Metadata;
  const session = await tune();
  const [airing] = await listed(`${provider}/grid?type=1,4`);
  expect(session.ratingKey).not.toBe(airing.ratingKey);
  expect(session.Media[0].endsAt - session.Media[0].beginsAt).toBe(300);
  expect(airing.Media[0].endsAt - airing.Media[0].beginsAt).toBe(1800);
  // The same device gets the same session, not a second tuner.
  expect((await tune()).key).toBe(session.key);
  expect(await listed("/livetv/sessions")).toHaveLength(1);
  const report = (state: string) =>
    request(
      `/:/timeline?ratingKey=${session.ratingKey}&key=${encodeURIComponent(session.key)}&state=${state}&time=1&duration=2`,
      token,
    );
  expect((await report("playing")).status).toBe(200);
  expect(await listed("/livetv/sessions")).toHaveLength(1);
  await report("stopped");
  expect(await listed("/livetv/sessions")).toHaveLength(0);
});

test("the grid's date is a day in UTC", async () => {
  const token = await approve();
  const on = async (offsetDays: number) => {
    const date = new Date(Date.now() + offsetDays * 86_400_000).toISOString().slice(0, 10);
    const path = `/tv.plex.providers.epg.xmltv:73/grid?channelGridKey=301&date=${date}`;
    return (await (await request(path, token)).json()).MediaContainer.size;
  };
  expect(await on(0)).toBe(1);
  expect(await on(2)).toBe(0);
});

const bytes = async (answer: Response) => (await answer.bytes()).length;

test("a stopped report breaks off the files an account is being sent, and only those", async () => {
  const [mine, other] = await Promise.all([approve(), approve()]);
  const listed = await (await request("/library/metadata/402/children", mine)).json();
  const [song] = S.decodeUnknownSync(Songs)(listed).MediaContainer.Metadata;
  const path = song?.Media[0]?.Part[0]?.key ?? "";
  expect(path).toStartWith("/library/parts/403/");
  expect((await request(path)).status).toBe(401);
  const open = (token: string, range = "bytes=0-") =>
    fetch(new URL(path, server.url), { headers: { "X-Plex-Token": token, Range: range } });
  const report = (state: string, token: string) =>
    request(`/:/timeline?ratingKey=101&state=${state}&time=5&duration=120000`, token);
  const whole = await bytes(await request(path, mine));

  await request("/emulate/fault", "", "POST", { pieceMs: 20 });
  // The report is about a film, and the file is a song's.
  const [cut, theirs] = await Promise.all([open(mine), open(other)]);
  expect(cut.headers.get("Content-Range")).toBe(`bytes 0-${whole - 1}/${whole}`);
  const cutOff = bytes(cut).then(
    () => "whole",
    () => "cut",
  );
  await report("stopped", mine);
  expect(await cutOff).toBe("cut");
  expect(await bytes(theirs)).toBe(whole);

  // Opened after the answer it is whole, and a pause does it no harm.
  const next = await open(mine);
  await report("paused", mine);
  expect(await bytes(next)).toBe(whole);
  // As is the rest of one that was cut, which clients go on with.
  const rest = await open(mine, "bytes=8192-");
  expect(rest.status).toBe(206);
  expect(await bytes(rest)).toBe(whole - 8192);
  expect((await open(mine, `bytes=${whole}-`)).status).toBe(416);
});

test("the rest of a file that was replaced is the rest of the new one, whatever If-Range says", async () => {
  const token = await approve();
  const key = "/library/parts/403/1700000000/file.mp3";
  const open = (headers: Record<string, string> = {}) =>
    fetch(new URL(key, server.url), { headers: { "X-Plex-Token": token, ...headers } });
  const first = await open();
  const [etag, date] = [first.headers.get("ETag") ?? "", first.headers.get("Last-Modified") ?? ""];
  expect(etag).toMatch(/^"/);
  const whole = await bytes(first);
  const rest = () => open({ Range: "bytes=1000-", "If-Range": etag });
  const same = await rest();
  expect([same.headers.get("ETag"), same.headers.get("Last-Modified")]).toEqual([etag, date]);

  const replace = (body: object) => request("/emulate/replace", "", "POST", body);
  expect((await replace({ key })).status).toBe(200);
  const other = await rest();
  expect(other.status).toBe(206);
  expect(other.headers.get("Content-Range")).toBe(`bytes 1000-${whole - 1}/${whole}`);
  expect(other.headers.get("ETag")).not.toBe(etag);
  expect(other.headers.get("Last-Modified")).not.toBe(date);
  expect(new Set(await other.bytes())).toEqual(new Set([2]));

  await replace({ key, bytes: 5000 });
  expect((await rest()).headers.get("Content-Range")).toBe("bytes 1000-4999/5000");
  expect((await replace({ key: "/library/parts/101/file.mkv" })).status).toBe(404);
  expect((await replace({ key, bytes: 0 })).status).toBe(400);
  await request("/emulate/reset", "", "POST");
});
