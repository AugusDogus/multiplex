import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { MediaItem } from "./library";
import { PlayList } from "./playList";

const minute = 60_000;
const title = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Title ${ratingKey}`,
  Media: [fromPartial({ Part: [fromPartial({ key: `/parts/${ratingKey}` })] })],
  ...extra,
});
const song = (ratingKey: string, extra: Partial<MediaItem> = {}) =>
  title(ratingKey, { type: "track", duration: 4 * minute, ...extra });
const first = (...items: readonly MediaItem[]) => PlayList.first(items)?.ratingKey;

describe("PlayList", () => {
  test("Play starts at the first title that plays; photos open and shows have their own pages", () => {
    const show = title("show", { type: "show", Media: [] });
    const photo = title("photo", { type: "photo" });
    expect(first(show, photo, title("film"), title("next"))).toBe("film");
    expect(first(show, photo)).toBeUndefined();
    expect(first(title("gone", { Media: [] }), title("film"))).toBe("film");
    expect(first()).toBeUndefined();
  });

  test("Play starts at the first song, heard or not, or in the chapter a book is at", () => {
    expect(first(song("a", { viewCount: 3 }), song("b"))).toBe("a");
    // A server can keep the place of a song too, but nobody wants to start one in the middle.
    expect(first(song("a"), song("b", { viewOffset: minute }))).toBe("a");
    expect(first(song("a"), song("b", { viewOffset: minute, duration: 90 * minute }))).toBe("b");
  });

  test("only songs are mixed, and only when there is an order to change", () => {
    const songs = [song("a"), song("b"), song("c")];
    expect(PlayList.songsToMix([title("film"), ...songs])).toEqual(songs);
    expect(PlayList.songsToMix([title("film"), song("a")])).toEqual([]);
    // Each draw takes one of those left, here always the last.
    expect(PlayList.shuffled(songs, () => 0.99).map((s) => s.ratingKey)).toEqual(["c", "b", "a"]);
    expect(PlayList.shuffled(songs)).toHaveLength(3);
    expect(songs.map((s) => s.ratingKey)).toEqual(["a", "b", "c"]);
  });

  test("a list says what it holds and how long that takes", () => {
    const album = title("album", { type: "album", Media: [] });
    expect(PlayList.summary([title("1", { duration: 15 * minute }), title("2")])).toBe(
      "2 items · 15m",
    );
    expect(PlayList.summary([song("a"), song("b")])).toBe("2 songs · 8m");
    expect(PlayList.summary([album])).toBe("1 album");
    expect(PlayList.summary([])).toBe("0 items");
    // A show gives the length of one episode, which says nothing of the list.
    const show = title("show", { type: "show", Media: [], duration: 45 * minute });
    expect(PlayList.summary([show, title("1", { duration: 15 * minute })])).toBe("2 items");
  });

  test("long tracks are no songs, so they only say how long they take", () => {
    const tracks = (...minutes: readonly number[]) =>
      minutes.map((m, i) => song(String(i), { duration: m * minute }));
    expect(PlayList.summary(tracks(31 * 60 + 18))).toBe("31h 18m");
    expect(PlayList.summary(tracks(20, 70))).toBe("1h 30m");
    expect(PlayList.size(tracks(20, 70))).toBe("1h 30m");
    // A long song among short ones.
    expect(PlayList.summary(tracks(4, 40))).toBe("2 songs · 44m");
    expect(PlayList.size(tracks(4, 40))).toBe("2 songs");
    expect(PlayList.summary([...tracks(40), title("film", { duration: 90 * minute })])).toBe(
      "2 items · 2h 10m",
    );
    expect(PlayList.size([title("unknown", { type: "track" })])).toBe("1 song");
  });
});
