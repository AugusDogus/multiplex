import { describe, expect, test } from "bun:test";
import { Route } from "./router";

const at = (path: string) => Route.parse(`https://app.multiplex.gg${path}`);

describe("Route.parse", () => {
  test("every page has an address", () => {
    expect(at("/")).toEqual({ kind: "Home" });
    expect(at("/library/1")).toEqual({ kind: "Library", sectionKey: "1" });
    expect(at("/item/42")).toEqual({ kind: "Item", ratingKey: "42" });
    expect(at("/watch/42")).toEqual({ kind: "Watch", ratingKey: "42" });
    expect(at("/room/film-night_2")).toEqual({ kind: "Room", roomId: "film-night_2" });
  });

  test("a trailing slash, query and hash do not change the page", () => {
    expect(at("/library/1/")).toEqual({ kind: "Library", sectionKey: "1" });
    expect(at("/item/42?ref=shelf#top")).toEqual({ kind: "Item", ratingKey: "42" });
  });

  test("companion and invite links (?roomId=, /r/<id>) open the same room route", () => {
    expect(at("/?roomId=film-night_2")).toEqual({ kind: "Room", roomId: "film-night_2" });
    expect(at("/r/abc123")).toEqual({ kind: "Room", roomId: "abc123" });
    expect(at("/r/abc123/")).toEqual({ kind: "Room", roomId: "abc123" });
    // A room link wins over whatever page it was appended to.
    expect(at("/library/1?roomId=abc123")).toEqual({ kind: "Room", roomId: "abc123" });
  });

  test("/watch/<key> is solo playback, not a room link", () => {
    expect(at("/watch/abc123/")).toEqual({ kind: "Watch", ratingKey: "abc123" });
  });

  test("anything outside the key pattern is ignored", () => {
    expect(at("/?roomId=")).toEqual({ kind: "Home" });
    expect(at("/?roomId=%3Cscript%3E")).toEqual({ kind: "Home" });
    expect(at("/r/a%2Fb")).toBeUndefined();
    expect(at("/item/%E0%A4%A")).toBeUndefined();
    expect(at(`/r/${"x".repeat(129)}`)).toBeUndefined();
    expect(Route.parse("not a url")).toBeUndefined();
  });

  test("unknown paths have no page, so the app can fall back instead of guessing", () => {
    expect(at("/settings")).toBeUndefined();
    expect(at("/library")).toBeUndefined();
    expect(at("/library/1/extra")).toBeUndefined();
    expect(at("/movies/1")).toBeUndefined();
    expect(at("//evil.example/item/1")).toBeUndefined();
  });
});

describe("Route.format", () => {
  const routes: readonly Route[] = [
    { kind: "Home" },
    { kind: "Library", sectionKey: "3" },
    { kind: "Item", ratingKey: "9001" },
    { kind: "Watch", ratingKey: "9001" },
    { kind: "Room", roomId: "movie-night" },
  ];

  test("canonical addresses", () => {
    expect(routes.map(Route.format)).toEqual([
      "/",
      "/library/3",
      "/item/9001",
      "/watch/9001",
      "/room/movie-night",
    ]);
  });

  test("format then parse round-trips every route", () => {
    for (const route of routes) expect(at(Route.format(route))).toEqual(route);
  });

  test("legacy room links canonicalise to /room/<id>", () => {
    const legacy = at("/r/abc123");
    expect(legacy && Route.format(legacy)).toBe("/room/abc123");
    expect(Route.href({ kind: "Room", roomId: "abc123" }, "https://app.multiplex.gg")).toBe(
      "https://app.multiplex.gg/room/abc123",
    );
  });

  test("same compares by address", () => {
    expect(Route.same({ kind: "Item", ratingKey: "1" }, { kind: "Item", ratingKey: "1" })).toBe(
      true,
    );
    expect(Route.same({ kind: "Item", ratingKey: "1" }, { kind: "Watch", ratingKey: "1" })).toBe(
      false,
    );
  });
});

describe("history depth", () => {
  test("entries the app wrote carry their depth; anything else is the first entry", () => {
    expect(Route.depth(Route.state(3))).toBe(3);
    expect(Route.depth(null)).toBe(0);
    expect(Route.depth({ mpxDepth: "3" })).toBe(0);
    expect(Route.depth({ mpxDepth: -2 })).toBe(0);
  });
});
