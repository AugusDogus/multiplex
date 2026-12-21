import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import { requestJson, requestVoid } from "./http";
import { decodeEach, Listing, type MediaItem } from "./library";
import { query } from "./pms";

/** A title on the account's Plex Discover watchlist; it need not be on any server. */
const WatchlistEntry = S.Struct({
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

  /** The library item that is this watchlist title, among `items`, if the server has it. */
  match: (entry: WatchlistEntry, items: readonly MediaItem[]): MediaItem | undefined => {
    const key = Watchlist.entryKey(entry);
    return key === undefined ? undefined : items.find((item) => Watchlist.keyOf(item) === key);
  },

  /** The first 50 titles; entries that do not decode are skipped. */
  list: (ctx: PlexContext, token: string) =>
    requestJson(
      "Load your Plex watchlist",
      url(
        ctx,
        `/library/sections/watchlist/all?${query({
          "X-Plex-Container-Start": 0,
          "X-Plex-Container-Size": 50,
        })}`,
      ),
      Listing,
      { identity: ctx.identity, token },
    ).pipe(Effect.map((r) => decodeEach(decodeEntry, r))),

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
