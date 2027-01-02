/** Everything the pages of one account on one server have read, for as long as the app is open. */
import { Effect, Result, Schema as S } from "effect";
import { PlayPage, type Playing, TopPlayed, Viewer } from "../client/activity";
import { type BrowsePage, BrowseType, BrowseValue } from "../client/browse";
import type { Appearances } from "../client/cast";
import { KeptProgram, type Program } from "../client/guide";
import { Collection, type ListRow, MediaItem, type SectionHub } from "../client/library";
import { Playlist } from "../client/playlists";
import { ProgressMarks } from "../client/progressMarks";
import { linesUnder } from "./itemWords";
import { keep, makeClock, mapped } from "./kept";
import { reinsert } from "./owner";
import type { PageDisk, ServerDisk } from "./pageDisk";
import { alwaysThere, type Reachability } from "./serverWatch";

/** What one channel airs, by its number. */
export type Airs = { readonly channel: string; readonly programs: readonly Program[] };
const Guides = S.Array(S.Struct({ channel: S.String, programs: S.Array(KeptProgram) }));
/** A server has one guide, whatever hour it is. */
export const theGuide = "now";
/** What there is one of for a whole server. */
export const theServer = "all";

/** The rows of a long list from one place on, a page of them. */
export type ListPage = {
  readonly rows: readonly ListRow[];
  /** How long the server said that the whole list is. */
  readonly claimed: number;
};

/** What is known of a long list, whichever of its pages are here. */
const ListAbout = S.Struct({
  claimed: S.Finite,
  /** How long it is: as long as the server says, unless it was found to end before that. */
  totalSize: S.Finite,
  changedAt: S.Finite,
  /** The most lines that any title has had under its name, for which all rows leave room. */
  lines: S.Finite,
});
export type ListAbout = typeof ListAbout.Type;

/** The other things that are kept over a reload, as they are written. */
const Titles = S.Array(MediaItem);
const KeptPage = S.Struct({
  rows: S.Array(
    S.Union([
      S.Struct({ kind: S.Literal("Title"), item: MediaItem }),
      S.Struct({ kind: S.Literal("Unshown"), title: S.optional(S.String) }),
    ]),
  ),
  claimed: S.Finite,
});
const Hubs = S.Array(
  S.Struct({ id: S.String, title: S.String, key: S.optionalKey(S.String), items: Titles }),
);
const Cast = S.Struct({ movies: Titles, shows: Titles, episodes: Titles });
/** Something that only looks better when it is known, so that it is not there is an answer too. */
const Found = S.Struct({ collection: S.optionalKey(Collection) });
const Face = S.Struct({ picture: S.optionalKey(S.String) });

export const pageSize = 60;
export const listPageKey = (listKey: string, index: number) => `${listKey}#${index}`;

/** Servers that give one list two lengths would otherwise have it read over and over. */
const settleMs = 5_000;

/** A page of a list. A server may send fewer rows at once than it was asked for. */
const wholePage = (
  load: LoadPage,
  start: number,
  size: number,
): Effect.Effect<BrowsePage, { readonly message: string }> =>
  load({ start, size }).pipe(
    Effect.flatMap((page) => {
      const got = page.rows.length;
      // One that knows no pages sends the whole list each time.
      if (got > size)
        return Effect.succeed({ rows: page.rows.slice(start, start + size), totalSize: got });
      if (got === 0 || got === size || start + got >= page.totalSize) return Effect.succeed(page);
      return wholePage(load, start + got, size - got).pipe(
        Effect.map((rest) => ({ ...rest, rows: [...page.rows, ...rest.rows] })),
      );
    }),
  );

/** Playlists belong to the server, not to one of its libraries. */
export const everyPlaylist = "all";

/** Rows of what is being watched, and lists that are filtered or ordered by it, by their names. */
const isByProgress = (name: string) =>
  /continue|inprogress|ondeck|unwatched|viewcount|viewedat|viewoffset/i.test(name);

