import { describe, expect, test } from "bun:test";
import { Route } from "./router";

const at = (path: string) => Route.parse(`https://app.multiplex.gg${path}`);

describe("Route.parse", () => {
  test("every page has an address", () => {
    expect(at("/")).toEqual({ kind: "Home" });
    expect(at("/library")).toEqual({ kind: "Library", media: null });
    expect(at("/library/movies")).toEqual({ kind: "Library", media: "movies" });
    expect(at("/rooms")).toEqual({ kind: "Rooms" });
    expect(at("/settings")).toEqual({ kind: "Settings", page: "appearance" });
    expect(at("/settings/appearance")).toEqual({ kind: "Settings", page: "appearance" });
    expect(at("/settings/playback")).toEqual({ kind: "Settings", page: "playback" });
    expect(at("/settings/account")).toEqual({ kind: "Settings", page: "account" });
    expect(at("/settings/other")).toBeUndefined();
    expect(at("/search")).toEqual({ kind: "Search" });
    expect(at("/item/42")).toEqual({ kind: "Item", ratingKey: "42" });
    expect(at("/watch/42")).toEqual({ kind: "Watch", ratingKey: "42" });
    expect(at("/room/film-night_2")).toEqual({ kind: "Room", roomId: "film-night_2" });
  });

  test("the page of a server keeps its tab and what that is narrowed to", () => {
    const addresses = [
      "/server",
      "/server?tab=history",
      "/server?tab=history&person=81&section=2&server=haus",
      "/server?tab=top",
      "/server?tab=top&days=365&server=haus",
    ];
    for (const address of addresses) {
      const route = at(address);
      expect(route?.kind).toBe("Server");
      expect(route && Route.format(route)).toBe(address);
    }
    expect(at("/server?tab=history&person=me&section=%2F")).toEqual({
      kind: "Server",
      tab: "History",
    });
    expect(at("/server?tab=top&days=8")).toEqual({ kind: "Server", tab: "Top", days: 30 });
    expect(at("/server?tab=other")).toEqual({ kind: "Server", tab: "Now" });
  });

  test("a trailing slash, query and hash do not change the page", () => {
    expect(at("/library/tv/")).toEqual({ kind: "Library", media: "tv" });
    expect(at("/library/?sort=year")).toEqual({ kind: "Library", media: null });
    expect(at("/rooms/")).toEqual({ kind: "Rooms" });
    expect(at("/item/42?ref=shelf#top")).toEqual({ kind: "Item", ratingKey: "42" });
  });

  test("companion and invite links (?roomId=, /r/<id>) open the same room route", () => {
    expect(at("/?roomId=film-night_2")).toEqual({ kind: "Room", roomId: "film-night_2" });
    expect(at("/r/abc123")).toEqual({ kind: "Room", roomId: "abc123" });
    expect(at("/r/abc123/")).toEqual({ kind: "Room", roomId: "abc123" });
    // A room link wins over whatever page it was appended to.
    expect(at("/library/movies?roomId=abc123")).toEqual({ kind: "Room", roomId: "abc123" });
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
    expect(at("/unknown-page")).toBeUndefined();
    expect(at("/library/movies/extra")).toBeUndefined();
    expect(at("/rooms/abc")).toBeUndefined();
    expect(at("/movies/1")).toBeUndefined();
    expect(at("//evil.example/item/1")).toBeUndefined();
  });
});

