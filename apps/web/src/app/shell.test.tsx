import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { renderToStaticMarkup } from "react-dom/server";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Channel, Library, MediaItem, MediaKind } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { type Room, Together } from "../client/together";
import { WatchTogetherRow } from "../components/v1/WatchTogetherRow";
import { type Catalog, Home, homeRows, ItemTile } from "./Home";
import { InAppLink } from "./inAppLink";
import { type LibraryRoute, LibraryTabs, LibraryView } from "./LibraryView";
import { browsedCategories, browsedLibraries } from "./SearchPage";
import { begunOf } from "./testHome";

const noop = () => {};

const server = (name: string, machineIdentifier: string, local = true): VerifiedServer => ({
  name,
  machineIdentifier,
  uri: `https://${machineIdentifier}.plex.direct:32400`,
  accessToken: "token",
  local,
  relay: false,
});
const haus = server("Augie's Haus", "haus");
const cabin = server("Cabin", "cabin", false);

const movie = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Movie ${ratingKey}`,
  year: 2005,
  Media: [fromPartial({ Part: [fromPartial({ key: `/parts/${ratingKey}` })] })],
  ...extra,
});

/** One drawable item of each kind, so a fixture library has something to show by default. */
const sampleType: Record<MediaKind, string> = {
  movies: "movie",
  tv: "show",
  liveTv: "channel",
  music: "artist",
  photos: "photo",
};

const library = (
  key: string,
  kind: MediaKind,
  items: readonly MediaItem[] = [movie(`${key}-sample`, { type: sampleType[kind] })],
): Library => ({
  kind,
  section: { key, type: kind, title: "" },
  items,
});

const channel: Channel = { id: "ch1", title: "Multiplex TV", epgIdentifier: "epg", vcn: "2" };

const catalog = (extra: Partial<Catalog> = {}): Catalog => ({
  server: haus,
  libraries: [],
  channels: [],
  continueWatching: [],
  hubs: [],
  pinned: [],
  ...extra,
});

/** A section with its real Plex title and type, as `/library/sections` lists it. */
const titled = (key: string, kind: MediaKind, title: string, type: string): Library => ({
  ...library(key, kind),
  section: { key, type, title },
});
const anime = titled("4", "tv", "Anime", "show");
const tvShows = titled("2", "tv", "TV Shows", "show");
const films = titled("1", "movies", "Movies", "movie");
const pinOf = (l: Library, on = haus): PinnedSource => SidebarPins.forSection(on, l.section, true);

/** The year/runtime line under an item card. */
const subtitleOf = (item: MediaItem) =>
  /class="text-muted-foreground text-xs leading-tight"><div class="truncate">([^<]*)</.exec(
    renderToStaticMarkup(<ItemTile item={item} onSelect={noop} />),
  )?.[1];

const click = (extra: Partial<Parameters<typeof InAppLink.follow>[0]> = {}) => {
  const seen: string[] = [];
  InAppLink.follow(
    {
      button: 0,
      metaKey: false,
      ctrlKey: false,
      shiftKey: false,
      altKey: false,
      defaultPrevented: false,
      preventDefault: () => seen.push("prevented"),
      ...extra,
    },
    () => seen.push("navigated"),
  );
  return seen;
};

describe("in-app links", () => {
  test("a plain click stays in the app; modified and middle clicks go to the browser", () => {
    expect(click()).toEqual(["prevented", "navigated"]);
    expect(click({ metaKey: true })).toEqual([]);
    expect(click({ ctrlKey: true })).toEqual([]);
    expect(click({ shiftKey: true })).toEqual([]);
    expect(click({ button: 1 })).toEqual([]);
    expect(click({ defaultPrevented: true })).toEqual([]);
  });
});

const render = (data: Catalog, route: MediaKind | null | LibraryRoute) =>
  renderToStaticMarkup(
    <LibraryView
      client={fromPartial<WebClient>({})}
      catalog={data}
      route={
        route !== null && typeof route === "object" ? route : { kind: "Library", media: route }
      }
      onRoute={noop}
      onOpenHub={noop}
      onSelect={noop}
      onOpenCollection={noop}
      onTune={noop}
      onOpenPlaylist={noop}
    />,
  );

const showTile = (type: string) =>
  renderToStaticMarkup(
    <ItemTile
      item={{ ratingKey: "s1", key: "/s1", type, title: "Night Shift" }}
      onSelect={noop}
      onPlay={noop}
    />,
  );

const pinnedTitles = (data: Catalog) => LibraryTabs.pinned(data).map(LibraryTabs.title);

/** What Search shows of a library with these categories. */
const browsedOf = (...titles: readonly string[]) =>
  browsedCategories(titles.map((title) => ({ key: title, title }))).map(({ title }) => title);

describe("Library", () => {
  test("tabs show only the kinds the server has, in shared tab order", () => {
    const full = catalog({
      libraries: [
        library("5", "photos"),
        library("3", "music"),
        library("1", "movies"),
        library("2", "tv"),
      ],
      channels: [channel],
    });
    expect(LibraryTabs.available(full)).toEqual(["movies", "tv", "music", "liveTv", "photos"]);
    expect(LibraryTabs.available(catalog({ libraries: [library("2", "tv")] }))).toEqual(["tv"]);
    expect(LibraryTabs.available(catalog())).toEqual([]);
  });

  test("bare /library and unknown kinds or sections land on the first tab the server has", () => {
    const tabs = LibraryTabs.of(
      catalog({ libraries: [library("2", "tv"), library("3", "music")] }),
    );
    const keyOf = (route: LibraryRoute) => {
      const tab = LibraryTabs.select(tabs, route);
      return tab?.kind === "Section" ? tab.library.section.key : tab?.kind;
    };
    expect(keyOf({ kind: "Library", media: null })).toBe("2");
    expect(keyOf({ kind: "Library", media: "music" })).toBe("3");
    expect(keyOf({ kind: "Library", media: "photos" })).toBe("2");
    expect(keyOf({ kind: "Section", sectionKey: "3" })).toBe("3");
    expect(keyOf({ kind: "Section", sectionKey: "99" })).toBe("2");
    expect(LibraryTabs.select([], { kind: "Library", media: null })).toBeUndefined();
  });

  test("a library opens on Recommended; its address picks another tab", () => {
    const route: LibraryRoute = { kind: "Section", sectionKey: "1" };
    const data = catalog({ libraries: [films] });
    const pivots = LibraryTabs.pivots(data, "1", route);
    expect(LibraryTabs.pivot(route, pivots)).toBe("recommended");
    expect(LibraryTabs.pivot({ ...route, pivot: "categories" }, pivots)).toBe("categories");
    expect(render(data, route)).toContain("Loading Movies recommendations");
    expect(render(data, { ...route, pivot: "categories" })).toContain("Loading Movies categories");
    const browse = render(data, { ...route, pivot: "library" });
    expect(browse).toContain('aria-label="Sort by Title, ascending"');
    expect(browse).toContain("Loading Movies");
  });

  test("a library has the tabs its server offers, and the one its address asks for", () => {
    const route: LibraryRoute = { kind: "Section", sectionKey: "1" };
    const all = ["recommended", "library", "collections", "playlists", "categories"] as const;
    expect(LibraryTabs.pivots(catalog({ libraries: [films] }), "1", route)).toEqual(all);
    const data = catalog({ libraries: [films], pivots: { "1": ["library", "playlists"] } });
    const pivots = LibraryTabs.pivots(data, "1", route);
    expect(pivots).toEqual(["library", "playlists"]);
    expect(LibraryTabs.pivot(route, pivots)).toBe("library");
    expect(LibraryTabs.pivots(data, "1", { ...route, pivot: "categories" })).toEqual([
      "library",
      "playlists",
      "categories",
    ]);
    // A library that the server did not name keeps them all.
    expect(LibraryTabs.pivots(data, "2", route)).toEqual(all);
  });

  test("every section is its own library under its real title, even two of one kind", () => {
    const tabs = LibraryTabs.of(
      catalog({ libraries: [films, tvShows, anime], channels: [channel] }),
    );
    expect(tabs.map(LibraryTabs.label)).toEqual(["Movies", "TV Shows", "Anime", "Live TV"]);
  });

  test("pinned sections come first in pin order; pins elsewhere or of empty sections are skipped", () => {
    const empty = titled("7", "movies", "Empty", "movie");
    const data = catalog({
      libraries: [films, tvShows, anime, { ...empty, items: [] }],
      pinned: [
        pinOf(anime),
        pinOf(tvShows, cabin),
        pinOf(empty),
        pinOf(titled("8", "tv", "Gone", "show")),
        pinOf(films),
      ],
    });
    expect(LibraryTabs.pinned(data).map((l) => l.section.title)).toEqual(["Anime", "Movies"]);
    expect(LibraryTabs.of(data).map(LibraryTabs.label)).toEqual(["Anime", "Movies", "TV Shows"]);
  });

  test("Search browses the pinned film and show libraries, or all of them, and three at most", () => {
    const music = titled("3", "music", "Music", "artist");
    const more = titled("5", "movies", "Shorts", "movie");
    const libraries = [films, tvShows, music, anime, more];
    const named = (pinned: readonly PinnedSource[]) =>
      browsedLibraries(catalog({ libraries, pinned })).map((l) => l.section.title);
    expect(named([pinOf(music), pinOf(anime)])).toEqual(["Anime"]);
    expect(named([pinOf(music)])).toEqual(["Movies", "Shorts", "TV Shows"]);
  });

  test("Search shows the well-known categories first, then the others in the server's order", () => {
    expect(
      browsedOf(
        "4-Koma manga",
        "Air force",
        "animation",
        "Angst",
        "Comedy",
        "DRAMA",
        "Science Fiction",
      ),
    ).toEqual(["Comedy", "DRAMA", "Science Fiction", "animation", "4-Koma manga", "Air force"]);
    // Another language matches none.
    expect(browsedOf("Abenteuer", "Drama-Serie", "Komödie")).toEqual([
      "Abenteuer",
      "Drama-Serie",
      "Komödie",
    ]);
  });

  test("pinning and unpinning a library updates the sidebar at once", () => {
    const before = catalog({ libraries: [films, tvShows, anime], pinned: [pinOf(anime)] });
    expect(pinnedTitles(before)).toEqual(["Anime"]);
    const pinned = { ...before, pinned: SidebarPins.apply(before.pinned, pinOf(tvShows), "pin") };
    expect(pinnedTitles(pinned)).toEqual(["Anime", "TV Shows"]);
    const unpinned = { ...pinned, pinned: SidebarPins.apply(pinned.pinned, pinOf(anime), "unpin") };
    expect(pinnedTitles(unpinned)).toEqual(["TV Shows"]);
  });

  test("Live TV is a guide of channels to tune, not cards", () => {
    const html = render(catalog({ channels: [channel] }), "liveTv");
    expect(html).toContain('aria-label="TV guide"');
    expect(html).toContain('aria-label="Watch Multiplex TV"');
    expect(html).toMatch(/>Now (<!-- -->)?\d/);
    expect(html).not.toContain("Sort by");
  });

  test("shows and seasons play from their poster, and albums open", () => {
    expect(showTile("show")).toContain('aria-label="Play Night Shift"');
    expect(showTile("season")).toContain('aria-label="Play Night Shift"');
    expect(showTile("album")).not.toContain('aria-label="Play Night Shift"');
  });

  test("everything in a row takes the shape of its library's titles", () => {
    const data = catalog({ libraries: [films, titled("3", "music", "Music", "artist")] });
    expect(LibraryTabs.rowShape(data, "/library/sections/3/all?sort=addedAt:desc")).toBe("square");
    expect(LibraryTabs.rowShape(data, "/hubs/sections/1/continueWatching/items")).toBe("poster");
    expect(LibraryTabs.rowShape(data, "/hubs/home/recentlyAdded?type=1")).toBe("poster");
  });

  test("movie cards show the year alone, as v1 did", () => {
    expect(subtitleOf(movie("m1", { duration: 7_200_000 }))).toBe("2005");
    expect(subtitleOf(movie("m1", { type: "show", duration: 1_320_000 }))).toBe("2005");
  });

  test("sections with nothing to show get no tab and no grid", () => {
    const data = catalog({
      libraries: [library("1", "movies"), library("2", "tv", []), library("3", "music", [])],
    });
    expect(LibraryTabs.available(data)).toEqual(["movies"]);
    // Seasons alone are not drawn in a TV grid, so they do not make a tab either.
    const seasons = library("4", "tv", [movie("s1", { type: "season" })]);
    expect(LibraryTabs.available(catalog({ libraries: [seasons] }))).toEqual([]);
  });

  test("a server with nothing to browse says so", () => {
    expect(render(catalog(), null)).toContain("has no movie, TV, music, Live TV or photo");
  });
});

const renderHome = (data: Catalog) =>
  renderToStaticMarkup(
    <Home
      catalog={data}
      watchlist={{ kind: "Unknown" }}
      onSelectWatchlist={noop}
      onSelect={noop}
      onPlay={noop}
      begun={begunOf(data)}
      onWatchTogether={noop}
      onOpenHub={noop}
      onOpenWatchlist={noop}
    />,
  );
/** Home's row with one room, for which Home has `known` already. */
const renderRoom = (room: Room, known?: MediaItem) =>
  renderToStaticMarkup(
    <WatchTogetherRow
      rooms={[room]}
      source={{ client: fromPartial<WebClient>({}), servers: [haus] }}
      knownTitle={() => known}
      onOpenRoom={noop}
      onRemoveRoom={() => Promise.resolve(true)}
    />,
  );
/** A room playing Movie m1 from the named server. */
const roomOn = (machineIdentifier: string): Room => ({
  id: "r1",
  title: "Movie night",
  sourceUri: Together.sourceUri(machineIdentifier, "/library/metadata/m1"),
  users: [],
});
const rowTitles = (html: string) =>
  Array.from(html.matchAll(/<h2[^>]*>(?:<a[^>]*>)?([^<]+)/g), (m) => m[1]);

describe("Home", () => {
  const hub = {
    id: "home.movies.recent",
    title: "Recently Added Movies",
    key: "/library/sections/1/all?sort=addedAt:desc",
    items: [movie("m1")],
  };

  test("Continue Watching, then the server's own rows and nothing else", () => {
    const html = renderHome(
      catalog({
        libraries: [library("1", "movies"), library("3", "music")],
        channels: [channel],
        continueWatching: [movie("r0", { viewOffset: 60_000 })],
        hubs: [hub],
      }),
    );
    expect(rowTitles(html)).toEqual(["Continue Watching", "Recently Added Movies"]);
    expect(html).toContain('aria-label="Movie r0, 2005"');
    expect(html).toContain(
      'href="/hub?key=%2Flibrary%2Fsections%2F1%2Fall%3Fsort%3DaddedAt%3Adesc&amp;title=Recently+Added+Movies"',
    );
  });

  test("a room shows the poster of what it plays, and the show of an episode", () => {
    const poster = "https://image.example/show.jpg";
    const episode = movie("m1", {
      type: "episode",
      title: "Pilot",
      grandparentTitle: "Night Shift",
      grandparentThumb: poster,
    });
    const html = renderRoom({ ...roomOn("haus"), title: "Pilot" }, episode);
    expect(html).toContain(poster);
    expect(html).toContain(">Night Shift</h3>");
    expect(html).toContain('aria-label="Options for Night Shift"');
    expect(html).not.toContain("Pilot");
  });

  test("a room is an empty box while its title loads, and its own name without its server", () => {
    const loading = renderRoom(roomOn("haus"));
    expect(loading).toContain('data-slot="skeleton"');
    expect(loading).not.toContain("<img");
    expect(loading).not.toContain(">Movie night</h3>");
    expect(renderRoom(roomOn("cabin"))).toContain(">Movie night</h3>");
  });

  test("a server without Home rows shows what each movie and show library added last", () => {
    const rows = homeRows(
      catalog({ libraries: [films, tvShows, library("3", "music"), library("9", "tv", [])] }),
    );
    expect(rows.map((row) => row.title)).toEqual([
      "Recently Added in Movies",
      "Recently Added in TV Shows",
    ]);
  });
});
