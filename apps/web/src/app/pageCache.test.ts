import { expect, test } from "bun:test";
import { Effect, Result } from "effect";
import { Library, type MediaItem } from "../client/library";
import { makePageCache } from "./pageCache";

const film = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Film ${ratingKey}`,
  ...extra,
});
const films = (count: number, from = 0) =>
  Array.from({ length: count }, (_, index) => film(String(from + index)));
const list = (items: readonly MediaItem[]) => ({
  items,
  next: items.length,
  totalSize: items.length,
});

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
  await cache.lists.read("movies", load);
  await cache.details.read("1", () => Effect.succeed(film("1")));
  cache.mark(film("1"), true);
  const [first, second] = cache.lists.peek("movies")?.items ?? [];
  expect(first && Library.isWatched(first)).toBe(false);
  expect(second && Library.isWatched(second)).toBe(true);
  expect(cache.details.peek("1")?.viewCount).toBe(1);
  await cache.lists.read("movies", load);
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
  await cache.lists.read("movies", () => Effect.succeed(list(films(2))));
  await cache.details.read("0", () => Effect.succeed(film("0", { viewOffset: 90_000 })));
  expect(cache.lists.peek("movies")?.items[0]?.viewOffset).toBe(90_000);
});

test("the same answer again leaves the list as it is, and news replaces only what changed", async () => {
  const cache = makePageCache();
  await cache.lists.read("movies", () => Effect.succeed(list(films(3))));
  const before = cache.lists.peek("movies");
  cache.expire();
  await cache.lists.read("movies", () => Effect.succeed(list(films(3))));
  expect(cache.lists.peek("movies")).toBe(before);
  cache.expire();
  const renamed = [film("0"), film("1", { title: "New name" }), film("2")];
  await cache.lists.read("movies", () => Effect.succeed(list(renamed)));
  const after = cache.lists.peek("movies");
  expect(after?.items[0]).toBe(before?.items[0]);
  expect(after?.items[1]?.title).toBe("New name");
});

test("the longest unused lists go first, and the one on screen stays", async () => {
  const cache = makePageCache();
  const read = (key: string, from: number) =>
    cache.lists.read(key, () => Effect.succeed(list(films(2_500, from))));
  await read("on screen", 0);
  const leave = cache.lists.subscribe("on screen", () => {});
  await read("second", 10_000);
  await read("third", 20_000);
  expect(cache.lists.peek("on screen")).toBeDefined();
  expect(cache.lists.peek("second")).toBeUndefined();
  expect(cache.lists.peek("third")).toBeDefined();
  leave();
  await read("fourth", 30_000);
  expect(cache.lists.peek("on screen")).toBeUndefined();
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
  const read = (key: string) => cache.lists.read(key, () => Effect.succeed(list(films(2))));
  await read("section:1?unwatched=1");
  await read("section:1?sort=titleSort");
  cache.mark(film("0"), true);
  const rows = cache.hubs.peek("1") ?? [];
  expect(rows.map(({ items }) => items.map((item) => item.ratingKey))).toEqual([["1"], ["0", "1"]]);
  expect(cache.lists.peek("section:1?unwatched=1")).toBeUndefined();
  expect(cache.lists.peek("section:1?sort=titleSort")).toBeDefined();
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

test("a page read while the list grew has all of it", async () => {
  const cache = makePageCache();
  await cache.lists.read("movies", () => Effect.succeed(list(films(1))));
  cache.expire();
  const early = Promise.withResolvers<void>();
  const again = cache.lists.read("movies", () => {
    const size = cache.lists.peek("movies")?.next ?? 0;
    return Effect.promise(() => early.promise.then(() => list(films(size))));
  });
  cache.lists.change("movies", () => list(films(2)));
  early.resolve();
  await again;
  expect(cache.lists.peek("movies")?.items).toHaveLength(2);
});
