import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { HttpStatusError } from "./errors";
import type { MediaItem } from "./library";
import { Watchlist, type WatchlistEntry } from "./watchlist";

const live = { endpoints: Endpoints.live(), identity: ClientIdentity.make("watchlist-test") };
const emulator = {
  endpoints: Endpoints.emulator("http://127.0.0.1:32401"),
  identity: ClientIdentity.make("watchlist-test"),
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };
let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});
function stub(respond: (url: URL) => Response) {
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push({ url, init });
    return Promise.resolve(respond(url));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return calls;
}
const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const entry = (ratingKey: string, extra: Partial<WatchlistEntry> = {}): WatchlistEntry => ({
  ratingKey,
  type: "movie",
  title: `Title ${ratingKey}`,
  ...extra,
});
const film = (ratingKey: string, guid?: string): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Film ${ratingKey}`,
  ...(guid === undefined ? {} : { guid }),
});

describe("Discover keys", () => {
  test("a library item's Discover key comes only from its plex:// GUID", () => {
    expect(Watchlist.keyOf(film("1", "plex://movie/5d7768ba96b655001fdc0408"))).toBe(
      "5d7768ba96b655001fdc0408",
    );
    expect(Watchlist.keyOf(film("1", "plex://show/abc"))).toBe("abc");
    expect(Watchlist.keyOf(film("1"))).toBeUndefined();
    expect(
      Watchlist.keyOf(film("1", "com.plexapp.agents.imdb://tt0111161?lang=en")),
    ).toBeUndefined();
    expect(Watchlist.keyOf(film("1", "plex://movie/../../actions"))).toBeUndefined();
    expect(Watchlist.keyOf(film("1", "plex://movie/abc?x=1"))).toBeUndefined();
  });

  test("a watchlist entry falls back to its own rating key only when it is a safe id", () => {
    expect(Watchlist.entryKey(entry("x", { guid: "plex://movie/abc" }))).toBe("abc");
    expect(Watchlist.entryKey(entry("5d77abc"))).toBe("5d77abc");
    expect(Watchlist.entryKey(entry("a/b"))).toBeUndefined();
    expect(Watchlist.entryKey(entry(""))).toBeUndefined();
  });

  test("toggling adds the item first or removes every entry for its key", () => {
    const list = [entry("abc"), entry("old", { guid: "plex://movie/xyz" })];
    const item = film("1", "plex://movie/xyz");
    expect(Watchlist.toggled(list, item, "xyz", false).map((e) => e.ratingKey)).toEqual(["abc"]);
    expect(Watchlist.toggled(list, item, "xyz", true).map((e) => e.ratingKey)).toEqual([
      "xyz",
      "abc",
    ]);
    expect(Watchlist.toggled([], item, "xyz", true)).toHaveLength(1);
  });

  test("membership, matching and the entry an item becomes", () => {
    const list = [entry("abc"), entry("zzz", { guid: "plex://show/def" })];
    expect(Watchlist.has(list, "abc")).toBe(true);
    expect(Watchlist.has(list, "def")).toBe(true);
    expect(Watchlist.has(list, "zzz")).toBe(false);
    const items = [film("1", "plex://movie/xyz"), film("2", "plex://show/def")];
    expect(Watchlist.match(list[1] ?? entry("none"), items)?.ratingKey).toBe("2");
    expect(Watchlist.match(entry("abc"), items)).toBeUndefined();
    expect(Watchlist.entryOf({ ...film("1", "plex://movie/xyz"), year: 2024 }, "xyz")).toEqual({
      ratingKey: "xyz",
      guid: "plex://movie/xyz",
      type: "movie",
      title: "Film 1",
      year: 2024,
    });
  });
});

describe("Discover requests", () => {
  test("lists the watchlist from discover.provider.plex.tv with the account token", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: {
          librarySectionID: "watchlist",
          Metadata: [
            entry("5d77abc", {
              guid: "plex://movie/5d77abc",
              year: 2025,
              thumb: "https://x/t.jpg",
            }),
            { ratingKey: "no-title" },
          ],
        },
      }),
    );
    const list = Result.getOrThrow(await run(Watchlist.list(live, "account-token")));
    expect(list.map((e) => e.ratingKey)).toEqual(["5d77abc"]);
    expect(calls[0]?.url.origin).toBe("https://discover.provider.plex.tv");
    expect(calls[0]?.url.pathname).toBe("/library/sections/watchlist/all");
    expect(Object.fromEntries(calls[0]?.url.searchParams ?? [])).toEqual({
      "X-Plex-Container-Start": "0",
      "X-Plex-Container-Size": "50",
    });
    expect(new Headers(calls[0]?.init?.headers).get("X-Plex-Token")).toBe("account-token");
  });

  test("adding and removing PUT the Discover key; the emulator serves them itself", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    await run(Watchlist.set(live, "t", "abc", true));
    await run(Watchlist.set(emulator, "t", "abc", false));
    expect(calls.map((c) => [c.init?.method, c.url.origin, c.url.pathname, c.url.search])).toEqual([
      ["PUT", "https://discover.provider.plex.tv", "/actions/addToWatchlist", "?ratingKey=abc"],
      ["PUT", "http://127.0.0.1:32401", "/actions/removeFromWatchlist", "?ratingKey=abc"],
    ]);
  });

  test("a refused change is a typed failure", async () => {
    stub(() => new Response("", { status: 401 }));
    const result = await run(Watchlist.set(live, "t", "abc", true));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });
});
