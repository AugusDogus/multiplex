import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { renderToStaticMarkup } from "react-dom/server";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Channel, Library, MediaItem, MediaKind } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { Header, type HeaderProps, HeaderSurface, NavItems } from "./Header";
import { type Catalog, Feature, Home, ItemTile } from "./Home";
import { InAppLink } from "./inAppLink";
import { type LibraryRoute, LibraryTabs, LibraryView } from "./LibraryView";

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

const session: Session = {
  user: { id: 1, uuid: "u1", username: "augie", title: "augie" },
  token: "plex-token",
};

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

/** The nav pill's links, in order. */
const navLinks = (html: string) =>
  Array.from(
    html.matchAll(/<a class="web-nav__item" href="([^"]+)"( aria-current="page")?>([^<]+)<\/a>/g),
    (m) => ({ href: m[1], current: m[2] !== undefined, label: m[3] }),
  );

/** The year/runtime line under an item card. */
const subtitleOf = (item: MediaItem) =>
  /class="mpx-tile__subtitle">([^<]*)</.exec(
    renderToStaticMarkup(<ItemTile server={haus} item={item} channels={[]} onSelect={noop} />),
  )?.[1];

/** `n` movies in progress, keyed r0, r1, ... */
const resume = (n: number) =>
  Array.from({ length: n }, (_, i) => movie(`r${i}`, { viewOffset: 60_000 }));

describe("header", () => {
  const props: HeaderProps = {
    current: { kind: "Destination", destination: "Home" },
    pinned: [],
    overHero: true,
    status: null,
    session,
    servers: [haus, cabin],
    server: haus,
    onNavigate: noop,
    onOpenSection: noop,
    onSearch: noop,
    onSwitchServer: noop,
    onSettings: noop,
    onSignOut: noop,
  };

  test("floats clear over a hero until the page scrolls; glass everywhere else", () => {
    expect(HeaderSurface.of(true, false)).toBe("Clear");
    expect(HeaderSurface.of(true, true)).toBe("Glass");
    expect(HeaderSurface.of(false, false)).toBe("Glass");
    expect(renderToStaticMarkup(<Header {...props} />)).toContain('data-surface="Clear"');
    expect(renderToStaticMarkup(<Header {...props} overHero={false} />)).toContain(
      'data-surface="Glass"',
    );
  });

  test("three destinations as real links, the current one marked", () => {
    const html = renderToStaticMarkup(
      <Header {...props} current={{ kind: "Destination", destination: "Library" }} />,
    );
    expect(navLinks(html)).toEqual([
      { href: "/", current: false, label: "Home" },
      { href: "/library", current: true, label: "Library" },
      { href: "/rooms", current: false, label: "Rooms" },
    ]);
  });

  test("pinned libraries sit between Home and Library, in the account's pin order", () => {
    const pinned = [
      { sectionKey: "4", title: "Anime" },
      { sectionKey: "1", title: "Movies" },
      { sectionKey: "2", title: "TV Shows" },
    ];
    const html = renderToStaticMarkup(
      <Header {...props} pinned={pinned} current={{ kind: "Section", sectionKey: "1" }} />,
    );
    expect(navLinks(html)).toEqual([
      { href: "/", current: false, label: "Home" },
      { href: "/library?section=4", current: false, label: "Anime" },
      { href: "/library?section=1", current: true, label: "Movies" },
      { href: "/library?section=2", current: false, label: "TV Shows" },
      { href: "/library", current: false, label: "Library" },
      { href: "/rooms", current: false, label: "Rooms" },
    ]);
    // A section that is not pinned is still the Library.
    const other: HeaderProps["current"] = { kind: "Section", sectionKey: "9" };
    const libraryItem = NavItems.of(pinned).find(
      (item) => item.kind === "Destination" && item.destination === "Library",
    );
    expect(libraryItem && NavItems.isCurrent(libraryItem, other, pinned)).toBe(true);
  });

  test("one account pill names the server and opens switcher, settings and sign out", () => {
    const html = renderToStaticMarkup(<Header {...props} />);
    expect(html).toContain('<span class="web-account__server">Augie&#x27;s Haus</span>');
    const target = /class="web-account"[^>]*popovertarget="([^"]+)"/i.exec(html)?.[1];
    expect(target).toBeDefined();
    expect(html).toContain(`id="${target}" class="web-account-menu" popover="auto"`);
    expect(html).toMatch(/aria-pressed="true"[^>]*>.*Augie&#x27;s Haus/);
    expect(html).toMatch(/aria-pressed="false"[^>]*>.*Cabin<span class="web-muted">remote/);
    expect(html).toContain("Settings and profiles");
    expect(html).toContain("Sign out");
    // The account is no longer a separate header button, nor the server a separate label.
    expect(html.match(/augie/g)).toHaveLength(2);
  });

  test("Search teaches the palette chord", () => {
    const html = renderToStaticMarkup(<Header {...props} />);
    expect(html).toContain('aria-keyshortcuts="Meta+K Control+K /"');
    expect(html).toMatch(/<kbd class="web-kbd">K<\/kbd>/);
  });
});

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
      pinSaving={{ kind: "Idle" }}
      onTab={noop}
      onTogglePin={noop}
      onSelect={noop}
      onTune={noop}
    />,
  );

