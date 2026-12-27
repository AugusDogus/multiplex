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

  test("reverting one failed change restores only that title, keeping newer changes", () => {
    const before = [entry("a"), entry("b"), entry("c")];
    const item = film("1", "plex://movie/b");
    // "b" was removed (and failed); meanwhile "x" was added and "c" removed successfully.
    const now = [entry("x"), entry("a")];
    expect(Watchlist.reverted(now, before, "b").map((e) => e.ratingKey)).toEqual(["x", "b", "a"]);
    // "z" was added (and failed) while "a" was removed successfully.
    const added = Watchlist.toggled([entry("b")], film("2", "plex://movie/z"), "z", true);
    expect(Watchlist.reverted(added, [entry("a"), entry("b")], "z")).toEqual([entry("b")]);
    expect(Watchlist.reverted(Watchlist.toggled(before, item, "b", false), before, "b")).toEqual(
      before,
    );
  });

  test("membership, matching and the entry an item becomes", () => {
    const list = [entry("abc"), entry("zzz", { guid: "plex://show/def" })];
    expect(Watchlist.has(list, "abc")).toBe(true);
    expect(Watchlist.has(list, "def")).toBe(true);
    expect(Watchlist.has(list, "zzz")).toBe(false);
    const items = [film("1", "plex://movie/xyz"), film("2", "plex://show/def")];
    expect(Watchlist.match(list[1] ?? entry("none"), items)?.ratingKey).toBe("2");
    expect(Watchlist.match(entry("abc"), items)).toBeUndefined();
    // A collection found by the same search is never the title, even when it shares its name.
    const collection = { ...film("9", "collection://abc"), type: "collection", title: "Wanted" };
    const wanted = entry("abc", { title: "Wanted" });
    expect(Watchlist.match(wanted, [collection])).toBeUndefined();
    expect(Watchlist.match(wanted, [collection, film("3", "plex://movie/abc")])?.ratingKey).toBe(
      "3",
    );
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

  test("pages through the whole watchlist until totalSize, so title 51 and on are members", async () => {
    const total = 120;
    const calls = stub((url) => {
      const start = Number(url.searchParams.get("X-Plex-Container-Start"));
      const size = Number(url.searchParams.get("X-Plex-Container-Size"));
      const count = Math.max(0, Math.min(size, total - start));
      return Response.json({
        MediaContainer: {
          totalSize: String(total),
          Metadata: Array.from({ length: count }, (_, i) => entry(`k${start + i}`)),
        },
      });
    });
    const list = Result.getOrThrow(await run(Watchlist.list(live, "t")));
    expect(list).toHaveLength(total);
    expect(Watchlist.has(list, "k119")).toBe(true);
    expect(calls.map((c) => c.url.searchParams.get("X-Plex-Container-Start"))).toEqual([
      "0",
      "50",
      "100",
    ]);
  });

  test("pages after the first are asked for together, and keep their order", async () => {
    const waiting: (() => void)[] = [];
    const spy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(
        async (input: RequestInfo | URL) => {
          const { searchParams } = new URL(input instanceof Request ? input.url : String(input));
          const start = Number(searchParams.get("X-Plex-Container-Start"));
          // The second and third pages only answer once both have been asked for.
          if (start > 0)
            await new Promise<void>((resolve) => {
              waiting.push(resolve);
              if (waiting.length === 2) for (const answer of waiting.toReversed()) answer();
            });
          return Response.json({
            MediaContainer: {
              totalSize: 150,
              Metadata: Array.from({ length: 50 }, (_, i) => entry(`k${start + i}`)),
            },
          });
        },
        { preconnect: globalThis.fetch.preconnect },
      ),
    );
    const list = Result.getOrThrow(await run(Watchlist.list(live, "t")));
    spy.mockRestore();
    expect(list.map((e) => e.ratingKey)).toEqual(Array.from({ length: 150 }, (_, i) => `k${i}`));
  });

  test.each([
    ["a short page in the middle", [50, 45, 50, 50]],
    ["a short first page", [49, 50, 50, 50]],
  ])("%s loses and repeats nothing", async (_name, lengths) => {
    let served = 0;
    stub((url) => {
      const start = Number(url.searchParams.get("X-Plex-Container-Start"));
      const length = lengths[served++] ?? 50;
      return Response.json({
        MediaContainer: {
          totalSize: 150,
          Metadata: Array.from({ length: Math.min(length, 150 - start) }, (_entry, i) =>
            entry(`k${start + i}`),
          ),
        },
      });
    });
    const list = Result.getOrThrow(await run(Watchlist.list(live, "t")));
    expect(list.map((e) => e.ratingKey)).toEqual(
      Array.from({ length: 150 }, (_entry, i) => `k${i}`),
    );
  });

  test("paging stops after 500 titles even if the server claims more", async () => {
    const calls = stub((url) => {
      const start = Number(url.searchParams.get("X-Plex-Container-Start"));
      return Response.json({
        MediaContainer: {
          totalSize: 10_000,
          Metadata: Array.from({ length: 50 }, (_, i) => entry(`k${start + i}`)),
        },
      });
    });
    const list = Result.getOrThrow(await run(Watchlist.list(live, "t")));
    expect(list).toHaveLength(500);
    expect(calls).toHaveLength(10);
  });

  test("a failed later page fails the read rather than answering a partial list", async () => {
    stub((url) =>
      url.searchParams.get("X-Plex-Container-Start") === "0"
        ? Response.json({
            MediaContainer: {
              totalSize: 60,
              Metadata: Array.from({ length: 50 }, (_, i) => entry(`k${i}`)),
            },
          })
        : new Response("", { status: 503 }),
    );
    const result = await run(Watchlist.list(live, "t"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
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
