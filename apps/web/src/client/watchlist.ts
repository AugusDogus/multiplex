import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import { requestJson, requestVoid } from "./http";
import { decodeEach, type MediaItem, PlexCount } from "./library";
import { query } from "./pms";

/** A title on the account's Plex Discover watchlist; it need not be on any server. */
export const WatchlistEntry = S.Struct({
  /** The Discover rating key (not a library one). */
  ratingKey: S.String,
  guid: S.optionalKey(S.String),
  type: S.String,
  title: S.String,
  year: S.optionalKey(S.Int),
  thumb: S.optionalKey(S.String),
  art: S.optionalKey(S.String),
});
export type WatchlistEntry = typeof WatchlistEntry.Type;
const decodeEntry = S.decodeUnknownResult(WatchlistEntry);

/** Discover ids are opaque alphanumerics (`5d7768ba96b655001fdc0408`); nothing else is sent. */
const discoverId = /^[A-Za-z0-9]+$/;
const plexGuid = /^plex:\/\/[a-z]+\/([A-Za-z0-9]+)$/;

/** One page of `/library/sections/watchlist/all`; `totalSize` says how many pages follow. */
const WatchlistPage = S.Struct({
  MediaContainer: S.Struct({
    totalSize: S.optionalKey(PlexCount),
    Metadata: S.optionalKey(S.Array(S.Unknown)),
  }),
});

/** Discover pages hold 50 titles; 10 pages (500 titles) bound one read. */
const pageSize = 50;
const maxPages = 10;

const url = (ctx: PlexContext, path: string) => new URL(path, ctx.endpoints.discover);

/**
 * The account's Plex Discover watchlist (`discover.provider.plex.tv`, or the emulator origin),
 * called with the account token. Titles are named by their Discover rating key, which a library
 * item carries in its `plex://<type>/<id>` GUID.
 */
export const Watchlist = {
  /** The Discover rating key of a library item, from its `plex://` GUID; legacy agents have none. */
  keyOf: (item: Pick<MediaItem, "guid">): string | undefined =>
    item.guid === undefined ? undefined : plexGuid.exec(item.guid)?.[1],

  /** A watchlist entry's Discover rating key: from its GUID, else its own rating key if safe. */
  entryKey: (entry: WatchlistEntry): string | undefined =>
    Watchlist.keyOf(entry) ?? (discoverId.test(entry.ratingKey) ? entry.ratingKey : undefined),

  has: (entries: readonly WatchlistEntry[], key: string) =>
    entries.some((entry) => Watchlist.entryKey(entry) === key),

  /** The entry a library item becomes when it is added here, so the shelf can show it at once. */
  entryOf: (item: MediaItem, key: string): WatchlistEntry => ({
    ratingKey: key,
    ...(item.guid === undefined ? {} : { guid: item.guid }),
    type: item.type,
    title: item.title,
    ...(item.year === undefined ? {} : { year: item.year }),
    ...(item.thumb === undefined ? {} : { thumb: item.thumb }),
    ...(item.art === undefined ? {} : { art: item.art }),
  }),

  /** The watchlist after adding (first) or removing a library item, before Plex confirms it. */
  toggled: (
    entries: readonly WatchlistEntry[],
    item: MediaItem,
    key: string,
    on: boolean,
  ): readonly WatchlistEntry[] => {
    const others = entries.filter((entry) => Watchlist.entryKey(entry) !== key);
    return on ? [Watchlist.entryOf(item, key), ...others] : others;
  },

  /**
   * `entries` with only `key`'s titles put back as `before` had them, at their old place; every
   * other title stays as it is now, so one failed change never undoes another that succeeded.
   */
  reverted: (
    entries: readonly WatchlistEntry[],
    before: readonly WatchlistEntry[],
    key: string,
  ): readonly WatchlistEntry[] => {
    const others = entries.filter((entry) => Watchlist.entryKey(entry) !== key);
    const index = before.findIndex((entry) => Watchlist.entryKey(entry) === key);
    if (index === -1) return others;
    const mine = before.filter((entry) => Watchlist.entryKey(entry) === key);
    return [...others.slice(0, index), ...mine, ...others.slice(index)];
  },

  /** The library item that is this watchlist title, among `items`, if the server has it. */
  match: (entry: WatchlistEntry, items: readonly MediaItem[]): MediaItem | undefined => {
    const key = Watchlist.entryKey(entry);
    return key === undefined ? undefined : items.find((item) => Watchlist.keyOf(item) === key);
  },

  /**
   * The whole watchlist, up to 500 titles; entries that do not decode are skipped. The first page
   * says how many follow, and those are read together. Any page that fails fails the read, so
   * membership is never judged from a part.
   */
  list: (ctx: PlexContext, token: string) =>
    Effect.gen(function* () {
      const read = (start: number) =>
        requestJson(
          "Load your Plex watchlist",
          url(
            ctx,
            `/library/sections/watchlist/all?${query({
              "X-Plex-Container-Start": start,
              "X-Plex-Container-Size": pageSize,
            })}`,
          ),
          WatchlistPage,
          { identity: ctx.identity, token },
        );
      const first = yield* read(0);
      // Plex may send smaller pages than asked for, so the first one sets the pace.
      const received = first.MediaContainer.Metadata?.length ?? 0;
      const total = first.MediaContainer.totalSize ?? (received < pageSize ? received : Infinity);
      const pages = received === 0 ? 0 : Math.min(maxPages, Math.ceil(total / received));
      const rest = yield* Effect.forEach(
        Array.from({ length: Math.max(0, pages - 1) }, (_, i) => (i + 1) * received),
        read,
        { concurrency: 5 },
      );
      return [first, ...rest].flatMap((page) => decodeEach(decodeEntry, page));
    }),

  set: (ctx: PlexContext, token: string, key: string, on: boolean) =>
    requestVoid(
      on ? "Add to your Plex watchlist" : "Remove from your Plex watchlist",
      url(
        ctx,
        `/actions/${on ? "addToWatchlist" : "removeFromWatchlist"}?${query({ ratingKey: key })}`,
      ),
      { identity: ctx.identity, token, method: "PUT" },
    ),
} as const;
