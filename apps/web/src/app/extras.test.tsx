import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { ReactElement } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Collection, MediaItem } from "../client/library";
import type { Playlist } from "../client/playlists";
import type { WatchlistEntry } from "../client/watchlist";
import { canRemoveFromContinueWatching, Details, isListed } from "./Details";
import { type Catalog, Home, ItemTile, type WatchlistState } from "./Home";
import { WatchlistGrid } from "./WatchlistGrid";
import { HubRows, ListBody, type OpenList } from "./LibraryView";
import { photosAround } from "./PhotoViewer";
import { PlayingSongProvider } from "./posterActions";
import { TrackList } from "./TrackList";
import { begunOf } from "./testHome";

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
  hubs: [],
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

const home = () =>
  html(
    <Home
      catalog={catalog()}
      onSelect={noop}
      onPlay={noop}
      begun={begunOf(catalog())}
      onWatchTogether={noop}
      onOpenHub={noop}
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
      onOpenKey={noop}
      onPlay={noop}
      onWatchTogether={noop}
      onOpenPerson={noop}
      onMarked={noop}
      onSetWatchlist={accepted}
      onRemoveFromContinueWatching={accepted}
    />,
  );

const body = (list: OpenList, overrides: Partial<Parameters<typeof ListBody>[0]> = {}) =>
  html(
    <ListBody
      list={list}
      shape="poster"
      items={{ kind: "Loaded", items: [movie("101"), movie("102")] }}
      deleting={{ kind: "Idle" }}
      server={server}
      onPlay={noop}
      onBack={noop}
      onRetry={noop}
      onDelete={noop}
      onCancelDelete={noop}
      onSelect={noop}
      {...overrides}
    />,
  );
const watchlistPage = (watchlist: WatchlistState) =>
  html(<WatchlistGrid watchlist={watchlist} onSelect={noop} />);

describe("the watchlist's own page", () => {
  test("lists posters with years", () => {
    const shown = watchlistPage(
      known(entry("w1", { title: "Arrival", year: 2016 }), entry("w2", { title: "Silo" })),
    );
    expect(shown).toContain("Arrival");
    expect(shown).toContain("2016");
    expect(shown).toContain("Silo");
  });

  test("says that it is empty, and nothing of the kind while nobody knows", () => {
    expect(watchlistPage(known())).toContain("Your Plex watchlist is empty");
    expect(watchlistPage({ kind: "Unknown" })).not.toContain("empty");
  });

  test("Home has no row of it", () => {
    expect(home()).not.toContain("Watchlist");
  });
});

describe("Details: Continue Watching and watchlist", () => {
  test("Remove from Continue Watching is offered for listed or partly watched items only", () => {
    expect(canRemoveFromContinueWatching(movie("1"), [movie("1")])).toBe(true);
    expect(
      canRemoveFromContinueWatching(movie("1", { viewOffset: 60_000, duration: 120_000 }), []),
    ).toBe(true);
    expect(canRemoveFromContinueWatching(movie("1"), [movie("2")])).toBe(false);
    // A song keeps no place, so it is there only if the server lists it.
    const left = song("1", { viewOffset: 60_000 });
    expect(canRemoveFromContinueWatching(left, [])).toBe(false);
    expect(canRemoveFromContinueWatching(left, [left])).toBe(true);
    expect(details(movie("1"), catalog({ continueWatching: [movie("1")] }), known())).toContain(
      "More options for",
    );
  });

  test("the watchlist action knows where the title is", () => {
    expect(isListed(known(entry("d1")), movie("1"))).toBe(true);
    expect(isListed(known(entry("other")), movie("1"))).toBe(false);
  });

  test("no action before the watchlist loads, without a plex:// GUID, or for episodes", () => {
    expect(isListed({ kind: "Unknown" }, movie("1"))).toBeUndefined();
    expect(
      isListed(known(), movie("1", { guid: "com.plexapp.agents.imdb://tt1" })),
    ).toBeUndefined();
    expect(isListed(known(), movie("1", { type: "episode" }))).toBeUndefined();
  });
});

