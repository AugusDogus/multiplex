import { describe, expect, test } from "bun:test";
import type { MediaItem } from "./library";
import { PlayQueue } from "./playQueue";

const song = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "track",
  title: `Song ${ratingKey}`,
  ...extra,
});
const [a, b, c, d] = [song("a"), song("b"), song("c"), song("d")];
const album = [a, b, c];
const keys = (items: readonly MediaItem[]) => items.map((item) => item.ratingKey).join("");

describe("PlayQueue", () => {
  test("a song in an album goes on to the ones after it, and back to those before", () => {
    const queue = PlayQueue.from(b, album);
    expect(PlayQueue.current(queue)).toBe(b);
    expect(keys(PlayQueue.upNext(queue))).toBe("c");
    const last = PlayQueue.move(queue, 1) ?? queue;
    expect(PlayQueue.current(last)).toBe(c);
    expect(PlayQueue.move(last, 1)).toBeUndefined();
    expect(PlayQueue.move(PlayQueue.from(a, album), -1)).toBeUndefined();
  });

  test("only songs are queued, and a song that a playlist holds twice starts where it was pressed", () => {
    const again = song("a");
    const queue = PlayQueue.from(again, [a, song("film", { type: "movie" }), b, again, c]);
    expect(queue.index).toBe(2);
    expect(keys(PlayQueue.upNext(queue))).toBe("c");
  });

  test("Play Next comes right after this song and Add to Queue at the end", () => {
    const queue = PlayQueue.from(a, album);
    expect(keys(PlayQueue.upNext(PlayQueue.add(queue, [d], "Next")))).toBe("dbc");
    expect(keys(PlayQueue.upNext(PlayQueue.add(queue, [d], "Last")))).toBe("bcd");
    // An album added as a whole keeps its order.
    expect(keys(PlayQueue.upNext(PlayQueue.add(PlayQueue.from(d), album, "Next")))).toBe("abc");
  });

  test("taking one out leaves the rest in order", () => {
    const queue = PlayQueue.from(a, [a, b, c, d]);
    expect(keys(PlayQueue.upNext(PlayQueue.remove(queue, 1)))).toBe("bd");
  });

  test("a song started alone finds its album, behind what was queued meanwhile", () => {
    const queue = PlayQueue.within(PlayQueue.add(PlayQueue.from(b), [d], "Last"), album);
    expect(PlayQueue.current(queue)).toBe(b);
    expect(keys(PlayQueue.upNext(queue))).toBe("dc");
    expect(PlayQueue.within(PlayQueue.from(d), album).items).toEqual([d]);
  });

  test("Play starts an album at its first song, or in the chapter that was begun", () => {
    expect(PlayQueue.firstOf([song("a", { viewCount: 3 }), b])?.ratingKey).toBe("a");
    const begun = { viewOffset: 60_000, duration: 5_400_000 };
    expect(PlayQueue.firstOf([a, song("b", begun)])?.ratingKey).toBe("b");
    // A server can keep the place of a song too, but nobody wants to start one in the middle.
    expect(PlayQueue.firstOf([a, song("b", { ...begun, duration: 240_000 })])?.ratingKey).toBe("a");
    expect(PlayQueue.firstOf([])).toBeUndefined();
  });
});
