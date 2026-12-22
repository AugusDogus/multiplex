import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { ReactElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Collection, MediaItem } from "../client/library";
import type { Playlist } from "../client/playlists";
import type { WatchlistEntry } from "../client/watchlist";
import { canRemoveFromContinueWatching, Details, PlaylistForm } from "./Details";
import { type Catalog, Home, type WatchlistState } from "./Home";
import { ListBody, type OpenList, type SectionExtras, SectionShelves } from "./LibraryView";

const noop = () => {};
const accepted = () => Promise.resolve(true);
const client = fromPartial<WebClient>({});

const server: VerifiedServer = {
  name: "Augie's Haus",
  machineIdentifier: "haus",
  uri: "https://haus.plex.direct:32400",
  accessToken: "token",
  local: true,
  relay: false,
};

const movie = (ratingKey: string, extra: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  guid: `plex://movie/d${ratingKey}`,
  type: "movie",
  title: `Movie ${ratingKey}`,
  year: 2005,
  Media: [fromPartial({ Part: [fromPartial({ key: `/parts/${ratingKey}` })] })],
  ...extra,
});

const catalog = (extra: Partial<Catalog> = {}): Catalog => ({
  server,
  libraries: [],
  channels: [],
  continueWatching: [],
  pinned: [],
  ...extra,
});

const entry = (ratingKey: string, extra: Partial<WatchlistEntry> = {}): WatchlistEntry => ({
  ratingKey,
  guid: `plex://movie/${ratingKey}`,
  type: "movie",
  title: `Wanted ${ratingKey}`,
  ...extra,
});
const known = (...entries: WatchlistEntry[]): WatchlistState => ({ kind: "Known", entries });

const playlist = (ratingKey: string, extra: Partial<Playlist> = {}): Playlist => ({
  ratingKey,
  key: `/playlists/${ratingKey}/items`,
  title: `Playlist ${ratingKey}`,
  playlistType: "video",
  ...extra,
});
const collection: Collection = {
  ratingKey: "901",
  key: "/library/collections/901/children",
  title: "Sci-Fi Classics",
  childCount: 2,
  thumb: "/library/collections/901/thumb",
};

const html = (element: ReactElement) => renderToStaticMarkup(element);

const home = (watchlist: WatchlistState) =>
  html(
    <Home
      catalog={catalog()}
      watchlist={watchlist}
      onSelect={noop}
      onSelectWatchlist={noop}
      onPlay={noop}
      onWatchTogether={noop}
      onTune={noop}
      onOpenLibrary={noop}
    />,
  );

const details = (item: MediaItem, data: Catalog, watchlist: WatchlistState) =>
  html(
    <Details
      client={client}
      catalog={data}
      item={item}
      watchlist={watchlist}
      onSelect={noop}
      onPlay={noop}
      onWatchTogether={noop}
      onChanged={noop}
      onSetWatchlist={accepted}
      onRemoveFromContinueWatching={accepted}
    />,
  );

const form = (item: MediaItem, playlists: readonly Playlist[]) =>
  html(
    <PlaylistForm
      client={client}
      server={server}
      item={item}
      playlists={playlists}
      onCreated={noop}
    />,
  );

const shelves = (extras: SectionExtras) =>
  html(<SectionShelves catalog={catalog()} extras={extras} onSelect={noop} onOpen={noop} />);

const body = (list: OpenList, overrides: Partial<Parameters<typeof ListBody>[0]> = {}) =>
  html(
    <ListBody
      catalog={catalog()}
      list={list}
      shape="poster"
      items={{ kind: "Loaded", items: [movie("101"), movie("102")] }}
      deleting={{ kind: "Idle" }}
      onBack={noop}
      onRetry={noop}
      onDelete={noop}
      onCancelDelete={noop}
      onSelect={noop}
      {...overrides}
    />,
  );
describe("Home watchlist shelf", () => {
  test("a known, non-empty watchlist is a Watchlist shelf of posters with years", () => {
    const page = home(
      known(entry("a", { year: 2025, thumb: "https://metadata-static.plex.tv/a.jpg" }), entry("b")),
    );
    expect(page).toContain(">Watchlist<");
    expect(page).toContain('aria-label="Wanted a, 2025"');
    expect(page).toContain('aria-label="View details for Wanted b"');
    expect(page).toContain("https://metadata-static.plex.tv/a.jpg");
  });

  test("an unknown or empty watchlist shows no shelf", () => {
    expect(home({ kind: "Unknown" })).not.toContain("Watchlist");
    expect(home(known())).not.toContain("Watchlist");
  });
});

describe("Details: Continue Watching and watchlist", () => {
  test("Remove from Continue Watching is offered for listed or partly watched items only", () => {
    expect(canRemoveFromContinueWatching(movie("1"), [movie("1")])).toBe(true);
    expect(
      canRemoveFromContinueWatching(movie("1", { viewOffset: 60_000, duration: 120_000 }), []),
    ).toBe(true);
    expect(canRemoveFromContinueWatching(movie("1"), [movie("2")])).toBe(false);
    expect(details(movie("1"), catalog({ continueWatching: [movie("1")] }), known())).toContain(
      "More options for",
    );
  });

  test("the watchlist toggle says where the title is", () => {
    const on = details(movie("1"), catalog(), known(entry("d1")));
    expect(on).toMatch(/aria-pressed="true"[^>]*>.*Remove from Watchlist</);
    const off = details(movie("1"), catalog(), known(entry("other")));
    expect(off).toMatch(/aria-pressed="false"[^>]*>.*Add to Watchlist</);
  });

  test("no toggle before the watchlist loads, without a plex:// GUID, or for episodes", () => {
    const toggle = /(Add to|Remove from) Watchlist/;
    expect(details(movie("1"), catalog(), { kind: "Unknown" })).not.toMatch(toggle);
    expect(
      details(movie("1", { guid: "com.plexapp.agents.imdb://tt1" }), catalog(), known()),
    ).not.toMatch(toggle);
    expect(details(movie("1", { type: "episode" }), catalog(), known())).not.toMatch(toggle);
  });
});