describe("Details: the action row", () => {
  test("Play, Watch Together, watched, Share and More, with everything else in the menu", () => {
    const page = details(movie("1"), catalog(), known());
    // The order is the one of `itemActions` in the parity contract.
    expect(page).toMatch(/>Play<.*>Watch Together<.*"Mark Watched"/);
    expect(page).toContain('aria-label="Mark Watched"');
    expect(page).toContain(">Share<");
    expect(page).toContain('aria-label="More options for Movie 1"');
    // The menu's items are not on the row itself.
    expect(page).not.toMatch(/>(Add to Watchlist|Add to Playlist)</);
  });

  test("only what one can watch together says so", () => {
    for (const type of ["episode", "show", "season"])
      expect(details(movie("1", { type }), catalog(), known())).toContain(">Watch Together<");
    for (const type of ["album", "photo"])
      expect(details(movie("1", { type }), catalog(), known())).not.toContain("Watch Together");
  });
});

const song = (ratingKey: string, extra: Partial<MediaItem> = {}) =>
  movie(ratingKey, { type: "track", title: `Song ${ratingKey}`, duration: 194_000, ...extra });
const trackList = (props: Partial<Parameters<typeof TrackList>[0]>) =>
  html(<TrackList of="Album" label="Songs" songs={[]} onPlay={noop} onSelect={noop} {...props} />);

describe("Music", () => {
  test("songs are a list with their number and length", () => {
    const page = trackList({ songs: [song("1", { index: 1 }), song("2", { index: 2 })] });
    expect(page).toMatch(/>1<.*>Song 1<.*>3:14<.*>2<.*>Song 2</);
    expect(page).toContain('aria-label="Play Song 1"');
  });

  test("a spoken book says how much of a chapter is left, and a song never does", () => {
    const begun = { viewOffset: 60_000 };
    expect(trackList({ songs: [song("1", { ...begun, duration: 5_400_000 })] })).toContain(
      "1h 29m left",
    );
    expect(trackList({ songs: [song("1", begun)] })).not.toMatch(/\dm left/);
  });

  test("an album on two discs says which is which", () => {
    const songs = [
      song("1", { parentIndex: 1, index: 1 }),
      song("2", { parentIndex: 2, index: 1 }),
    ];
    expect(trackList({ songs })).toMatch(/Disc 1<.*Song 1<.*Disc 2<.*Song 2</);
    // A playlist goes by its own order.
    expect(trackList({ of: "Playlist", songs })).not.toContain("Disc");
  });

  test("the song that plays is marked", () => {
    const page = html(
      <PlayingSongProvider value={(item) => item.ratingKey === "2"}>
        <TrackList
          of="Album"
          label="Songs"
          songs={[song("1"), song("2")]}
          onPlay={noop}
          onSelect={noop}
        />
      </PlayingSongProvider>,
    );
    expect(page.match(/aria-current="true"/g)).toHaveLength(1);
    expect(page).toMatch(/aria-label="Play Song 2" aria-current="true"/);
  });

  test("a music playlist can be played, and lists its songs by their place in it", () => {
    const late: OpenList = {
      kind: "Playlist",
      playlist: playlist("803", { title: "Late", playlistType: "audio" }),
    };
    const songs = [song("7", { index: 9, grandparentTitle: "Aldous" }), song("8", { index: 4 })];
    const page = body(late, { items: { kind: "Loaded", items: songs }, onPlay: noop });
    expect(page).toMatch(/>Play<\/button>.*>1<.*>Song 7<.*>Aldous<.*>2<.*>Song 8</);
    expect(body(late, { items: { kind: "Loaded", items: [] }, onPlay: noop })).not.toContain(
      ">Play</button>",
    );
  });

  test("an album has Play and no tick beside it", () => {
    const page = details(movie("1", { type: "album", parentTitle: "Aldous" }), catalog(), known());
    expect(page).toContain(">Aldous<");
    expect(page).not.toContain('aria-label="Mark Watched"');
  });
});

