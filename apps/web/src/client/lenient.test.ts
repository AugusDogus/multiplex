import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result, Schema as S } from "effect";
import type { Session } from "./auth";
import { ClientIdentity, Endpoints } from "./config";
import { Discovery, type VerifiedServer } from "./discovery";
import { Friends } from "./home";
import { DecodeError, ItemNotFound } from "./errors";
import { createWebClient } from "./index";
import { Lenient } from "./lenient";
import { Library } from "./library";

const client = createWebClient({
  endpoints: Endpoints.live(),
  identity: ClientIdentity.make("lenient-test"),
});
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};
const session: Session = {
  user: { id: 1, uuid: "u", username: "me", title: "me" },
  token: "account-token",
};

let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});

/** Answers every request with `body`. */
function answer(body: unknown) {
  restore?.();
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(() => Promise.resolve(Response.json(body)), {
      preconnect: globalThis.fetch.preconnect,
    }),
  );
  restore = () => spy.mockRestore();
}
const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const inside = (name: string) => (rows: unknown) => ({ MediaContainer: { [name]: rows } });
const title = (key: string, extra: object = {}) => ({
  ratingKey: key,
  key: `/library/metadata/${key}`,
  type: "movie",
  title: `Title ${key}`,
  ...extra,
});
const keysOf = (items: readonly { readonly ratingKey: string }[]) => items.map((i) => i.ratingKey);
const odd = { odd: true };

/** Rows "1", "2" and "3" of one kind; "2" has an odd detail, and the others none. */
const titles = [title("1"), title("2", { year: odd, thumb: null }), title("3")];
const section = { kind: "movies", section: { key: "1", type: "movie", title: "Films" } } as const;

type List = {
  readonly rows: readonly unknown[];
  /** The whole answer around `rows`. */
  readonly around: (rows: unknown) => unknown;
  readonly read: Effect.Effect<readonly string[], unknown>;
};
const ofTitles = (
  read: Effect.Effect<readonly { readonly ratingKey: string }[], unknown>,
): List => ({
  rows: titles,
  around: inside("Metadata"),
  read: read.pipe(Effect.map(keysOf)),
});
const ofHub = (read: List["read"]): List => ({
  rows: titles,
  around: (rows) =>
    inside("Hub")([
      { hubIdentifier: "h", type: odd, title: "Hub", key: 7, Metadata: rows },
      { title: odd, Metadata: "none" },
    ]),
  read,
});
const named = (id: string, extra: object = {}) => ({ key: id, title: `Name ${id}`, ...extra });

