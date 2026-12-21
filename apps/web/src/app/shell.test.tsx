import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { renderToStaticMarkup } from "react-dom/server";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Channel, Library, MediaItem, MediaKind } from "../client/library";
import { Header, type HeaderProps, HeaderSurface } from "./Header";
import { type Catalog, Feature, Home, ItemTile } from "./Home";
import { InAppLink } from "./inAppLink";
import { LibraryTabs, LibraryView } from "./LibraryView";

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
  ...extra,
});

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
    destination: "Home",
    overHero: true,
    status: null,
    session,
    servers: [haus, cabin],
    server: haus,
    onNavigate: noop,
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
    const html = renderToStaticMarkup(<Header {...props} destination="Library" />);
    const links = Array.from(
      html.matchAll(/<a class="web-nav__item" href="([^"]+)"( aria-current="page")?>(\w+)<\/a>/g),
      (m) => ({ href: m[1], current: m[2] !== undefined, label: m[3] }),
    );
    expect(links).toEqual([
      { href: "/", current: false, label: "Home" },
      { href: "/library", current: true, label: "Library" },
      { href: "/rooms", current: false, label: "Rooms" },
    ]);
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

const render = (data: Catalog, media: MediaKind | null) =>
  renderToStaticMarkup(
    <LibraryView
      client={fromPartial<WebClient>({})}
      catalog={data}
      media={media}
      onKind={noop}
      onSelect={noop}
      onTune={noop}
    />,
  );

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

  test("bare /library and unknown kinds land on the first tab the server has", () => {
    expect(LibraryTabs.resolve(["tv", "music"], null)).toBe("tv");
    expect(LibraryTabs.resolve(["tv", "music"], "music")).toBe("music");
    expect(LibraryTabs.resolve(["tv", "music"], "photos")).toBe("tv");
    expect(LibraryTabs.resolve([], null)).toBeUndefined();
  });

  test("tab links carry their address; the current tab is marked and its grid shaped", () => {
    const data = catalog({ libraries: [library("1", "movies"), library("3", "music")] });
    const html = render(data, "music");
    expect(html).toContain('<h1 class="web-library__title">Library</h1>');
    // The account pill already names the server; the Library header does not repeat it.
    expect(html).not.toContain("Augie&#x27;s Haus");
    expect(html).toContain('href="/library/movies"');
    expect(html).toMatch(/href="\/library\/music" aria-current="page">Music</);
    expect(html).not.toContain("TV Shows");
    expect(html).toContain('data-shape="square"');
    expect(render(data, null)).toContain('data-shape="poster"');
  });

  test("several sections of one kind each get a title; a single one does not", () => {
    const two = catalog({
      libraries: [
        { ...library("1", "movies"), section: { key: "1", type: "movie", title: "Films" } },
        { ...library("4", "movies"), section: { key: "4", type: "movie", title: "4K" } },
      ],
    });
    expect(render(two, "movies").match(/web-library__section-title/g)).toHaveLength(2);
    const one = catalog({ libraries: [library("1", "movies")] });
    expect(render(one, "movies")).not.toContain("web-library__section-title");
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