const photo = (ratingKey: string) => movie(ratingKey, { type: "photo" });

describe("Photos", () => {
  const [a, b, c] = [photo("a"), photo("b"), photo("c")];

  test("a photo turns to the photos around it, passing over a home video", () => {
    const list = [a, movie("walk", { type: "clip" }), b, c];
    expect(photosAround(b, list)).toEqual({
      previous: a,
      next: c,
      place: { number: 2, count: 3 },
    });
    expect(photosAround(a, list).previous).toBeUndefined();
    expect(photosAround(c, list).next).toBeUndefined();
  });

  test("before its album is known there is nothing to turn to", () => {
    expect(photosAround(a, [])).toEqual({ previous: undefined, next: undefined, place: undefined });
  });

  test("the card of a photo has no Play", () => {
    expect(html(<ItemTile item={a} onSelect={noop} onPlay={noop} />)).not.toContain("Play Movie a");
  });
});

describe("Library tabs", () => {
  test("each of the server's rows is a carousel of its items", () => {
    const page = html(
      <HubRows
        title="Movies"
        hubs={[
          { id: "movie.recentlyadded.1", title: "Recently Added in Movies", items: [movie("1")] },
          {
            id: "movie.top.1",
            title: "Top Rated",
            key: "/library/sections/1/all?sort=rating:desc",
            items: [movie("2")],
          },
          { id: "movie.empty.1", title: "Nothing Here", items: [] },
        ]}
        onOpenHub={noop}
        onSelect={noop}
      />,
    );
    expect(page).toContain(">Recently Added in Movies<");
    expect(page).toContain('aria-label="Movie 1, 2005"');
    expect(page).not.toContain("Nothing Here");
    // Only a row with more in it than it shows leads anywhere.
    expect(Array.from(page.matchAll(/href="(\/hub[^"]*)"/g), (m) => m[1])).toEqual([
      "/hub?key=%2Flibrary%2Fsections%2F1%2Fall%3Fsort%3Drating%3Adesc&amp;title=Top+Rated",
    ]);
  });

  test("a library Plex has no rows for says so", () => {
    expect(html(<HubRows title="Movies" hubs={[]} onOpenHub={noop} onSelect={noop} />)).toContain(
      "Plex has no recommendations for Movies yet.",
    );
  });

  const friday: OpenList = { kind: "Playlist", playlist: playlist("801", { title: "Friday" }) };

  test("an opened collection is a grid of its items with a way back, and no delete", () => {
    const page = body({ kind: "Collection", collection });
    expect(page).toContain("Back</button>");
    expect(page).toContain(">Sci-Fi Classics</h2>");
    expect(page).toContain(">2 items<");
    expect(page).toContain('aria-label="Sci-Fi Classics items"');
    expect(page).not.toContain("Delete");
  });

  test("a collection is headed by what it is, Play and Share, and a playlist by Play alone", () => {
    const page = body({ kind: "Collection", collection });
    expect(page).toMatch(/>Collection<.*>Augie(&#x27;|')s Haus</);
    expect(page).toMatch(/>Play<.*>Share</);
    // A playlist belongs to one account, so nobody else could open its link.
    const list = body(friday);
    expect(list).toContain(">Playlist<");
    expect(list).toContain(">Play<");
    expect(list).not.toContain("Share");
    expect(page + list).not.toContain("Shuffle");
  });

  test("songs can be shuffled, and a list where nothing plays has no Play", () => {
    const songs = { kind: "Loaded", items: [song("1"), song("2")] } as const;
    expect(body({ kind: "Collection", collection }, { items: songs })).toContain(">Shuffle<");
    const photos = [movie("1", { type: "photo" })];
    const page = body(friday, { items: { kind: "Loaded", items: photos } });
    expect(page).not.toMatch(/>(Play|Shuffle)</);
  });

  test("an opened playlist renders Delete, its confirming state and a failed delete", () => {
    expect(body(friday)).toContain(">Delete playlist<");
    const confirming = body(friday, { deleting: { kind: "Confirming" } });
    expect(confirming).toContain("Delete &quot;Friday&quot;");
    expect(confirming).toContain(">Keep<");
    const failed = body(friday, {
      deleting: { kind: "Failed", problem: { text: "It did not work.", details: "HTTP 500" } },
    });
    expect(failed).toContain("<p>It did not work.</p>");
    expect(failed).toMatch(/<details[^>]*><summary.*Technical details.*HTTP 500/);
  });

  test("a playlist of films is a list, which can be changed only when it is the viewer's to change", () => {
    const films = [
      movie("101", { playlistItemID: 1, year: 2010, duration: 888_000, viewOffset: 60_000 }),
      movie("102", {
        playlistItemID: 2,
        type: "episode",
        title: "Pilot",
        grandparentTitle: "Harbor",
        parentIndex: 1,
        index: 2,
        viewCount: 1,
      }),
    ];
    const items = { kind: "Loaded", items: films } as const;
    const smart = body(friday, { items });
    expect(smart).toMatch(/<ol[^>]*aria-label="Friday items"/);
    expect(smart).toMatch(/>1<.*>Movie 101<.*>2010<.*>15m<.*>14m left<.*>2<.*>Pilot</);
    expect(smart).toMatch(/>Harbor · S1 · E2<.*Watched/);
    expect(smart).not.toMatch(/aria-label="Move |>Rename</);

    const editor = { isOpen: false, onToggle: noop, name: <p>The name</p> };
    const edits = { onMove: () => true, onRemove: noop };
    const own = body(friday, { items, editor, edits });
    expect(own).toContain(">Rename<");
    expect(own).toContain('aria-label="Move Pilot"');
    expect(body(friday, { items, editor: { ...editor, isOpen: true }, edits })).toMatch(
      />Cancel<.*The name.*aria-label="Move Pilot"/,
    );
  });

  test("a playlist of songs stays a list of songs until Edit is pressed", () => {
    const late: OpenList = {
      kind: "Playlist",
      playlist: playlist("803", { title: "Late", playlistType: "audio" }),
    };
    const items = {
      kind: "Loaded",
      items: [song("1", { playlistItemID: 1 }), song("2", { playlistItemID: 2 })],
    } as const;
    const editor = { isOpen: false, onToggle: noop, name: <p>The name</p> };
    const edits = { onMove: () => true, onRemove: noop };
    const closed = body(late, { items, editor, edits });
    expect(closed).toContain(">Edit<");
    expect(closed).toContain('aria-label="Songs in Late"');
    const open = body(late, { items, editor: { ...editor, isOpen: true }, edits });
    expect(open).toMatch(/>Done<.*The name.*aria-label="Late items".*aria-label="Move /);
    expect(open).not.toContain("Songs in Late");
  });

  test("loading, failed and empty lists say so", () => {
    const loading = body(friday, { items: { kind: "Loading" } });
    expect(loading).toContain('aria-busy="true"');
    expect(loading).toContain("Loading Friday");
    expect(loading).not.toContain("Loading Friday…");
    expect(body(friday, { items: { kind: "Failed", problem: { text: "Gone." } } })).toMatch(
      /Could not load Friday\. Gone\..*Try Again/,
    );
    expect(body(friday, { items: { kind: "Loaded", items: [] } })).toContain("Friday is empty.");
  });
});

test("a film's short copy keeps the line of its director free, so that Play stays where it is", () => {
  const short = details(movie("101"), catalog(), known());
  expect(short).toContain('data-slot="skeleton"');
  const named = details(movie("101", { Director: [{ tag: "Ada Reel" }] }), catalog(), known());
  expect(named).toContain("Directed by Ada Reel");
  expect(named).not.toContain('data-slot="skeleton"');
});
