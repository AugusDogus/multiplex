import { describe, expect, test } from "bun:test";
import { Effect, Result } from "effect";
import { Library, type MediaItem } from "../client/library";
import type { BrowsePage } from "../client/browse";
import { makePageDisk } from "./pageDisk";
import { testPages } from "./testPages";
import { listPageKey, makePageCache, type PageCache, pageSize, titlesIn } from "./pageCache";

const film = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Film ${ratingKey}`,
  ...extra,
});
const films = (count: number, from = 0) =>
  Array.from({ length: count }, (_, index) => film(String(from + index)));
const list = (items: readonly MediaItem[], totalSize = items.length): BrowsePage => ({
  rows: items.map((item) => ({ kind: "Title", item })),
  totalSize,
});
/** The titles of a list's first page. */
const kept = (cache: PageCache, listKey: string, index = 0) => {
  const page = cache.listPages.peek(listPageKey(listKey, index));
  return page && titlesIn(page.rows);
};

/** Answers with `value`, and counts how often it was asked. */
function answering<A>(value: A) {
  const asked = { times: 0 };
  const load = () =>
    Effect.sync(() => {
      asked.times += 1;
      return value;
    });
  return { asked, load };
}

test("what was read a moment ago is not asked for again, and later it is", async () => {
  const clock = { ms: 0 };
  const { details } = makePageCache(() => clock.ms);
  const { asked, load } = answering(film("1"));
  await Promise.all([details.read("1", load), details.read("1", load)]);
  await details.read("1", load);
  expect(asked.times).toBe(1);
  clock.ms = 31_000;
  expect(details.peek("1")).toEqual(film("1"));
  await details.read("1", load);
  expect(asked.times).toBe(2);
});

test("a film marked watched says so in every list at once, and is read again", async () => {
  const cache = makePageCache();
  const { asked, load } = answering(list(films(3)));
  await cache.readList("movies", 0, load);
  await cache.details.read("1", () => Effect.succeed(film("1")));
  cache.mark(film("1"), true);
  const [first, second] = kept(cache, "movies") ?? [];
  expect(first && Library.isWatched(first)).toBe(false);
  expect(second && Library.isWatched(second)).toBe(true);
  expect(cache.details.peek("1")?.viewCount).toBe(1);
  await cache.readList("movies", 0, load);
  expect(asked.times).toBe(2);
});

test("an answer from before a mark is not kept", async () => {
  const cache = makePageCache();
  const before = Promise.withResolvers<MediaItem>();
  const answers = [before.promise, Promise.resolve(film("1", { viewCount: 1 }))];
  const reading = cache.details.read("1", () =>
    Effect.promise(() => answers.shift() ?? Promise.resolve(film("1"))),
  );
  cache.mark(film("1"), true);
  before.resolve(film("1"));
  expect(Result.getOrThrow(await reading).viewCount).toBe(1);
  expect(cache.details.peek("1")?.viewCount).toBe(1);
});

test("a film's own page tells the lists how far it was watched", async () => {
  const cache = makePageCache();
  await cache.readList("movies", 0, () => Effect.succeed(list(films(2))));
  await cache.details.read("0", () => Effect.succeed(film("0", { viewOffset: 90_000 })));
  expect(kept(cache, "movies")?.[0]?.viewOffset).toBe(90_000);
});

test("the same answer again leaves the list as it is, and news replaces only what changed", async () => {
  const cache = makePageCache();
  await cache.readList("movies", 0, () => Effect.succeed(list(films(3))));
  const before = cache.listPages.peek("movies#0");
  cache.expire();
  await cache.readList("movies", 0, () => Effect.succeed(list(films(3))));
  expect(cache.listPages.peek("movies#0")).toBe(before);
  cache.expire();
  const renamed = [film("0"), film("1", { title: "New name" }), film("2")];
  await cache.readList("movies", 0, () => Effect.succeed(list(renamed)));
  const after = cache.listPages.peek("movies#0");
  expect(after?.rows.length).toBe(3);
  expect(titlesIn(after?.rows ?? [])[0]).toBe(titlesIn(before?.rows ?? [])[0]);
  expect(titlesIn(after?.rows ?? [])[1]?.title).toBe("New name");
});

test("the longest unused pages go first, and the ones on screen stay", async () => {
  const cache = makePageCache();
  // One page more than is kept.
  const pages = 6_000 / pageSize + 1;
  const read = (index: number) =>
    cache.readList("movies", index, ({ start, size }) =>
      Effect.succeed(list(films(size, start), 100_000)),
    );
  await read(0);
  await read(1);
  const leave = cache.listPages.subscribe("movies#0", () => {});
  for (let index = 2; index < pages; index += 1) await read(index);
  expect(kept(cache, "movies", 0)).toBeDefined();
  expect(kept(cache, "movies", 1)).toBeUndefined();
  expect(kept(cache, "movies", pages - 1)).toBeDefined();
  leave();
});

test("a failed read keeps what was there", async () => {
  const cache = makePageCache();
  await cache.details.read("1", () => Effect.succeed(film("1")));
  cache.expire();
  const again = await cache.details.read("1", () => Effect.fail({ message: "Gone." }));
  expect(Result.isFailure(again)).toBe(true);
  expect(cache.details.peek("1")).toEqual(film("1"));
});

const hub = (id: string, items: readonly MediaItem[]) => ({ id, title: id, items });

test("a watched film leaves the rows and lists of what is still to be watched", async () => {
  const cache = makePageCache();
  await cache.hubs.read("1", () =>
    Effect.succeed([hub("movie.inprogress.1", films(2)), hub("movie.recentlyadded.1", films(2))]),
  );
  const read = (key: string) => cache.readList(key, 0, () => Effect.succeed(list(films(2))));
  await read("section:1?unwatched=1");
  await read("section:1?sort=titleSort");
  cache.mark(film("0"), true);
  const rows = cache.hubs.peek("1") ?? [];
  expect(rows.map(({ items }) => items.map((item) => item.ratingKey))).toEqual([["1"], ["0", "1"]]);
  expect(kept(cache, "section:1?unwatched=1")).toBeUndefined();
  expect(cache.lists.peek("section:1?unwatched=1")).toBeUndefined();
  expect(kept(cache, "section:1?sort=titleSort")).toBeDefined();
});

test("a film removed from Continue Watching keeps its progress, but leaves the row", async () => {
  const cache = makePageCache();
  const begun = film("0", { viewOffset: 60_000 });
  const rows = [hub("movie.inprogress.1", [begun]), hub("movie.recentlyadded.1", [begun])];
  await cache.hubs.read("1", () => Effect.succeed(rows));
  cache.noLongerInProgress(begun);
  const [inProgress, added] = cache.hubs.peek("1") ?? [];
  expect(inProgress?.items).toEqual([]);
  expect(added?.items).toEqual([begun]);
});

test("a server that sends fewer rows than it was asked for is asked for the rest", async () => {
  const cache = makePageCache();
  const asked: number[] = [];
  await cache.readList("movies", 1, ({ start, size }) => {
    asked.push(start);
    return Effect.succeed(list(films(Math.min(size, 25), start), 500));
  });
  expect(asked).toEqual([60, 85, 110]);
  // Each title stands at its own place.
  expect(kept(cache, "movies", 1)?.map((item) => Number(item.ratingKey))).toEqual(
    Array.from({ length: 60 }, (_, index) => 60 + index),
  );
});

test("a server that sends the whole list every time still has each title at its place", async () => {
  const cache = makePageCache();
  const load = ({ start }: { readonly start: number }) =>
    Effect.succeed(list(films(130), start + 130));
  await cache.readList("movies", 0, load);
  await cache.readList("movies", 2, load);
  expect(cache.lists.peek("movies")?.totalSize).toBe(130);
  expect(kept(cache, "movies", 0)?.map((item) => item.ratingKey)).toEqual(
    films(60).map((item) => item.ratingKey),
  );
  expect(kept(cache, "movies", 2)).toEqual(films(10, 120));
});

test("a list that ends before the server says so is as long as it really is", async () => {
  const cache = makePageCache();
  const real = films(70);
  const load = ({ start, size }: { readonly start: number; readonly size: number }) =>
    Effect.succeed(list(real.slice(start, start + size), 100));
  await cache.readList("movies", 0, load);
  expect(cache.lists.peek("movies")?.totalSize).toBe(100);
  await cache.readList("movies", 1, load);
  expect(cache.lists.peek("movies")?.totalSize).toBe(70);
  // The first page still says 100, which is known to be wrong.
  cache.expire();
  await cache.readList("movies", 0, load);
  expect(cache.lists.peek("movies")?.totalSize).toBe(70);
});

test("when titles were added, pages read before that are read again, and still show until then", async () => {
  const clock = { ms: 10_000 };
  const cache = makePageCache(() => clock.ms);
  const { asked, load } = answering(list(films(60, 60), 180));
  await cache.readList("movies", 1, load, Number.POSITIVE_INFINITY);
  clock.ms += 10_000;
  await cache.readList("movies", 0, () => Effect.succeed(list(films(60), 181)));
  expect(cache.lists.peek("movies")?.totalSize).toBe(181);
  expect(kept(cache, "movies", 1)).toHaveLength(60);
  await cache.readList("movies", 1, load, Number.POSITIVE_INFINITY);
  expect(asked.times).toBe(2);
  // It gives another length than the first one, which must not have them read each other again.
  expect(cache.listPages.peek("movies#0")?.claimed).toBe(181);
  const again = answering(list(films(60), 181));
  await cache.readList("movies", 0, again.load, Number.POSITIVE_INFINITY);
  expect(again.asked.times).toBe(0);
});

test("a page past the end of a list that has become shorter does not make it longer", async () => {
  const cache = makePageCache();
  await cache.readList("movies", 9, () => Effect.succeed(list([], 100)));
  expect(cache.lists.peek("movies")?.totalSize).toBe(100);
});

/** The app, as it opens again and again in one browser. */
function browser() {
  const { store } = testPages();
  const open = async () => {
    const waiting: (() => void)[] = [];
    const disk = makePageDisk({
      owner: "anna",
      store,
      secrets: () => [],
      later: (run) => {
        waiting.push(run);
        return () => {};
      },
    });
    const cache = makePageCache(undefined, undefined, disk.of("haus"));
    await Bun.sleep(0);
    const settle = async () => {
      for (const run of waiting.splice(0)) run();
      await Bun.sleep(0);
    };
    return { cache, settle };
  };
  return Object.assign(open, { store });
}

describe("over a reload", () => {
  test("everything that was read is there at once, and is read again behind that", async () => {
    const open = browser();
    const before = await open();
    await before.cache.readList("movies", 0, () => Effect.succeed(list(films(3))));
    await before.cache.details.read("1", () => Effect.succeed(film("1", { summary: "All of it" })));
    before.cache.types.set("1", [
      { id: undefined, type: "movie", title: "Movies", filters: [], sorts: [] },
    ]);
    await before.settle();
    const { cache } = await open();
    expect(kept(cache, "movies")?.map(({ title }) => title)).toEqual([
      "Film 0",
      "Film 1",
      "Film 2",
    ]);
    expect(cache.lists.peek("movies")?.totalSize).toBe(3);
    expect(cache.details.peek("1")?.summary).toBe("All of it");
    expect(cache.types.peek("1")?.[0]?.title).toBe("Movies");
    // However lately it was read, it is old now.
    const { asked, load } = answering(film("1"));
    await cache.details.read("1", load);
    expect(asked.times).toBe(1);
  });

  test("a page that was drawn before the disk was read hears of it", async () => {
    const open = browser();
    const before = await open();
    before.cache.details.set("1", film("1"));
    await before.settle();
    const { store } = open;
    const disk = makePageDisk({ owner: "anna", store, secrets: () => [] });
    const { details } = makePageCache(undefined, undefined, disk.of("haus"));
    const drawn = [details.peek("1")];
    details.subscribe("1", () => drawn.push(details.peek("1")));
    await Bun.sleep(0);
    expect(drawn).toEqual([undefined, film("1")]);
    disk.close();
  });

  test("a film marked before its list was looked at again is not shown as it was", async () => {
    const open = browser();
    const before = await open();
    await before.cache.readList("movies", 0, () => Effect.succeed(list(films(3))));
    await before.cache.readList("others", 0, () => Effect.succeed(list(films(3, 50))));
    await before.settle();
    const { cache, settle } = await open();
    cache.mark(film("1"), true);
    expect(kept(cache, "movies")).toBeUndefined();
    expect(kept(cache, "others")).toHaveLength(3);
    await settle();
    expect(kept((await open()).cache, "movies")).toBeUndefined();
  });

  test("a playlist that was deleted, or changed, does not come back as it was", async () => {
    const open = browser();
    const before = await open();
    before.cache.children.set("7", films(2));
    before.cache.children.set("8", films(2));
    await before.settle();
    const { cache, settle } = await open();
    cache.playlistDeleted("7");
    void cache.editPlaylist("8", films(2).toReversed(), async () => Result.succeed(undefined));
    await settle();
    const after = await open();
    expect(after.cache.children.peek("7")).toBeUndefined();
    expect(after.cache.children.peek("8")?.map(({ ratingKey }) => ratingKey)).toEqual(["1", "0"]);
  });
});
