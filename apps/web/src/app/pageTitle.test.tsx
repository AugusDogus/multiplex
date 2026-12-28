import { expect, test } from "bun:test";
import type { MediaItem } from "../client/library";
import { PageName } from "./PageTitle";
import { Route } from "./router";

const item = (extra: Partial<MediaItem>): MediaItem => ({
  ratingKey: "1",
  key: "/library/metadata/1",
  type: "movie",
  title: "Sintel",
  ...extra,
});

const named = (path: string, library?: string) => {
  const route = Route.parse(`https://multiplex.gg${path}`);
  if (route === undefined || route.kind === "Item" || route.kind === "Watch") return undefined;
  return route.kind === "Room" ? undefined : PageName.of(route, library);
};

test("every address names its own page", () => {
  const names = [
    named("/"),
    named("/library?section=1", "Movies"),
    named("/library?section=2", "Shows"),
    named("/hub?key=/hubs/home/recent&title=New%20Films"),
    named("/collection/9?title=Blender%20Films"),
    named("/watchlist"),
    named("/rooms"),
    named("/settings/appearance"),
    named("/settings/playback"),
  ];
  expect(names).toEqual([
    "Home",
    "Movies",
    "Shows",
    "New Films",
    "Blender Films",
    "Watchlist",
    "Watch Together",
    "Appearance settings",
    "Playback settings",
  ]);
});

test("a film goes by its title, and an episode or season by its show too", () => {
  expect(PageName.item(item({ tagline: "A search" }))).toBe("Sintel");
  expect(
    PageName.item(item({ type: "episode", title: "Pilot", grandparentTitle: "Open Films" })),
  ).toBe("Open Films: Pilot");
  expect(
    PageName.item(item({ type: "season", title: "Season 1", parentTitle: "Open Films" })),
  ).toBe("Open Films: Season 1");
  expect(PageName.item(item({ type: "season", title: "Season 1" }))).toBe("Season 1");
});

test("a player and a room do not share the name of the item's own page", () => {
  const sintel = item({});
  expect(PageName.playing(PageName.item(sintel))).toBe("Playing Sintel");
  expect(PageName.room(sintel)).toBe("Watch Together: Sintel");
});
