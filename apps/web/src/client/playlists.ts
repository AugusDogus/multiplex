import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import {
  ItemNotFound,
  PlaylistUnsupported,
  type RequestError,
  type UnsafeServerPath,
} from "./errors";
import {
  decodeEach,
  Listing,
  listingItems,
  type MediaItem,
  type MediaKind,
  PlexCount,
  PlexFlag,
} from "./library";
import { pms, pmsVoid, query } from "./pms";

const PlaylistType = S.Literals(["video", "audio", "photo"]);
/** What a playlist holds; Plex keeps films and episodes, music and photos in separate lists. */
export type PlaylistType = typeof PlaylistType.Type;

/** A playlist on the server (`GET /playlists`). Smart playlists fill themselves from a filter. */
const Playlist = S.Struct({
  ratingKey: S.String,
  key: S.String,
  title: S.String,
  playlistType: PlaylistType,
  smart: S.optionalKey(PlexFlag),
  leafCount: S.optionalKey(PlexCount),
  duration: S.optionalKey(PlexCount),
  composite: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});
export type Playlist = typeof Playlist.Type;
const decodePlaylist = S.decodeUnknownResult(Playlist);
/** `POST /playlists` answers with the playlist it made. */
const Created = S.Struct({ MediaContainer: S.Struct({ Metadata: S.NonEmptyArray(Playlist) }) });

const videoTypes = new Set(["movie", "show", "season", "episode", "clip"]);
const audioTypes = new Set(["artist", "album", "track"]);
const photoTypes = new Set(["photoalbum", "photo"]);

const libraryIdentifier = "com.plexapp.plugins.library";

export const Playlists = {
  /** The playlist type an item can join, or `undefined` for things no playlist holds (channels). */
  typeOf: (item: MediaItem): PlaylistType | undefined =>
    videoTypes.has(item.type)
      ? "video"
      : audioTypes.has(item.type)
        ? "audio"
        : photoTypes.has(item.type)
          ? "photo"
          : undefined,

  /** The playlist type a library section's items join, or `undefined` for Live TV. */
  forKind: (kind: MediaKind): PlaylistType | undefined => {
    switch (kind) {
      case "movies":
      case "tv":
        return "video";
      case "music":
        return "audio";
      case "photos":
        return "photo";
      case "liveTv":
        return undefined;
    }
  },

  /**
   * Playlists that belong in a section of `kind`. PMS does not reliably filter `?sectionID=`,
   * so a section never shows another media type's playlists.
   */
  ofKind: (playlists: readonly Playlist[], kind: MediaKind): readonly Playlist[] => {
    const type = Playlists.forKind(kind);
    return playlists.filter((p) => p.playlistType === type);
  },

  /** Playlists `item` can be added to: same type, and not smart (those fill themselves). */
  accepting: (playlists: readonly Playlist[], item: MediaItem): readonly Playlist[] => {
    const type = Playlists.typeOf(item);
    return playlists.filter((p) => p.playlistType === type && p.smart !== true);
  },

  /** `server://{machine}/com.plexapp.plugins.library/library/metadata/{ratingKey}`, as PMS expects. */
  itemUri: (server: VerifiedServer, ratingKey: string) =>
    `server://${server.machineIdentifier}/${libraryIdentifier}/library/metadata/${ratingKey}`,

  /** Every playlist on the server. */
  list: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List playlists", "/playlists", Listing).pipe(
      Effect.map((r) => decodeEach(decodePlaylist, r)),
    ),

  /** One playlist, for example the one an address names. */
  get: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) => {
    const key = `/playlists/${encodeURIComponent(ratingKey)}`;
    return pms(ctx, server, `Load playlist ${ratingKey}`, key, Listing).pipe(
      Effect.flatMap((r) => {
        const [playlist] = decodeEach(decodePlaylist, r);
        return playlist === undefined
          ? Effect.fail(
              new ItemNotFound({
                key,
                message: `${server.name} does not have this playlist any more.`,
                detail: `No playlist at ${key}`,
              }),
            )
          : Effect.succeed(playlist);
      }),
    );
  },

  items: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pms(
      ctx,
      server,
      `List items in playlist ${ratingKey}`,
      `/playlists/${encodeURIComponent(ratingKey)}/items`,
      Listing,
    ).pipe(Effect.map(listingItems)),

  /** A new (not smart) playlist holding `item`, named `title`. */
  create: (
    ctx: PlexContext,
    server: VerifiedServer,
    title: string,
    item: MediaItem,
  ): Effect.Effect<Playlist, PlaylistUnsupported | RequestError | UnsafeServerPath> => {
    const op = `Create playlist "${title}"`;
    const type = Playlists.typeOf(item);
    if (type === undefined)
      return Effect.fail(
        new PlaylistUnsupported({
          ratingKey: item.ratingKey,
          message: `${item.title} is not something a Plex playlist can hold. Nothing was created.`,
          detail: `${op}: the item is a ${item.type}`,
        }),
      );
    return pms(
      ctx,
      server,
      op,
      `/playlists?${query({ type, title, smart: 0, uri: Playlists.itemUri(server, item.ratingKey) })}`,
      Created,
      "POST",
    ).pipe(Effect.map((r) => r.MediaContainer.Metadata[0]));
  },

  add: (ctx: PlexContext, server: VerifiedServer, playlist: Playlist, item: MediaItem) =>
    pmsVoid(
      ctx,
      server,
      `Add ${item.title} to playlist "${playlist.title}"`,
      `/playlists/${encodeURIComponent(playlist.ratingKey)}/items?${query({
        uri: Playlists.itemUri(server, item.ratingKey),
      })}`,
      "PUT",
    ),

  remove: (ctx: PlexContext, server: VerifiedServer, playlist: Playlist) =>
    pmsVoid(
      ctx,
      server,
      `Delete playlist "${playlist.title}"`,
      `/playlists/${encodeURIComponent(playlist.ratingKey)}`,
      "DELETE",
    ),
} as const;