describe("The server an address names", () => {
  const server = "9f2b7c0de1";

  test("everything that is on a server says which one, and round-trips", () => {
    const routes: readonly Route[] = [
      { kind: "Item", ratingKey: "102" },
      { kind: "Watch", ratingKey: "102" },
      { kind: "Collection", ratingKey: "901", title: "Heists" },
      { kind: "Playlist", ratingKey: "801", title: "Friday" },
      { kind: "Section", sectionKey: "4" },
      {
        kind: "Section",
        sectionKey: "4",
        pivot: "library",
        query: { sort: { key: "titleSort", direction: "asc" }, filters: { genre: "3" } },
      },
      { kind: "Hub", key: "/hubs/home/recentlyAdded", title: "New" },
      { kind: "Person", id: "5", name: "Ana Reyes" },
    ];
    const placed = routes.map((route) => Route.on(route, server));
    expect(placed.map(Route.format)).toEqual([
      "/item/102?server=9f2b7c0de1",
      "/watch/102?server=9f2b7c0de1",
      "/collection/901?title=Heists&server=9f2b7c0de1",
      "/playlist/801?title=Friday&server=9f2b7c0de1",
      "/library?section=4&server=9f2b7c0de1",
      "/library?section=4&pivot=library&genre=3&sort=titleSort&server=9f2b7c0de1",
      "/hub?key=%2Fhubs%2Fhome%2FrecentlyAdded&title=New&server=9f2b7c0de1",
      "/person/5?name=Ana+Reyes&server=9f2b7c0de1",
    ]);
    for (const route of placed) {
      expect(at(Route.format(route))).toEqual(route);
      expect(Route.server(route)).toBe(server);
    }
  });

  test("a page on no server does not name one", () => {
    const routes: readonly Route[] = [
      Route.home,
      { kind: "Watchlist" },
      { kind: "Settings", page: "playback" },
      { kind: "Room", roomId: "abc" },
    ];
    for (const route of routes) expect(Route.on(route, server)).toEqual(route);
    expect(at(`/room/abc?server=${server}`)).toEqual({ kind: "Room", roomId: "abc" });
  });

  test("a damaged server is no address, instead of the same number on another server", () => {
    expect(at("/item/102?server=")).toBeUndefined();
    expect(at("/item/102?server=a%2Fb")).toBeUndefined();
  });

  test("an old link without a server still opens, on the server being browsed", () => {
    expect(Route.server(at("/item/102"))).toBeUndefined();
  });
});

describe("Library addresses", () => {
  test("every media kind has a readable slug that round-trips", () => {
    expect(at("/library/tv")).toEqual({ kind: "Library", media: "tv" });
    expect(at("/library/music")).toEqual({ kind: "Library", media: "music" });
    expect(at("/library/live-tv")).toEqual({ kind: "Library", media: "liveTv" });
    expect(at("/library/photos")).toEqual({ kind: "Library", media: "photos" });
    expect(Route.format({ kind: "Library", media: "liveTv" })).toBe("/library/live-tv");
  });

  test("one library section by its Plex key lives at /library?section=<key>", () => {
    expect(at("/library?section=4")).toEqual({ kind: "Section", sectionKey: "4" });
    expect(at("/library/?section=4")).toEqual({ kind: "Section", sectionKey: "4" });
    expect(Route.format({ kind: "Section", sectionKey: "4" })).toBe("/library?section=4");
    // A key outside the pattern is not acted on; the Library opens on its first tab.
    expect(at("/library?section=%3Cx%3E")).toEqual({ kind: "Library", media: null });
    expect(at("/library?section=")).toEqual({ kind: "Library", media: null });
  });

  test("section keys, internal kind names and unknown kinds have no page", () => {
    expect(at("/library/1")).toBeUndefined();
    expect(at("/library/liveTv")).toBeUndefined();
    expect(at("/library/Movies")).toBeUndefined();
    expect(at("/library/podcasts")).toBeUndefined();
  });
});

describe("Route.format", () => {
  const routes: readonly Route[] = [
    { kind: "Home" },
    { kind: "Library", media: null },
    { kind: "Library", media: "movies" },
    { kind: "Section", sectionKey: "4" },
    { kind: "Collection", ratingKey: "901", title: "Heist & Caper" },
    { kind: "Rooms" },
    { kind: "Item", ratingKey: "9001" },
    { kind: "Watch", ratingKey: "9001" },
    { kind: "Room", roomId: "movie-night" },
  ];

  test("canonical addresses", () => {
    expect(routes.map(Route.format)).toEqual([
      "/",
      "/library",
      "/library/movies",
      "/library?section=4",
      "/collection/901?title=Heist+%26+Caper",
      "/rooms",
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
});

describe("history depth", () => {
  test("entries the app wrote carry their depth; anything else is the first entry", () => {
    expect(Route.depth(Route.state(3))).toBe(3);
    expect(Route.depth(null)).toBe(0);
    expect(Route.depth({ mpxDepth: "3" })).toBe(0);
    expect(Route.depth({ mpxDepth: -2 })).toBe(0);
    expect(Route.depth(Route.state(3, "Player"))).toBe(3);
    expect(Route.roomStep(Route.state(3, "Player"))).toBe("Player");
    expect(Route.roomStep(Route.state(3))).toBeUndefined();
    expect(Route.roomStep({ mpxRoom: "Attic" })).toBeUndefined();
  });
});
