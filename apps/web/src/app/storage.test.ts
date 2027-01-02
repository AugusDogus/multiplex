import { afterEach, beforeEach, describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { awaitedToken } from "../client/access";
import { Endpoints } from "../client/config";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { CatalogCache, Ready, titleOn } from "./catalogCache";
import { PendingAuth } from "./pendingAuth";
import { type CatalogSnapshot, SessionFingerprint, Storage } from "./storage";

/** In-memory `localStorage`, so the real read/write paths run under bun:test. */
class MemoryStorage implements globalThis.Storage {
  readonly #items = new Map<string, string>();
  get length() {
    return this.#items.size;
  }
  clear() {
    this.#items.clear();
  }
  getItem(key: string) {
    return this.#items.get(key) ?? null;
  }
  key(index: number) {
    return Array.from(this.#items.keys())[index] ?? null;
  }
  removeItem(key: string) {
    this.#items.delete(key);
  }
  setItem(key: string, value: string) {
    this.#items.set(key, value);
  }
}

let memory = new MemoryStorage();
beforeEach(() => {
  memory = new MemoryStorage();
  Object.defineProperty(globalThis, "localStorage", { value: memory, configurable: true });
});
afterEach(() => {
  Reflect.deleteProperty(globalThis, "localStorage");
});

const movie: MediaItem = {
  ratingKey: "10",
  key: "/library/metadata/10",
  type: "movie",
  title: "First Light",
  thumb: "/library/metadata/10/thumb/1",
  Media: [{ Part: [{ key: "/library/parts/10/file.mkv" }] }],
};

const snapshot: CatalogSnapshot = {
  access: "Account",
  hubs: [],
  pivots: { "1": ["recommended", "library"] },
  user: { id: 1, uuid: "u-1", username: "alice", title: "Alice" },
  server: {
    name: "Multiplex Local",
    machineIdentifier: "pms-1",
    uri: "http://127.0.0.1:32401",
    local: true,
    relay: false,
  },
  libraries: [
    { kind: "movies", section: { key: "1", type: "movie", title: "Movies" }, items: [movie] },
  ],
  continueWatching: [{ ...movie, viewOffset: 60_000 }],
  pinned: [
    {
      key: "source--movies--pms-1--com.plexapp.plugins.library--1",
      sourceType: "movies",
      machineIdentifier: "pms-1",
      providerIdentifier: "com.plexapp.plugins.library",
      directoryID: "1",
      title: "Movies",
      directoryIcon: "/:/resources/movie.png",
    },
  ],
};
const live = { mode: "Live" } as const;
const token = "secret-token";
const account = SessionFingerprint.of(token);

test("the library last open comes back with its tab, filters and sort, and names its server", () => {
  const route = {
    kind: "Section",
    sectionKey: "4",
    pivot: "library",
    query: { sort: { key: "addedAt", direction: "desc" }, filters: { genre: "3" } },
  } as const;
  expect(Storage.library()).toBeUndefined();
  Storage.saveLibrary("pms-1", route);
  expect(Storage.library()).toEqual({ ...route, server: "pms-1" });
});

describe("catalog snapshot", () => {
  test("round-trips for the same sign-in scope only", () => {
    expect(Storage.saveCachedCatalog(live, account, snapshot, [token])).toBe("Saved");
    expect(Storage.cachedCatalog(live, account)).toEqual(snapshot);
    expect(
      Storage.cachedCatalog({ mode: "Emulator", origin: "http://127.0.0.1:32401" }, account),
    ).toBe(undefined);
  });

  test("emulator snapshots are pinned to their origin", () => {
    const local = { mode: "Emulator", origin: "http://127.0.0.1:32401" } as const;
    Storage.saveCachedCatalog(local, account, snapshot, [token]);
    expect(Storage.cachedCatalog(local, account)).toEqual(snapshot);
    expect(Storage.cachedCatalog({ mode: "Emulator", origin: "http://127.0.0.1:9" }, account)).toBe(
      undefined,
    );
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
  });

  test("corrupt JSON reads as absent and is removed", () => {
    memory.setItem("mpx.catalog", "{not json");
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
    expect(memory.getItem("mpx.catalog")).toBeNull();
  });

  test("schema-invalid snapshots read as absent: wrong version, kind or field types", () => {
    const valid = { version: 3, scope: live, session: account, ...snapshot };
    const invalid = [
      { ...valid, version: 4 },
      { ...valid, scope: { mode: "Cloud" } },
      { ...valid, user: { ...valid.user, id: "1" } },
      { ...valid, server: { ...valid.server, local: "yes" } },
      { ...valid, libraries: [{ ...snapshot.libraries[0], kind: "podcasts" }] },
      { ...valid, continueWatching: [{ title: "No key" }] },
      { ...valid, libraries: undefined },
    ];
    for (const entry of invalid) {
      memory.setItem("mpx.catalog", JSON.stringify(entry));
      expect(Storage.cachedCatalog(live, account)).toBeUndefined();
      expect(memory.getItem("mpx.catalog")).toBeNull();
    }
  });

  test("never persists a token: a payload carrying one is refused and nothing is kept", () => {
    Storage.saveCachedCatalog(live, account, snapshot, [token]);
    const leaky: CatalogSnapshot = {
      ...snapshot,
      continueWatching: [{ ...movie, thumb: `/photo?url=x&t=${token}` }],
    };
    expect(Storage.saveCachedCatalog(live, account, leaky, [token])).toBe("Refused");
    expect(memory.getItem("mpx.catalog")).toBeNull();
    const param: CatalogSnapshot = {
      ...snapshot,
      continueWatching: [{ ...movie, thumb: "/photo?X-Plex-Token=abc" }],
    };
    expect(Storage.saveCachedCatalog(live, account, param, [token])).toBe("Refused");
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
  });

  test("each profile has its own searches, and signing out forgets them all", () => {
    Storage.saveRecentSearches("augie", ["spring"]);
    Storage.saveRecentSearches("mika", ["charge"]);
    expect(Storage.recentSearches("augie")).toEqual(["spring"]);
    expect(Storage.recentSearches("mika")).toEqual(["charge"]);
    Storage.forget();
    expect(Storage.recentSearches("augie")).toEqual([]);
  });

  test("sign-out forgets the session, the server choice and the snapshot", () => {
    Storage.saveSession({ mode: "Live", token });
    Storage.saveServer("pms-1");
    Storage.saveCachedCatalog(live, account, snapshot, [token]);
    Storage.forget();
    expect(Storage.session()).toBeUndefined();
    expect(Storage.server()).toBeUndefined();
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
    expect(memory.length).toBe(0);
  });

  test("a profile that comes back gets its last Home, under its new sign-in only", () => {
    Storage.saveSession({ mode: "Live", token });
    Storage.saveCachedCatalog(live, account, snapshot, [token]);
    const other = SessionFingerprint.of("another-profile");
    Storage.switchCatalog("u-2", other);
    expect(Storage.cachedCatalog(live, other)).toBeUndefined();
    expect(Storage.session()).toEqual({ mode: "Live", token });
    const again = SessionFingerprint.of("signed-in-again");
    Storage.switchCatalog("u-1", again);
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
    expect(Storage.cachedCatalog(live, again)).toEqual(snapshot);
    // Nothing of any profile stays once the account signs out.
    Storage.switchCatalog("u-2", other);
    Storage.forget();
    expect(memory.length).toBe(0);
  });
});

test("a snapshot saved before pins were synced still restores, with no pins", () => {
  const { pinned: _, ...older } = snapshot;
  expect(Storage.saveCachedCatalog(live, account, older, [token])).toBe("Saved");
  expect(Storage.cachedCatalog(live, account)).toEqual(older);
});

describe("CatalogCache", () => {
  beforeEach(() => Storage.saveSession({ mode: "Live", token }));
  const server = { ...snapshot.server, accessToken: token };
  test("what was begun on another server comes back without that server's token", () => {
    const cabin = {
      ...server,
      name: "Cabin",
      machineIdentifier: "cabin",
      accessToken: "cabins-own",
    };
    const now = ready(token);
    const open: Ready = {
      ...now,
      catalog: { ...now.catalog, rooms: [], begunElsewhere: [{ server: cabin, items: [movie] }] },
    };
    expect(CatalogCache.save(open)).toBe("Saved");
    expect(memory.getItem("mpx.catalog")).not.toContain("cabins-own");
    const last = Storage.cachedCatalog(live, account);
    if (last === undefined) throw new Error("Nothing was kept.");
    const { catalog } = CatalogCache.restore(now.client, token, last);
    expect(catalog.begunElsewhere).toEqual([
      { server: { ...cabin, accessToken: awaitedToken }, items: [movie] },
    ]);
    expect(catalog.rooms).toEqual([]);
  });

  const ready = (accessToken: string, sessionToken = token): Ready => ({
    client: fromPartial<WebClient>({ ctx: { endpoints: { kind: "Live" } } }),
    session: { user: { ...snapshot.user, authToken: sessionToken }, token: sessionToken },
    servers: [{ ...server, accessToken }],
    visited: new Map(),
    catalog: {
      server: { ...server, accessToken },
      libraries: snapshot.libraries,
      channels: [],
      continueWatching: snapshot.continueWatching,
      hubs: snapshot.hubs ?? [],
      pinned: snapshot.pinned ?? [],
      pivots: snapshot.pivots,
    },
  });

  test("the live catalog keeps pin and Continue Watching changes made while it loaded", () => {
    const { catalog } = ready(token);
    const [first] = catalog.libraries.flatMap((l) => l.items);
    if (first === undefined) throw new Error("the snapshot fixture lists no items");
    const loaded = { ...catalog, continueWatching: [first, { ...first, ratingKey: "kept" }] };
    const shown = { ...catalog, continueWatching: [], pinned: [], watchlist: [] };
    const none = new Set<string>();
    expect(
      CatalogCache.refreshed(shown, loaded, {
        pinsChanged: false,
        watchlistChanged: false,
        removed: none,
      }),
      // Plex did not say what is on the watchlist, so that stays as it is shown.
    ).toEqual({ ...loaded, watchlist: [] });
    const merged = CatalogCache.refreshed(shown, loaded, {
      pinsChanged: true,
      watchlistChanged: true,
      removed: new Set([titleOn(server.machineIdentifier, first.ratingKey)]),
    });
    expect(merged.pinned).toEqual([]);
    expect(merged.watchlist).toEqual([]);
    expect(merged.continueWatching.map((i) => i.ratingKey)).toEqual(["kept"]);
  });

  test("snapshots display data only: no account or server token", () => {
    const taken = CatalogCache.snapshot(ready(token));
    expect(taken).toEqual(snapshot);
    expect(JSON.stringify(taken)).not.toContain(token);
  });

  test("a server with its own token is kept without it, and says that it needs one", () => {
    expect(CatalogCache.save(ready("shared-server-token"))).toBe("Saved");
    expect(memory.getItem("mpx.catalog")).not.toContain("shared-server-token");
    const last = CatalogCache.last(Endpoints.live(), token);
    expect(last).toEqual({ ...snapshot, access: "Server" });
    if (last === undefined) throw new Error("Nothing was kept.");
    // It shows without one, and has the one that plex.tv gives by now.
    const restored = CatalogCache.restore(fromPartial({}), token, last);
    expect(restored.catalog.server.accessToken).toBe(awaitedToken);
    const named = Ready.named(restored, [
      { machineIdentifier: server.machineIdentifier, accessToken: "new-server-token" },
    ]);
    expect(named.catalog.server.accessToken).toBe("new-server-token");
    expect(named.servers).toEqual([named.catalog.server]);
    expect(named.session.token).toBe(token);
  });

  test("the account's other servers stand by from the start, and stay until all have answered", () => {
    const now = ready(token);
    const cabin = { ...server, name: "Cabin", machineIdentifier: "cabin", accessToken: "cabins" };
    expect(CatalogCache.save({ ...now, servers: [...now.servers, cabin] })).toBe("Saved");
    expect(memory.getItem("mpx.catalog")).not.toContain("cabins");
    const last = Storage.cachedCatalog(live, account);
    if (last === undefined) throw new Error("Nothing was kept.");
    const restored = CatalogCache.restore(now.client, token, last);
    const awaited = { ...cabin, accessToken: awaitedToken };
    expect(restored.servers).toEqual([server, awaited]);
    const named = Ready.named(restored, [{ machineIdentifier: "cabin", accessToken: "cabins" }]);
    expect(named.servers).toEqual([server, cabin]);
    // Only Home's has answered so far.
    const moved = { ...server, uri: "http://127.0.0.1:9" };
    expect(Ready.serversNow(named, [moved])).toEqual([moved, cabin]);
  });

  test("save then restore paints the same catalog, signed with the saved session", () => {
    CatalogCache.save(ready(token));
    expect(Storage.cachedCatalog(live, account)).toEqual(snapshot);
    const client = fromPartial<WebClient>({});
    const restored = CatalogCache.restore(client, token, snapshot);
    expect(restored.catalog.server).toEqual(server);
    expect(restored.servers).toEqual([server]);
    expect(restored.session).toEqual({ user: snapshot.user, token });
    expect(restored.catalog.libraries).toEqual(snapshot.libraries);
    expect(restored.catalog.continueWatching).toEqual(snapshot.continueWatching);
  });

  test("a snapshot saved for account A is never restored for account B", () => {
    const tokenB = "other-account-token";
    expect(CatalogCache.save(ready(token))).toBe("Saved");
    expect(JSON.stringify(memory.getItem("mpx.catalog"))).not.toContain(token);
    expect(Storage.cachedCatalog(live, SessionFingerprint.of(tokenB))).toBeUndefined();
    expect(Storage.cachedCatalog(live, account)).toEqual(snapshot);
  });

  test("a stale tab of account A cannot overwrite account B's snapshot", () => {
    const tokenB = "other-account-token";
    const accountB = SessionFingerprint.of(tokenB);
    // Another tab signs in as B and saves B's catalog.
    Storage.saveSession({ mode: "Live", token: tokenB });
    const userB = { ...snapshot, user: { ...snapshot.user, id: 2, uuid: "u-2", title: "Bo" } };
    Storage.saveCachedCatalog(live, accountB, userB, [tokenB]);
    // This tab, still showing A, confirms its catalog afterwards.
    expect(CatalogCache.save(ready(token))).toBe("NotSignedIn");
    expect(Storage.cachedCatalog(live, accountB)).toEqual(userB);
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
  });

  test("a snapshot from before session fingerprints is never restored", () => {
    memory.setItem("mpx.catalog", JSON.stringify({ version: 1, scope: live, ...snapshot }));
    expect(Storage.cachedCatalog(live, account)).toBeUndefined();
    expect(memory.getItem("mpx.catalog")).toBeNull();
  });

  test("session fingerprints are stable, distinct per token and never the token", () => {
    expect(SessionFingerprint.of(token)).toBe(SessionFingerprint.of(token));
    expect(SessionFingerprint.of(token)).not.toBe(SessionFingerprint.of(`${token}x`));
    expect(SessionFingerprint.of(token)).toMatch(/^[0-9a-f]{16}$/);
  });
});

describe("tracks picked in the player", () => {
  test("are remembered for the last 500 videos, the newest last", () => {
    for (let part = 1; part <= 500; part++) Storage.rememberChosenTracks("den", part);
    // Picked again, so it is the newest now.
    Storage.rememberChosenTracks("den", 1);
    Storage.rememberChosenTracks("den", 501);
    expect([1, 2, 3, 501].map((part) => Storage.hasChosenTracks("den", part))).toEqual([
      true,
      false,
      true,
      true,
    ]);
    // Part numbers repeat across servers.
    expect(Storage.hasChosenTracks("attic", 1)).toBe(false);
  });
});

const tabStorage = (value: globalThis.Storage | undefined) =>
  Object.defineProperty(globalThis, "sessionStorage", { value, configurable: true });

describe("coming back from Plex's sign-in page", () => {
  afterEach(() => {
    Reflect.deleteProperty(globalThis, "sessionStorage");
  });

  test("the PIN is there again, until it is used", () => {
    tabStorage(new MemoryStorage());
    expect(PendingAuth.save({ id: 7, code: "abc" })).toBe(true);
    expect(PendingAuth.saved()).toEqual({ id: 7, code: "abc" });
    PendingAuth.clear();
    expect(PendingAuth.saved()).toBeUndefined();
  });

  test("a browser that keeps nothing says so before anyone is sent to Plex", () => {
    tabStorage(undefined);
    expect(PendingAuth.save({ id: 7, code: "abc" })).toBe(false);
  });
});

describe("the player's sound and speed", () => {
  test("come back as they were left", () => {
    expect(Storage.sound()).toEqual({ level: 1, muted: false });
    Storage.saveSound({ level: 0.3, muted: true });
    expect(Storage.sound()).toEqual({ level: 0.3, muted: true });
    expect(Storage.speed()).toBeUndefined();
    Storage.saveSpeed(1.5);
    expect(Storage.speed()).toBe(1.5);
    Storage.saveSpeed(1);
    expect(Storage.speed()).toBeUndefined();
  });

  test("a saved level that no player can have is not used", () => {
    memory.setItem("mpx.sound", '{"level":7,"muted":false}');
    expect(Storage.sound()).toEqual({ level: 1, muted: false });
  });
});
