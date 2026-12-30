import { expect, test } from "bun:test";
import { Library, type MediaItem } from "./library";
import { ProgressMarks } from "./progressMarks";

const item = (ratingKey: string, type: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type,
  title: ratingKey,
  ...extra,
});
const show = item("show", "show", { leafCount: 20, viewedLeafCount: 4 });
const season = item("season", "season", {
  parentRatingKey: "show",
  leafCount: 10,
  viewedLeafCount: 4,
});
const episode = item("episode", "episode", {
  parentRatingKey: "season",
  grandparentRatingKey: "show",
  viewOffset: 60_000,
});

test("an episode marked watched is watched everywhere, and counts for its season and show", () => {
  const after = (other: MediaItem) => ProgressMarks.marked(other, episode, true);
  expect(Library.isWatched(after(episode))).toBe(true);
  expect(after(episode).viewOffset).toBeUndefined();
  expect(after(season).viewedLeafCount).toBe(5);
  expect(after(show).viewedLeafCount).toBe(5);
  const other = item("other", "movie");
  expect(after(other)).toBe(other);
});

test("an episode marked twice counts once", () => {
  const watched = ProgressMarks.marked(episode, episode, true);
  expect(ProgressMarks.marked(season, watched, true)).toBe(season);
  expect(ProgressMarks.marked(season, watched, false).viewedLeafCount).toBe(3);
});

test("a show marked watched or unwatched takes its seasons and episodes with it", () => {
  const watched = (other: MediaItem) => ProgressMarks.marked(other, show, true);
  expect([show, season, episode].map(watched).every(Library.isWatched)).toBe(true);
  const unwatched = (other: MediaItem) => ProgressMarks.marked(other, show, false);
  expect([show, season, episode].map(unwatched).some(Library.hasWatchProgress)).toBe(false);
});

test("a season marked watched adds what was left of it to its show", () => {
  expect(ProgressMarks.marked(show, season, true).viewedLeafCount).toBe(10);
  expect(ProgressMarks.marked(show, season, false).viewedLeafCount).toBe(0);
});

test("a newer copy brings its progress and nothing else", () => {
  const newer = item("episode", "episode", { title: "Renamed", viewCount: 1 });
  const learned = ProgressMarks.learned(episode, newer);
  expect(learned.title).toBe("episode");
  expect(Library.isWatched(learned)).toBe(true);
  expect(ProgressMarks.learned(learned, newer)).toBe(learned);
});
