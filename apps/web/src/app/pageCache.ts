/** Everything the pages of one account on one server have read, for as long as the app is open. */
import type { BrowseType, BrowseValue } from "../client/browse";
import type { Appearances } from "../client/cast";
import type { Collection, MediaItem, SectionHub } from "../client/library";
import type { Playlist } from "../client/playlists";
import { ProgressMarks } from "../client/progressMarks";
import { keep, makeClock, mapped } from "./kept";
import { reinsert } from "./owner";

/** The part of a long list that has been read, from its start. */
export type ListPages = {
  readonly items: readonly MediaItem[];
  /** Where the next page starts; rows Multiplex cannot show still count. */
  readonly next: number;
  readonly totalSize: number;
};

/** Playlists belong to the server, not to one of its libraries. */
export const everyPlaylist = "all";

/** Rows of what is being watched, and lists that are filtered or ordered by it, by their names. */
const isByProgress = (name: string) =>
  /continue|inprogress|ondeck|unwatched|viewcount|viewedat|viewoffset/i.test(name);

const one = () => 1;
const asIs = <A>(value: A) => value;

export function makePageCache(now?: () => number) {
  const clock = makeClock();
  const shared = { clock, ...(now === undefined ? {} : { now }) };
  const learnAll = (items: readonly MediaItem[]) => learn(items);

  /** Titles that were opened or played, by their rating key, so that Back reopens them at once. */
  const seen = new Map<string, MediaItem>();
  const cache = {
    /** Titles in full, by their rating key. */
    details: keep<MediaItem>({
      ...shared,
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
      limit: 3_000,
      weigh: (items) => items.length,
      map: mapped,
      onRead: learnAll,
    }),
    lists: keep<ListPages>({
      ...shared,
      limit: 6_000,
      weigh: ({ items }) => items.length,
      map: (pages, change) => {
        const items = mapped(pages.items, change);
        return items === pages.items ? pages : { ...pages, items };
      },
      onRead: ({ items }) => learnAll(items),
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
    collections: keep<readonly Collection[]>({ ...shared, limit: 20, weigh: one, map: asIs }),
    /** All of the server, under `everyPlaylist`. */
    playlists: keep<readonly Playlist[]>({ ...shared, limit: 1, weigh: one, map: asIs }),
    /** Each one that was opened, by its rating key. */
    playlist: keep<Playlist>({ ...shared, limit: 50, weigh: one, map: asIs }),
    categories: keep<readonly BrowseValue[]>({ ...shared, limit: 20, weigh: one, map: asIs }),
    types: keep<readonly BrowseType[]>({ ...shared, limit: 20, weigh: one, map: asIs }),
  };
  const { begun } = cache;
  const withItems = [cache.details, cache.children, cache.lists, cache.hubs, cache.people, begun];

  /** Brings every other copy of `items` up to the progress that the server just gave for them. */
  function learn(items: readonly MediaItem[]) {
    const latest = new Map(items.map((item) => [item.ratingKey, item]));
    for (const store of withItems)
      store.changeItems((item) => {
        const newer = latest.get(item.ratingKey);
        return newer === undefined ? item : ProgressMarks.learned(item, newer);
      });
  }

  /** Something has changed on the server: what is kept still shows, but is read again. */
  const expire = clock.tick;

  /** Takes what is within `item` out of the rows of what is being watched. */
  function noLongerInProgress(item: MediaItem) {
    cache.hubs.changeAll((hubs) =>
      mapped(hubs, (hub) => {
        if (!isByProgress(hub.id)) return hub;
        const items = hub.items.filter((other) => !ProgressMarks.isWithin(other, item));
        return items.length === hub.items.length ? hub : { ...hub, items };
      }),
    );
    cache.lists.forget(isByProgress);
    begun.changeAll((items) => {
      const others = items.filter((other) => !ProgressMarks.isWithin(other, item));
      return others.length === items.length ? items : others;
    });
  }

  /** Something was watched: lists that depend on that are not shown as they were. */
  function progressChanged() {
    cache.lists.forget(isByProgress);
    // One that fills itself may ask for what is unwatched.
    cache.children.forget((key) => cache.playlist.peek(key)?.smart === true);
    expire();
  }

  return {
    ...cache,
    seen,
    learn,
    expire,
    /** A title was marked: every copy of it, of what it holds and of what holds it says so. */
    mark: (marked: MediaItem, watched: boolean) => {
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
      const rename = (playlist: Playlist) =>
        playlist.ratingKey === ratingKey ? { ...playlist, title } : playlist;
      cache.playlist.change(ratingKey, rename);
      cache.playlists.change(everyPlaylist, (all) => mapped(all, rename));
      expire();
    },
    /** The new order shows at once, also to whoever leaves and comes back before it is `saved`. */
    playlistMoved: (ratingKey: string, items: readonly MediaItem[], saved: Promise<void>) => {
      cache.children.change(ratingKey, () => items, saved);
      void saved.then(expire);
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
export function makePageCaches() {
  const caches = new Map<string, PageCache>();
  return {
    of: (machineIdentifier: string): PageCache => {
      const known = caches.get(machineIdentifier);
      if (known !== undefined) return known;
      const cache = makePageCache();
      caches.set(machineIdentifier, cache);
      return cache;
    },
  };
}

export type PageCaches = ReturnType<typeof makePageCaches>;
