import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { PlaylistUnsupported, type RequestError, type UnsafeServerPath } from "./errors";
import { decodeEach, Listing, listingItems, type MediaItem, PlexCount } from "./library";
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
  smart: S.optionalKey(S.Boolean),
  leafCount: S.optionalKey(PlexCount),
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

  /** Playlists `item` can be added to: same type, and not smart (those fill themselves). */
  accepting: (playlists: readonly Playlist[], item: MediaItem): readonly Playlist[] => {
    const type = Playlists.typeOf(item);
    return playlists.filter((p) => p.playlistType === type && p.smart !== true);
  },

  /** `server://{machine}/com.plexapp.plugins.library/library/metadata/{ratingKey}`, as PMS expects. */
  itemUri: (server: VerifiedServer, ratingKey: string) =>
    `server://${server.machineIdentifier}/${libraryIdentifier}/library/metadata/${ratingKey}`,

  /** Every playlist on the server, or only those for one library section. */
  list: (ctx: PlexContext, server: VerifiedServer, sectionId?: string) =>
    pms(
      ctx,
      server,
      sectionId === undefined
        ? "List playlists"
        : `List playlists for library section ${sectionId}`,
      sectionId === undefined ? "/playlists" : `/playlists?${query({ sectionID: sectionId })}`,
      Listing,
    ).pipe(Effect.map((r) => decodeEach(decodePlaylist, r))),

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
          message: `${op} was not attempted: ${item.title} is a ${item.type}, which no playlist can hold. Nothing was created.`,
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