/** The Library tab bar's labels, in order. */
const tabLabels = (html: string) =>
  Array.from(html.matchAll(/class="web-tabbar__tab" href="[^"]+"[^>]*>([^<]+)</g), (m) => m[1]);

/** The header pill for a catalog, with the current link in brackets. */
const headerFor = (data: Catalog) =>
  navLinks(
    renderToStaticMarkup(
      <Header
        current={{ kind: "Section", sectionKey: "2" }}
        pinned={LibraryTabs.pinned(data).map((l) => ({
          sectionKey: l.section.key,
          title: LibraryTabs.title(l),
        }))}
        overHero={false}
        status={null}
        session={session}
        servers={[haus]}
        server={haus}
        onNavigate={noop}
        onOpenSection={noop}
        onSearch={noop}
        onSwitchServer={noop}
        onSettings={noop}
        onSignOut={noop}
      />,
    ),
  ).map((l) => (l.current ? `[${l.label}]` : l.label));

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

  test("tab links carry their address; the current tab is marked and its grid shaped", () => {
    const data = catalog({ libraries: [library("1", "movies"), library("3", "music")] });
    const html = render(data, "music");
    expect(html).toContain('<h1 class="web-library__title">Library</h1>');
    // The account pill already names the server; the Library header does not repeat it.
    expect(html).not.toContain("Augie&#x27;s Haus");
    expect(html).toContain('href="/library?section=1"');
    expect(html).toMatch(/href="\/library\?section=3" aria-current="page">Music</);
    expect(html).not.toContain("TV Shows");
    expect(html).toContain('data-shape="square"');
    expect(render(data, null)).toContain('data-shape="poster"');
  });

  test("every section is its own tab under its real title, even two of one kind", () => {
    const data = catalog({ libraries: [films, tvShows, anime], channels: [channel] });
    expect(tabLabels(render(data, null))).toEqual(["Movies", "TV Shows", "Anime", "Live TV"]);
    const html = render(data, { kind: "Section", sectionKey: "4" });
    expect(html).toMatch(/href="\/library\?section=4" aria-current="page">Anime</);
    expect(html).toContain('aria-label="Anime items"');
    expect(html).not.toContain('aria-label="TV Shows items"');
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
    expect(tabLabels(render(data, null))).toEqual(["Anime", "Movies", "TV Shows"]);
  });

  test("the shown section offers Pin or Unpin; Live TV offers neither", () => {
    const data = catalog({
      libraries: [films, anime],
      channels: [channel],
      pinned: [pinOf(anime)],
    });
    expect(render(data, { kind: "Section", sectionKey: "4" })).toMatch(
      /aria-label="Unpin Anime from the top bar"[^>]*>.*Unpin<\/button>/,
    );
    expect(render(data, { kind: "Section", sectionKey: "1" })).toMatch(
      /aria-label="Pin Movies to the top bar"[^>]*>.*Pin<\/button>/,
    );
    expect(render(data, "liveTv")).not.toContain("to the top bar");
    const saving = renderToStaticMarkup(
      <LibraryView
        client={fromPartial<WebClient>({})}
        catalog={data}
        route={{ kind: "Section", sectionKey: "1" }}
        pinSaving={{ kind: "Saving", sectionKey: "1" }}
        onTab={noop}
        onTogglePin={noop}
        onSelect={noop}
        onTune={noop}
      />,
    );
    expect(saving).toMatch(/aria-busy="true" disabled=""/);
  });

  test("pinning and unpinning a section updates the header pill", () => {
    const before = catalog({ libraries: [films, tvShows, anime], pinned: [pinOf(anime)] });
    expect(headerFor(before)).toEqual(["Home", "Anime", "[Library]", "Rooms"]);
    const pinned = { ...before, pinned: SidebarPins.apply(before.pinned, pinOf(tvShows), "pin") };
    expect(headerFor(pinned)).toEqual(["Home", "Anime", "[TV Shows]", "Library", "Rooms"]);
    expect(render(pinned, { kind: "Section", sectionKey: "2" })).toContain("Unpin");
    const unpinned = { ...pinned, pinned: SidebarPins.apply(pinned.pinned, pinOf(anime), "unpin") };
    expect(headerFor(unpinned)).toEqual(["Home", "[TV Shows]", "Library", "Rooms"]);
  });

  test("Live TV shows tunable channel cards from the guide", () => {
    const html = render(catalog({ channels: [channel] }), "liveTv");
    expect(html).toMatch(/href="\/library\/live-tv" aria-current="page">Live TV</);
    expect(html).toContain('data-shape="channel"');
    expect(html).toContain("Multiplex TV");
    expect(html).not.toContain("Sort by");
  });

  test("movie cards show runtime beside the year, as on Desktop", () => {
    expect(subtitleOf(movie("m1", { duration: 7_200_000 }))).toBe("2005 · 2h");
    expect(subtitleOf(movie("m1", { duration: 7_260_000 }))).toBe("2005 · 2h 1m");
    expect(subtitleOf(movie("m1", { duration: 2_700_000 }))).toBe("2005 · 45m");
    expect(subtitleOf(movie("m1"))).toBe("2005");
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

  test("the item count matches what the grid draws, plus pages still to load", () => {
    expect(LibraryTabs.count(3, 3, 3)).toBe(3);
    // Two loaded items the grid cannot draw (for example seasons) are not counted.
    expect(LibraryTabs.count(5, 3, 5)).toBe(3);
    expect(LibraryTabs.count(60, 58, 100)).toBe(98);
  });

  test("a server with nothing to browse says so", () => {
    expect(render(catalog(), null)).toContain("has no movie, TV, music, Live TV or photo");
  });
});

describe("Home", () => {
  test("the hero resumes Continue Watching first, presenting an episode as its show", () => {
    const episode: MediaItem = {
      ...movie("e1"),
      type: "episode",
      title: "The White Hole",
      grandparentTitle: "Futurama",
      grandparentArt: "/show/art",
      parentIndex: 10,
      index: 10,
      viewOffset: 60_000,
      duration: 1_200_000,
    };
    const feature = Feature.of(
      catalog({ libraries: [library("1", "movies", [movie("m1")])], continueWatching: [episode] }),
    );
    expect(feature).toMatchObject({
      title: "Futurama",
      meta: ["S10 · E10", "The White Hole", "19m left"],
      art: "/show/art",
      action: "Resume",
    });
  });

  test("without anything to resume the hero plays the first watchable title", () => {
    const feature = Feature.of(
      catalog({ libraries: [library("1", "movies", [movie("m1", { duration: 7_260_000 })])] }),
    );
    expect(feature).toMatchObject({ title: "Movie m1", meta: ["2005", "2h 1m"], action: "Play" });
    expect(Feature.of(catalog())).toBeUndefined();
  });

  test("a full Continue Watching row drops the featured item; a short row keeps it", () => {
    const featureOf = (continueWatching: readonly MediaItem[]) =>
      Feature.of(catalog({ continueWatching }));
    const full = resume(4);
    expect(Feature.resumeShelf(full, featureOf(full)).map((i) => i.ratingKey)).toEqual([
      "r1",
      "r2",
      "r3",
    ]);
    const short = resume(3);
    expect(Feature.resumeShelf(short, featureOf(short))).toEqual(short);
    expect(Feature.resumeShelf(full, undefined)).toEqual(full);

    const html = renderToStaticMarkup(
      <Home
        catalog={catalog({ continueWatching: full })}
        watchlist={{ kind: "Unknown" }}
        onSelectWatchlist={noop}
        onSelect={noop}
        onPlay={noop}
        onWatchTogether={noop}
        onTune={noop}
        onOpenLibrary={noop}
      />,
    );
    // The hero names Movie r0 once; the shelf below starts at Movie r1.
    expect(html.match(/Movie r0/g)).toHaveLength(2);
    expect(html).toContain('aria-label="Movie r1, 2005"');
  });

  test("library shelves drill into the Library and name their server", () => {
    const html = renderToStaticMarkup(
      <Home
        catalog={catalog({ libraries: [library("1", "movies", [movie("m1")])] })}
        watchlist={{ kind: "Unknown" }}
        onSelectWatchlist={noop}
        onSelect={noop}
        onPlay={noop}
        onWatchTogether={noop}
        onTune={noop}
        onOpenLibrary={noop}
      />,
    );
    expect(html).toMatch(/class="mpx-shelf__link">Movies<span aria-hidden="true"> ›<\/span>/);
    expect(html).toContain('<p class="mpx-shelf__subtitle">Augie&#x27;s Haus</p>');
    expect(html).toMatch(/data-variant="primary">.*Play<\/button>/);
    expect(html).toMatch(/data-variant="glass">.*Watch Together<\/button>/);
  });
});
