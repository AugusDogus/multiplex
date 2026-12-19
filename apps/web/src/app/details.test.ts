import { expect, test } from "bun:test";
import type { MediaItem } from "../client/library";
import { defaultSeason } from "./Details";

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
  expect(defaultSeason([])).toBeUndefined();
});