const lists: Record<string, List> = {
  "a library's newest": ofTitles(Library.items(client.ctx, server, "1")),
  children: ofTitles(client.children(server, "9")),
  songs: ofTitles(client.songs(server, "9")),
  "a collection": ofTitles(client.collectionItems(server, "9")),
  "a playlist": ofTitles(client.playlistItems(server, "9")),
  "what somebody is in": ofTitles(
    client.appearances(server, "5", [section]).pipe(Effect.map((found) => found.movies)),
  ),
  "the watchlist": ofTitles(client.watchlist(session)),
  collections: ofTitles(client.collections(server, "1")),
  "On Deck": ofTitles(client.continueWatching(server)),
  "a long list": {
    ...ofTitles(Effect.succeed([])),
    read: client
      .page(server, "1", { start: 0, size: 60, query: { filters: {} } })
      .pipe(
        Effect.map(({ rows }) =>
          rows.flatMap((row) => (row.kind === "Title" ? [row.item.ratingKey] : [])),
        ),
      ),
  },
  "Continue Watching": ofHub(client.continueWatching(server).pipe(Effect.map(keysOf))),
  search: ofHub(
    client
      .search(server, "x")
      .pipe(Effect.map(({ groups }) => groups.flatMap((g) => keysOf(g.items)))),
  ),
  "the rows of Home": ofHub(
    client.homeHubs(server).pipe(Effect.map((hubs) => hubs.flatMap((hub) => keysOf(hub.items)))),
  ),
  "the rows of a library": ofHub(
    client
      .sectionHubs(server, "1")
      .pipe(Effect.map((hubs) => hubs.flatMap((hub) => keysOf(hub.items)))),
  ),
  "people that search finds": {
    rows: ["1", "2", "3"].map((id) => ({
      tag: `Name ${id}`,
      key: `/library/sections/1/all?actor=${id}`,
      ...(id === "2" ? { thumb: odd } : {}),
    })),
    around: (rows) => inside("Hub")([{ type: "actor", Directory: rows }]),
    read: client
      .search(server, "x")
      .pipe(Effect.map(({ people }) => people.map(({ id }) => id ?? "none"))),
  },
  playlists: {
    rows: titles.map((row) => ({
      ...row,
      playlistType: "video",
      smart: "year" in row ? odd : "0",
    })),
    around: inside("Metadata"),
    read: client.playlists(server).pipe(Effect.map(keysOf)),
  },
  "libraries of a server": {
    rows: ["1", "2", "3"].map((id) => named(id, { type: "movie", thumb: odd })),
    around: inside("Directory"),
    read: client.sections(server).pipe(Effect.map((all) => all.map((s) => s.section.key))),
  },
  "values of a filter": {
    rows: [named("1"), named("2", { thumb: odd }), named("3")],
    around: inside("Directory"),
    read: client
      .filterValues(server, { filter: "genre", filterType: "string", key: "/g", title: "Genre" })
      .pipe(Effect.map((values) => values.map(({ key }) => key))),
  },
  categories: {
    rows: [named("1"), named("2", { thumb: odd }), named("3")],
    around: inside("Directory"),
    read: client.categories(server, "1").pipe(Effect.map((all) => all.map(({ key }) => key))),
  },
  "types of a library": {
    rows: ["1", "2", "3"].map((id) =>
      named(`/all?type=${id}`, {
        type: "movie",
        ...(id === "2" ? { Filter: [odd], Sort: 1 } : {}),
      }),
    ),
    around: (rows) => inside("Meta")({ Type: rows }),
    read: client
      .browseTypes(server, "1")
      .pipe(Effect.map((types) => types.map(({ id }) => id ?? "none"))),
  },
  rooms: {
    rows: ["1", "2", "3"].map((id) => ({
      id,
      title: `Room ${id}`,
      users: [{ id: 1, title: "me" }],
      ...(id === "2" ? { startsAt: odd, syncplayPort: "x" } : {}),
    })),
    around: (rows) => ({ rooms: rows }),
    read: client.rooms.list(session).pipe(Effect.map((rooms) => rooms.map(({ id }) => id))),
  },
  "profiles of a home": {
    rows: [1, 2, 3].map((id) => ({
      id,
      uuid: `u${id}`,
      title: `Name ${id}`,
      ...(id === 2 ? { thumb: null, admin: 1 } : {}),
    })),
    around: (users) => ({ id: 1, name: "Home", users }),
    read: client.home
      .users(session)
      .pipe(
        Effect.map((home) => (home.kind === "Home" ? home.users.map(({ id }) => String(id)) : [])),
      ),
  },
  friends: {
    rows: [1, 2, 3].map((id) => ({
      user: { idRaw: id, username: `name${id}`, ...(id === 2 ? { avatar: odd } : {}) },
    })),
    around: (allFriendsV2) => ({ data: { allFriendsV2 } }),
    read: Friends.community(client.ctx, session.token).pipe(
      Effect.map((all) => all.map(({ id }) => String(id))),
    ),
  },
};

describe("one odd row never hides the rest", () => {
  for (const [name, { rows, around, read }] of Object.entries(lists)) {
    test(name, async () => {
      answer(around([...rows.slice(0, 2), odd, 7, null, ...rows.slice(2)]));
      expect(await run(read)).toEqual(Result.succeed(["1", "2", "3"]));
    });
  }
});

describe("what is no such list at all is an error, not an empty one", () => {
  for (const [name, { around, read }] of Object.entries(lists)) {
    // A hub is itself a row, which may hold nothing that can be shown.
    const bodies = JSON.stringify(around("rows")).includes('"Hub"')
      ? [[], { MediaContainer: { Hub: "none" } }]
      : [[], around("none")];
    test(name, async () => {
      for (const body of bodies) {
        answer(body);
        const result = await run(read);
        expect(Result.isFailure(result) && result.failure).toBeInstanceOf(DecodeError);
      }
    });
  }
});

