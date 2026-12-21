import { afterEach, beforeEach, describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { CatalogCache, type Ready } from "./catalogCache";
import { type CatalogSnapshot, Storage } from "./storage";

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

describe("catalog snapshot", () => {
  test("round-trips for the same sign-in scope only", () => {
    expect(Storage.saveCachedCatalog(live, snapshot, [token])).toBe("Saved");
    expect(Storage.cachedCatalog(live)).toEqual(snapshot);
    expect(Storage.cachedCatalog({ mode: "Emulator", origin: "http://127.0.0.1:32401" })).toBe(
      undefined,
    );
  });

  test("emulator snapshots are pinned to their origin", () => {
    const local = { mode: "Emulator", origin: "http://127.0.0.1:32401" } as const;
    Storage.saveCachedCatalog(local, snapshot, [token]);
    expect(Storage.cachedCatalog(local)).toEqual(snapshot);
    expect(Storage.cachedCatalog({ mode: "Emulator", origin: "http://127.0.0.1:9" })).toBe(
      undefined,
    );
    expect(Storage.cachedCatalog(live)).toBeUndefined();
  });

  test("corrupt JSON reads as absent and is removed", () => {
    memory.setItem("mpx.catalog", "{not json");
    expect(Storage.cachedCatalog(live)).toBeUndefined();
    expect(memory.getItem("mpx.catalog")).toBeNull();
  });

  test("schema-invalid snapshots read as absent: wrong version, kind or field types", () => {
    const valid = { version: 1, scope: live, ...snapshot };
    const invalid = [
      { ...valid, version: 2 },
      { ...valid, scope: { mode: "Cloud" } },
      { ...valid, user: { ...valid.user, id: "1" } },
      { ...valid, server: { ...valid.server, local: "yes" } },
      { ...valid, libraries: [{ ...snapshot.libraries[0], kind: "podcasts" }] },
      { ...valid, continueWatching: [{ title: "No key" }] },
      { ...valid, libraries: undefined },
    ];
    for (const entry of invalid) {
      memory.setItem("mpx.catalog", JSON.stringify(entry));
      expect(Storage.cachedCatalog(live)).toBeUndefined();
      expect(memory.getItem("mpx.catalog")).toBeNull();
    }
  });

  test("never persists a token: a payload carrying one is refused and nothing is kept", () => {
    Storage.saveCachedCatalog(live, snapshot, [token]);
    const leaky: CatalogSnapshot = {
      ...snapshot,
      continueWatching: [{ ...movie, thumb: `/photo?url=x&t=${token}` }],
    };
    expect(Storage.saveCachedCatalog(live, leaky, [token])).toBe("Refused");
    expect(memory.getItem("mpx.catalog")).toBeNull();
    const param: CatalogSnapshot = {
      ...snapshot,
      continueWatching: [{ ...movie, thumb: "/photo?X-Plex-Token=abc" }],
    };
    expect(Storage.saveCachedCatalog(live, param, [token])).toBe("Refused");
    expect(Storage.cachedCatalog(live)).toBeUndefined();
  });

  test("sign-out forgets the session, the server choice and the snapshot", () => {
    Storage.saveSession({ mode: "Live", token });
    Storage.saveServer("pms-1");
    Storage.saveCachedCatalog(live, snapshot, [token]);
    Storage.forget();
    expect(Storage.session()).toBeUndefined();
    expect(Storage.server()).toBeUndefined();
    expect(Storage.cachedCatalog(live)).toBeUndefined();
    expect(memory.length).toBe(0);
  });

  test("clearing drops only the snapshot", () => {
    Storage.saveSession({ mode: "Live", token });
    Storage.saveCachedCatalog(live, snapshot, [token]);
    Storage.clearCachedCatalog();
    expect(Storage.cachedCatalog(live)).toBeUndefined();
    expect(Storage.session()).toEqual({ mode: "Live", token });
  });
});

test("a snapshot saved before pins were synced still restores, with no pins", () => {
  const { pinned: _, ...older } = snapshot;
  expect(Storage.saveCachedCatalog(live, older, [token])).toBe("Saved");
  expect(Storage.cachedCatalog(live)).toEqual(older);
});

describe("CatalogCache", () => {
  const server = { ...snapshot.server, accessToken: token };
  const ready = (accessToken: string): Ready => ({
    client: fromPartial<WebClient>({ ctx: { endpoints: { kind: "Live" } } }),
    session: { user: { ...snapshot.user, authToken: token }, token },
    servers: [{ ...server, accessToken }],
    catalog: {
      server: { ...server, accessToken },
      libraries: snapshot.libraries,
      channels: [],
      continueWatching: snapshot.continueWatching,
      pinned: snapshot.pinned ?? [],
    },
  });

  test("snapshots display data only: no account or server token", () => {
    const taken = CatalogCache.snapshot(ready(token));
    expect(taken).toEqual(snapshot);
    expect(JSON.stringify(taken)).not.toContain(token);
  });

  test("a server with its own token is not snapshotted, and saving clears an old one", () => {
    Storage.saveCachedCatalog(live, snapshot, [token]);
    expect(CatalogCache.snapshot(ready("shared-server-token"))).toBeUndefined();
    CatalogCache.save(ready("shared-server-token"));
    expect(Storage.cachedCatalog(live)).toBeUndefined();
  });

  test("save then restore paints the same catalog, signed with the saved session", () => {
    CatalogCache.save(ready(token));
    expect(Storage.cachedCatalog(live)).toEqual(snapshot);
    const client = fromPartial<WebClient>({});
    const restored = CatalogCache.restore(client, { mode: "Live", token }, snapshot);
    expect(restored.catalog.server).toEqual(server);
    expect(restored.servers).toEqual([server]);
    expect(restored.session).toEqual({ user: snapshot.user, token });
    expect(restored.catalog.libraries).toEqual(snapshot.libraries);
    expect(restored.catalog.continueWatching).toEqual(snapshot.continueWatching);
  });
});
