import { expect, test } from "bun:test";
import type { MediaItem } from "../client/library";
import { canRemoveFromContinueWatching } from "./Details";
import { defaultSeason, resumeEpisode } from "./nextEpisode";

const season = (ratingKey: string, index: number, viewed: number): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}/children`,
  type: "season",
  title: index === 0 ? "Specials" : `Season ${index}`,
  index,
  leafCount: 10,
  viewedLeafCount: viewed,
});

test("a show opens on its first unfinished season, skipping specials", () => {
  expect(
    defaultSeason([season("s0", 0, 0), season("s1", 1, 10), season("s2", 2, 3)])?.ratingKey,
  ).toBe("s2");
  expect(defaultSeason([season("s1", 1, 10), season("s2", 2, 10)])?.ratingKey).toBe("s1");
  expect(defaultSeason([season("s0", 0, 0), season("s1", 1, 10)])?.ratingKey).toBe("s1");
  expect(defaultSeason([season("s0", 0, 0)])?.ratingKey).toBe("s0");
  expect(defaultSeason([])).toBeUndefined();
});

const show: MediaItem = {
  ratingKey: "show",
  key: "/library/metadata/show/children",
  type: "show",
  title: "Show",
};
const episode = (ratingKey: string, grandparentRatingKey: string): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "episode",
  title: "Episode",
  parentIndex: 1,
  index: 2,
  grandparentRatingKey,
});

test("a show resumes its own Continue Watching episode only", () => {
  const row = [episode("e1", "other"), episode("e2", "show")];
  expect(resumeEpisode(show, row)?.ratingKey).toBe("e2");
  expect(resumeEpisode(show, [episode("e1", "other")])).toBeUndefined();
  expect(resumeEpisode({ ...show, type: "movie" }, row)).toBeUndefined();
});

test("Remove from Continue Watching needs a listed item or its own resume point", () => {
  expect(canRemoveFromContinueWatching(show, [episode("e2", "show")])).toBe(false);
  expect(canRemoveFromContinueWatching({ ...show, viewOffset: 0 }, [])).toBe(false);
  expect(canRemoveFromContinueWatching(episode("e2", "show"), [episode("e2", "show")])).toBe(true);
  expect(canRemoveFromContinueWatching({ ...episode("e2", "show"), viewOffset: 1 }, [])).toBe(true);
});
