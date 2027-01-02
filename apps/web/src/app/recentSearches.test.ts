import { expect, test } from "bun:test";
import { RecentSearches } from "./recentSearches";

test("the latest search is first, and there are five", () => {
  let recent: readonly string[] = [];
  for (const words of ["one", "two", "three", "four", "five", "six"])
    recent = RecentSearches.add(recent, words);
  expect(recent).toEqual(["six", "five", "four", "three", "two"]);
});

test("the same words move to the front, whatever their case and the space around them", () => {
  const recent = RecentSearches.add(["top gun", "Blue Exorcist"], "  blue exorcist ");
  expect(recent).toEqual(["blue exorcist", "top gun"]);
  expect(RecentSearches.add(recent, "   ")).toEqual(recent);
  expect(RecentSearches.without(recent, "TOP GUN")).toEqual(["blue exorcist"]);
});