export type LoadPage = (options: {
  readonly start: number;
  readonly size: number;
}) => Effect.Effect<BrowsePage, { readonly message: string }>;

export const titlesIn = (rows: readonly ListRow[]): readonly MediaItem[] =>
  rows.flatMap((row) => (row.kind === "Title" ? [row.item] : []));

const one = () => 1;
const asIs = <A>(value: A) => value;

export function makePageCache(
  now?: () => number,
  reach: Reachability = alwaysThere,
  disk?: ServerDisk,
) {
  const shelf = <A>(kind: string, shape: S.Codec<A, unknown>) => ({
    disk: disk?.shelf(kind, shape),
  });
  const clock = makeClock();
  const shared = { clock, reach, ...(now === undefined ? {} : { now }) };
  const learnAll = (items: readonly MediaItem[]) => learn(items);

  /** Titles that were opened or played, by their rating key, so that Back reopens them at once. */
  const seen = new Map<string, MediaItem>();
  const cache = {
    /** Titles in full, by their rating key. */
    details: keep<MediaItem>({
      ...shared,
      ...shelf("details", MediaItem),
      limit: 200,
      weigh: one,
      map: (item, change) => change(item),
      onRead: (item) => learnAll([item]),
    }),
    /** What rooms play, by the address they name it with. It can be on another server. */
    roomTitles: keep<MediaItem>({ ...shared, limit: 100, weigh: one, map: asIs }),
    /** What is in a show, a season or an album, and in a collection or a playlist. */
    children: keep<readonly MediaItem[]>({
      ...shared,
      ...shelf("children", Titles),
      limit: 3_000,
      weigh: (items) => items.length,
      map: mapped,
      onRead: learnAll,
    }),
    lists: keep<ListAbout>({
      ...shared,
      ...shelf("lists", ListAbout),
      limit: 100,
      weigh: one,
      map: asIs,
    }),
    /** Each by the name of its list and its number, under `listPageKey`. */
    listPages: keep<ListPage>({
      ...shared,
      ...shelf("listPages", KeptPage),
      limit: 6_000,
      weigh: ({ rows }) => rows.length,
      map: (page, change) => {
        const rows = mapped(page.rows, (row): ListRow => {
          if (row.kind === "Unshown") return row;
          const item = change(row.item);
          return item === row.item ? row : { kind: "Title", item };
        });
        return rows === page.rows ? page : { ...page, rows };
      },
      onRead: ({ rows }) => learnAll(titlesIn(rows)),
    }),
    /** What is in progress in the libraries that are pinned, by their keys, for another Home. */
    begun: keep<readonly MediaItem[]>({
      ...shared,
      limit: 1_000,
      weigh: (items) => items.length,
      map: mapped,
      onRead: learnAll,
    }),
    /** The rows of a library's Recommended tab. */
    hubs: keep<readonly SectionHub[]>({
      ...shared,
      ...shelf("hubs", Hubs),
      limit: 20,
      weigh: one,
      map: (hubs, change) =>
        mapped(hubs, (hub) => {
          const items = mapped(hub.items, change);
          return items === hub.items ? hub : { ...hub, items };
        }),
      onRead: (hubs) => learnAll(hubs.flatMap(({ items }) => items)),
    }),
    /** What a member of a cast is in. */
    people: keep<Appearances>({
      ...shared,
      ...shelf("people", Cast),
      limit: 1_500,
      weigh: ({ movies, shows, episodes }) => movies.length + shows.length + episodes.length,
      map: (found, change) => {
        const movies = mapped(found.movies, change);
        const shows = mapped(found.shows, change);
        const episodes = mapped(found.episodes, change);
        return movies === found.movies && shows === found.shows && episodes === found.episodes
          ? found
          : { movies, shows, episodes };
      },
      onRead: ({ movies, shows, episodes }) => learnAll([...movies, ...shows, ...episodes]),
    }),
    /** What each person looks like, by the same number. */
    faces: keep<typeof Face.Type>({
      ...shared,
      ...shelf("faces", Face),
      limit: 100,
      weigh: one,
      map: asIs,
    }),
    /** What is known of a collection besides its titles, by its rating key. */
    collection: keep<typeof Found.Type>({
      ...shared,
      ...shelf("collection", Found),
      limit: 100,
      weigh: one,
      map: asIs,
    }),
    collections: keep<readonly Collection[]>({
      ...shared,
      ...shelf("collections", S.Array(Collection)),
      limit: 20,
      weigh: one,
      map: asIs,
    }),
    /** All of the server, under `everyPlaylist`. */
    playlists: keep<readonly Playlist[]>({
      ...shared,
      ...shelf("playlists", S.Array(Playlist)),
      limit: 1,
      weigh: one,
      map: asIs,
    }),
    /** Each one that was opened, by its rating key. */
    playlist: keep<Playlist>({
      ...shared,
      ...shelf("playlist", Playlist),
      limit: 50,
      weigh: one,
      map: asIs,
    }),
    /** What every channel airs these hours, under `theGuide`. */
    guide: keep<readonly Airs[]>({
      ...shared,
      ...shelf("guide", Guides),
      limit: 1,
      weigh: one,
      map: asIs,
    }),
    /** Who plays what, under `theServer`. Not on disk: of the last time it would be untrue. */
    playing: keep<readonly Playing[]>({ ...shared, limit: 1, weigh: one, map: asIs }),
    /** Everybody the server knows, under `theServer`. */
    viewers: keep<readonly Viewer[]>({
      ...shared,
      ...shelf("viewers", S.Array(Viewer)),
      limit: 1,
      weigh: one,
      map: asIs,
    }),
    /** The latest plays, by whom and what they are narrowed to. */
    plays: keep<PlayPage>({
      ...shared,
      ...shelf("plays", PlayPage),
      limit: 30,
      weigh: one,
      map: asIs,
    }),
    /** As far down as somebody has scrolled, from the latest on, under the same names. */
    morePlays: keep<PlayPage>({
      ...shared,
      limit: 6_000,
      weigh: ({ plays }) => plays.length,
      map: asIs,
    }),
    /** What was played most, by how many days that is about. */
    topPlayed: keep<TopPlayed>({
      ...shared,
      ...shelf("topPlayed", TopPlayed),
      limit: 3,
      weigh: one,
      map: asIs,
    }),
    categories: keep<readonly BrowseValue[]>({
      ...shared,
      ...shelf("categories", S.Array(BrowseValue)),
      limit: 20,
      weigh: one,
      map: asIs,
    }),
    types: keep<readonly BrowseType[]>({
      ...shared,
      ...shelf("types", S.Array(BrowseType)),
      limit: 20,
      weigh: one,
      map: asIs,
    }),
  };
  const { begun } = cache;
  const withItems = [
    cache.details,
    cache.children,
    cache.listPages,
    cache.hubs,
    cache.people,
    begun,
  ];

  /** Brings every other copy of `items` up to the progress that the server just gave for them. */
  function learn(items: readonly MediaItem[]) {
    const latest = new Map(items.map((item) => [item.ratingKey, item]));
    for (const store of withItems)
      store.changeItems((item) => {
        const newer = latest.get(item.ratingKey);
        return newer === undefined ? item : ProgressMarks.learned(item, newer);
      });
  }

  /** What a page of a list that was just read says of the whole list. */
  function noteList(listKey: string, index: number, { rows, claimed }: ListPage) {
    const { lists, listPages } = cache;
    const before = lists.peek(listKey);
    const isNews = before?.claimed !== claimed;
    const totalSize =
      rows.length < pageSize
        ? Math.min(claimed, index * pageSize + rows.length)
        : isNews
          ? claimed
          : before.totalSize;
    const lines = Math.max(before?.lines ?? 0, ...titlesIn(rows).map(linesUnder));
    if (!isNews && before.totalSize === totalSize && before.lines === lines) return;
    const at = (now ?? Date.now)();
    lists.set(listKey, {
      claimed,
      totalSize,
      lines,
      changedAt: isNews ? at : before.changedAt,
    });
    // Titles were added or removed, so those of other pages may have moved to another place.
    if (isNews && before !== undefined && at - before.changedAt > settleMs)
      listPages.outdate((key, page) => key.startsWith(`${listKey}#`) && page.claimed !== claimed);
  }

  /** Something has changed on the server: what is kept still shows, but is read again. */
  const expire = clock.tick;

  /** What is left of the last time with `item` in it does not show it as it was then. */
  const forgetOld = ({ ratingKey, parentRatingKey, grandparentRatingKey }: MediaItem) =>
    disk?.forgetTitles(
      [ratingKey, parentRatingKey, grandparentRatingKey].filter((key) => key !== undefined),
    );

  /** Takes what is within `item` out of the rows of what is being watched. */
  function noLongerInProgress(item: MediaItem) {
    forgetOld(item);
    cache.hubs.changeAll((hubs) =>
      mapped(hubs, (hub) => {
        if (!isByProgress(hub.id)) return hub;
        const items = hub.items.filter((other) => !ProgressMarks.isWithin(other, item));
        return items.length === hub.items.length ? hub : { ...hub, items };
      }),
    );
    cache.lists.forget(isByProgress);
    cache.listPages.forget(isByProgress);
    begun.changeAll((items) => {
      const others = items.filter((other) => !ProgressMarks.isWithin(other, item));
      return others.length === items.length ? items : others;
    });
  }

  /** Something was watched: lists that depend on that are not shown as they were. */
  function progressChanged() {
    cache.lists.forget(isByProgress);
    cache.listPages.forget(isByProgress);
    // One that fills itself may ask for what is unwatched.
    cache.children.forget((key) => cache.playlist.peek(key)?.smart === true);
    expire();
  }

  /** The playlists with edits that the server has not answered yet, and what it has of them. */
  const editing = new Map<string, { saved: readonly MediaItem[]; sent: Promise<boolean> }>();

  function changePlaylist(ratingKey: string, change: (playlist: Playlist) => Playlist) {
    cache.playlist.change(ratingKey, change);
    cache.playlists.change(everyPlaylist, (all) =>
      mapped(all, (playlist) => (playlist.ratingKey === ratingKey ? change(playlist) : playlist)),
    );
  }
  const recount = (ratingKey: string, leafCount: number) =>
    changePlaylist(ratingKey, (playlist) => ({ ...playlist, leafCount }));

  return {
    ...cache,
    reach,
    /** Settled once what was here last time can be asked for, or takes too long. */
    loaded: () => disk?.loaded() ?? Promise.resolve(),
    seen,
    learn,
    expire,
    /** Reads one page of a list, unless that was done within `maxAgeMs` or is under way. */
    readList: async (listKey: string, index: number, load: LoadPage, maxAgeMs?: number) => {
      const page = await cache.listPages.read(
        listPageKey(listKey, index),
        () =>
          wholePage(load, index * pageSize, pageSize).pipe(
            Effect.map(({ rows, totalSize }) => ({ rows, claimed: totalSize })),
          ),
        maxAgeMs,
      );
      if (Result.isSuccess(page)) noteList(listKey, index, page.success);
      return page;
    },
    /** Puts every title in every copy through `change`. */
    changeItems: (change: (item: MediaItem) => MediaItem) => {
      for (const store of withItems) store.changeItems(change);
    },
    /** A title was marked: every copy of it, of what it holds and of what holds it says so. */
    mark: (marked: MediaItem, watched: boolean) => {
      forgetOld(marked);
      for (const store of withItems)
        store.changeItems((item) => ProgressMarks.marked(item, marked, watched));
      for (const [key, item] of seen) seen.set(key, ProgressMarks.marked(item, marked, watched));
      if (watched) noLongerInProgress(marked);
      progressChanged();
    },
    noLongerInProgress,
    progressChanged,
    /**
     * Takes a title out of Continue Watching, which the server has heard once it is `saved`. The
     * answer puts it back where it was.
     */
    takeOut: (item: MediaItem, saved: Promise<unknown>) => {
      const places = [...begun.keys()].map((key) => ({
        key,
        index: (begun.peek(key) ?? []).findIndex((other) => other.ratingKey === item.ratingKey),
      }));
      for (const { key } of places) begun.change(key, (items) => items, saved);
      noLongerInProgress(item);
      return () => {
        for (const { key, index } of places)
          if (index !== -1) begun.change(key, (items) => reinsert(items, item, index));
      };
    },

    playlistRenamed: (ratingKey: string, title: string) => {
      changePlaylist(ratingKey, (playlist) => ({ ...playlist, title }));
      expire();
    },
    /**
     * What the viewer made of a playlist shows at once, also to whoever leaves and comes back before
     * the server has it. Edits are sent one after the other, since a move names the item it goes
     * behind. After a refused one the rest is not sent, and the playlist is again as the server has
     * it. Resolves to what the server said, or to nothing for an edit that was not sent.
     */
    editPlaylist: <E>(
      ratingKey: string,
      items: readonly MediaItem[],
      send: () => Promise<Result.Result<void, E>>,
    ): Promise<Result.Result<void, E> | undefined> => {
      const line = editing.get(ratingKey) ?? {
        saved: cache.children.peek(ratingKey) ?? items,
        sent: Promise.resolve(true),
      };
      const answer = line.sent.then((goesOn) => (goesOn ? send() : undefined));
      const sent: Promise<boolean> = answer.then((result) => {
        const isSaved = result !== undefined && Result.isSuccess(result);
        const isLast = line.sent === sent;
        if (editing.get(ratingKey) === line && (isLast || !isSaved)) editing.delete(ratingKey);
        if (isSaved) {
          if (items.length !== line.saved.length) recount(ratingKey, items.length);
          line.saved = items;
        } else if (result !== undefined) {
          cache.children.change(ratingKey, (shown) => {
            // They may have been watched meanwhile.
            const latest = new Map(shown.map((item) => [item.playlistItemID, item]));
            return line.saved.map((item) => latest.get(item.playlistItemID) ?? item);
          });
        }
        expire();
        return isSaved;
      });
      line.sent = sent;
      editing.set(ratingKey, line);
      cache.children.change(ratingKey, () => items, sent);
      return answer;
    },
    /**
     * Something was added to a playlist, which may be new. How much that was only the server knows,
     * so neither its titles nor the list of playlists is shown as it was.
     */
    playlistFilled: (ratingKey: string) => {
      cache.playlists.forget(() => true);
      cache.playlist.forget((key) => key === ratingKey);
      cache.children.forget((key) => key === ratingKey);
      expire();
    },
    playlistDeleted: (ratingKey: string) => {
      cache.playlists.change(everyPlaylist, (all) => all.filter((p) => p.ratingKey !== ratingKey));
      cache.playlist.remove(ratingKey);
      cache.children.remove(ratingKey);
    },
  };
}

export type PageCache = ReturnType<typeof makePageCache>;

/** What the pages of one account have read, apart for each server: all of them number from 1. */
export function makePageCaches(
  reachOf: (machineIdentifier: string) => Reachability = () => alwaysThere,
  disk?: PageDisk,
) {
  const caches = new Map<string, PageCache>();
  return {
    of: (machineIdentifier: string): PageCache => {
      const known = caches.get(machineIdentifier);
      if (known !== undefined) return known;
      const cache = makePageCache(
        undefined,
        reachOf(machineIdentifier),
        disk?.of(machineIdentifier),
      );
      caches.set(machineIdentifier, cache);
      return cache;
    },
  };
}

export type PageCaches = ReturnType<typeof makePageCaches>;