/** The opening tag of the button whose text ends in `label`. */
const button = (page: string, label: string) =>
  [...page.matchAll(/(<button[^>]*>)(.*?)<\/button>/gs)].find((m) =>
    m[2]?.replace(/<[^>]*>/g, "").endsWith(label),
  )?.[1];

describe("Details: the mobile action row", () => {
  test("Play and Watch Together stay on the row; the rest moves into the overflow menu", () => {
    const page = details(movie("1", { guid: "plex://movie/abc" }), catalog(), known());
    for (const label of ["Play", "Watch Together"])
      expect(button(page, label)).not.toMatch(/[" ]hidden[" ]/);
    for (const label of ["Mark Watched", "Add to Watchlist", "Add to Playlist"])
      expect(button(page, label)).toMatch(/[" ]hidden md:inline-flex|md:inline-flex.*[" ]hidden/);
  });

  test("with nothing to play, Mark Watched keeps its place on the row", () => {
    const page = details(movie("9", { type: "show" }), catalog(), known());
    expect(button(page, "Mark Watched")).not.toMatch(/[" ]hidden[" ]/);
  });
});

describe("Add to playlist", () => {
  test("offers the playlists that accept the item, then a new one", () => {
    const page = form(movie("1"), [
      playlist("801", { title: "Friday Night" }),
      playlist("802", { title: "Smart", smart: true }),
      playlist("803", { title: "Songs", playlistType: "audio" }),
    ]);
    expect(page).toContain('<option value="801" selected="">Friday Night</option>');
    expect(page).not.toContain("Smart");
    expect(page).not.toContain("Songs");
    expect(page).toContain("New playlist");
    expect(page).not.toContain('aria-label="New playlist name"');
    expect(page).toMatch(/type="submit"[^>]*>Add to Playlist</);
  });

  test("with nothing to add to, it names a new playlist and waits for a title", () => {
    const page = form(movie("1"), [playlist("803", { playlistType: "audio" })]);
    expect(page).toContain('<option value="new" selected="">New playlist</option>');
    expect(page).toContain('aria-label="New playlist name"');
    expect(page).toMatch(/type="submit"[^>]*disabled=""[^>]*>Add to Playlist</);
  });
});

describe("Library section extras", () => {
  test("hubs, collections and playlists each become a shelf", () => {
    const page = shelves({
      hubs: [
        { id: "movie.recentlyadded.1", title: "Recently Added in Movies", items: [movie("1")] },
      ],
      collections: [collection],
      playlists: [playlist("801", { title: "Friday Night", leafCount: 3 })],
    });
    expect(page).toContain(">Recently Added in Movies<");
    expect(page).toContain('aria-label="Movie 1, 2005"');
    expect(page).toContain(">Collections<");
    expect(page).toContain('aria-label="Sci-Fi Classics, 2 items"');
    expect(page).toContain(">Playlists<");
    expect(page).toContain('aria-label="Friday Night, 3 items"');
  });

  test("a section with no extras draws nothing above its grid", () => {
    expect(shelves({ hubs: [], collections: [], playlists: [] })).toBe("");
    expect(shelves({ hubs: [], collections: [collection], playlists: [] })).not.toContain(
      "Playlists",
    );
  });

  const friday: OpenList = { kind: "Playlist", playlist: playlist("801", { title: "Friday" }) };

  test("an opened collection is a grid of its items with a way back, and no delete", () => {
    const page = body({ kind: "Collection", collection });
    expect(page).toContain("‹ All items");
    expect(page).toContain(">Sci-Fi Classics</h2>");
    expect(page).toContain(">2 items<");
    expect(page).toContain('aria-label="Sci-Fi Classics items"');
    expect(page).not.toContain("Delete");
  });

  test("an opened playlist renders Delete, its confirming state and a failed delete", () => {
    expect(body(friday)).toContain(">Delete playlist<");
    const confirming = body(friday, { deleting: { kind: "Confirming" } });
    expect(confirming).toContain("Delete &quot;Friday&quot;");
    expect(confirming).toContain(">Keep<");
    const failed = body(friday, { deleting: { kind: "Failed", message: "HTTP 500." } });
    expect(failed).toMatch(/role="alert">HTTP 500\.</);
  });

  test("loading, failed and empty lists say so", () => {
    const loading = body(friday, { items: { kind: "Loading" } });
    expect(loading).toContain('aria-busy="true"');
    expect(loading).toContain("Loading Friday");
    expect(loading).not.toContain("Loading Friday…");
    expect(body(friday, { items: { kind: "Failed", message: "Gone." } })).toMatch(
      /Could not load Friday: Gone\..*Retry/,
    );
    expect(body(friday, { items: { kind: "Loaded", items: [] } })).toContain("Friday is empty.");
  });
});