test("a server list with an odd address or detail still leads to the servers", async () => {
  const connection = { uri: server.uri, local: true, relay: false };
  const resource = (id: string, extra: object = {}) => ({
    name: id,
    provides: "server",
    clientIdentifier: id,
    connections: [connection],
    ...extra,
  });
  answer([
    resource("a", { product: null, presence: "yes", connections: [odd, connection] }),
    odd,
    resource("b"),
  ]);
  const found = Result.getOrThrow(await run(Discovery.resources(client.ctx, "token")));
  expect(found.map(({ name, connections }) => [name, connections])).toEqual([
    ["a", [connection]],
    ["b", [connection]],
  ]);
  answer({ resources: [] });
  const none = await run(Discovery.resources(client.ctx, "token"));
  expect(Result.isFailure(none) && none.failure).toBeInstanceOf(DecodeError);
});

test("somebody without a name stays in the room, which others have not left", async () => {
  const room = { id: "r", title: "Film", createdBy: 2 };
  for (const nameless of [{ id: 2 }, { id: 2, title: null }]) {
    answer({ rooms: [{ ...room, users: [{ id: 1, title: "me" }, nameless] }] });
    const [found] = Result.getOrThrow(await run(client.rooms.list(session)));
    expect(found?.users).toEqual([
      { id: 1, title: "me" },
      { id: 2, title: "Someone" },
    ]);
  }
});

test("a title's page opens and plays without the details that make no sense", async () => {
  const good = title("1", {
    Role: [{ tag: "Ana Reyes", role: "Captain" }],
    Marker: [{ type: "intro", startTimeOffset: 0, endTimeOffset: 9 }],
    Media: [
      {
        height: 1080,
        Part: [{ id: 5, key: "/p.mkv", Stream: [{ id: 7, streamType: 2, codec: "aac" }] }],
      },
    ],
  });
  answer(
    inside("Metadata")([
      odd,
      {
        ...good,
        rating: "great",
        Genre: "Drama",
        Role: [{ tag: "Ana Reyes", role: "Captain", id: "x" }, { role: "Nobody" }],
        Marker: [{ type: "credits" }, { type: "intro", startTimeOffset: 0, endTimeOffset: 9 }],
        Media: [
          {
            height: 1080,
            width: "wide",
            Part: [
              {
                id: 5,
                key: "/p.mkv",
                Stream: [
                  { id: 7, streamType: 2, codec: "aac", channels: "many" },
                  { id: "x", streamType: 3 },
                ],
              },
            ],
          },
        ],
      },
    ]),
  );
  const item = Result.getOrThrow(await run(client.details(server, "1")));
  expect<unknown>(item).toEqual(good);
  expect(Library.isPlayable(item)).toBe(true);
});

test("a title that is gone is told apart from one that cannot be read", async () => {
  answer(inside("Metadata")([]));
  const gone = await run(client.details(server, "1"));
  expect(Result.isFailure(gone) && gone.failure).toBeInstanceOf(ItemNotFound);
  answer(inside("Metadata")([{ title: "No number" }]));
  const unreadable = await run(client.details(server, "1"));
  expect(Result.isFailure(unreadable) && unreadable.failure).toBeInstanceOf(DecodeError);
});

test("the smallest thing that can go is what goes, and what is asked for is left as it was", () => {
  const decode = Lenient.decoder(
    S.Struct({
      name: S.String,
      tags: S.optionalKey(S.Array(S.Struct({ tag: S.String, n: S.optionalKey(S.Int) }))),
      best: S.optionalKey(S.Struct({ of: S.Struct({ n: S.Int }) })),
    }),
  );
  const raw = {
    name: "a",
    tags: [{ tag: "x", n: "1" }, { n: 2 }, { tag: "y", n: 3 }],
    best: { of: {} },
  };
  const before = structuredClone(raw);
  expect(decode(raw)).toEqual(
    Result.succeed({ name: "a", tags: [{ tag: "x" }, { tag: "y", n: 3 }] }),
  );
  expect(raw).toEqual(before);
  expect(Result.isFailure(decode({ tags: [] }))).toBe(true);
  expect(Result.isFailure(decode({ name: 1 }))).toBe(true);
});
