import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { ItemNotFound, UnsafeServerPath } from "./errors";
import { requestJson } from "./http";
import { ServerPath } from "./serverPath";

export type MediaKind = "movies" | "tv" | "liveTv" | "music" | "photos";

export const MediaKind = {
  all: ["movies", "tv", "liveTv", "music", "photos"] as const,
  /** Plex section `type` to the Multiplex media kind it is presented as. */
  fromSectionType: (type: string): MediaKind | undefined => {
    switch (type) {
      case "movie":
        return "movies";
      case "show":
        return "tv";
      case "livetv":
        return "liveTv";
      case "artist":
        return "music";
      case "photo":
        return "photos";
      default:
        return undefined;
    }
  },
  label: (kind: MediaKind) =>
    ({ movies: "Movies", tv: "TV Shows", liveTv: "Live TV", music: "Music", photos: "Photos" })[
      kind
    ],
} as const;

const Section = S.Struct({ key: S.String, type: S.String, title: S.String });
export type Section = typeof Section.Type;

const Part = S.Struct({ key: S.String, container: S.optionalKey(S.String) });
const Media = S.Struct({
  container: S.optionalKey(S.String),
  duration: S.optionalKey(S.Finite),
  videoCodec: S.optionalKey(S.String),
  audioCodec: S.optionalKey(S.String),
  width: S.optionalKey(S.Int),
  height: S.optionalKey(S.Int),
  bitrate: S.optionalKey(S.Finite),
  Part: S.Array(Part),
});

export const MediaItem = S.Struct({
  ratingKey: S.String,
  key: S.String,
  type: S.String,
  title: S.String,
  summary: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
  art: S.optionalKey(S.String),
  year: S.optionalKey(S.Int),
  index: S.optionalKey(S.Int),
  duration: S.optionalKey(S.Finite),
  viewOffset: S.optionalKey(S.Finite),
  parentRatingKey: S.optionalKey(S.String),
  grandparentRatingKey: S.optionalKey(S.String),
  Media: S.optionalKey(S.Array(Media)),
});
export type MediaItem = typeof MediaItem.Type;

const Metadata = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(MediaItem)) }),
});
const Sections = S.Struct({
  MediaContainer: S.Struct({ Directory: S.optionalKey(S.Array(Section)) }),
});

const RawChannel = S.Struct({
  id: S.optionalKey(S.String),
  key: S.optionalKey(S.String),
  identifier: S.optionalKey(S.String),
  title: S.String,
  callSign: S.optionalKey(S.String),
  vcn: S.optionalKey(S.String),
  channelVcn: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});
export type Channel = {
  readonly id: string;
  readonly title: string;
  readonly callSign?: string;
  readonly vcn?: string;
  readonly thumb?: string;
};

const Dvrs = S.Struct({
  MediaContainer: S.Struct({
    Dvr: S.optionalKey(
      S.Array(S.Struct({ key: S.String, epgIdentifier: S.String, lineup: S.String })),
    ),
  }),
});
const Channels = S.Struct({
  MediaContainer: S.Struct({ Channel: S.optionalKey(S.Array(RawChannel)) }),
});

function normalizeChannel(raw: typeof RawChannel.Type): Channel {
  const vcn = raw.vcn ?? raw.channelVcn;
  return {
    id: raw.id ?? raw.key ?? raw.identifier ?? raw.title,
    title: raw.title,
    ...(raw.callSign !== undefined ? { callSign: raw.callSign } : {}),
    ...(vcn !== undefined ? { vcn } : {}),
    ...(raw.thumb !== undefined ? { thumb: raw.thumb } : {}),
  };
}

export type Library = {
  readonly kind: MediaKind;
  readonly section: Section;
  readonly items: readonly MediaItem[];
};

function pms<A>(
  ctx: PlexContext,
  server: VerifiedServer,
  op: string,
  path: string,
  schema: S.Decoder<A>,
) {
  return Effect.fromResult(ServerPath.resolve(server.uri, path)).pipe(
    Effect.mapError(
      (why) =>
        new UnsafeServerPath({
          key: path,
          message: `${op} was refused: ${why}, so the server token was not sent. Pick another item; if this keeps happening, the server returned unexpected metadata.`,
        }),
    ),
    Effect.flatMap((url) =>
      requestJson(op, url, schema, { identity: ctx.identity, token: server.accessToken }),
    ),
  );
}

const playableTypes = new Set(["movie", "episode", "track", "photo", "channel", "clip"]);

export const Library = {
  sections: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List library sections", "/library/sections", Sections).pipe(
      Effect.map((r) => r.MediaContainer.Directory ?? []),
    ),

  items: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    pms(
      ctx,
      server,
      `List library section ${sectionKey}`,
      `/library/sections/${encodeURIComponent(sectionKey)}/all?sort=addedAt:desc&X-Plex-Container-Start=0&X-Plex-Container-Size=24`,
      Metadata,
    ).pipe(Effect.map((r) => r.MediaContainer.Metadata ?? [])),

  children: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pms(
      ctx,
      server,
      `List children of ${ratingKey}`,
      `/library/metadata/${encodeURIComponent(ratingKey)}/children`,
      Metadata,
    ).pipe(Effect.map((r) => r.MediaContainer.Metadata ?? [])),

  /** One item by its metadata key, for example the one a Watch Together room points at. */
  item: (ctx: PlexContext, server: VerifiedServer, key: string) =>
    pms(ctx, server, `Load ${key}`, key, Metadata).pipe(
      Effect.flatMap((r) => {
        const first = r.MediaContainer.Metadata?.[0];
        return first
          ? Effect.succeed(first)
          : Effect.fail(
              new ItemNotFound({
                key,
                message: `${server.name} has no item at ${key}. It may have been removed; pick something else to watch.`,
              }),
            );
      }),
    ),

  /** Every section Multiplex knows how to present, with its items, fetched concurrently. */
  all: (ctx: PlexContext, server: VerifiedServer) =>
    Library.sections(ctx, server).pipe(
      Effect.flatMap((sections) =>
        Effect.forEach(
          sections.flatMap((section) => {
            const kind = MediaKind.fromSectionType(section.type);
            return kind ? [{ kind, section }] : [];
          }),
          ({ kind, section }) =>
            Library.items(ctx, server, section.key).pipe(
              Effect.map((items): Library => ({ kind, section, items })),
            ),
          { concurrency: 5 },
        ),
      ),
    ),

  /** Live TV channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint. */
  channels: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List DVRs", "/livetv/dvrs", Dvrs).pipe(
      Effect.flatMap((r) =>
        Effect.forEach(r.MediaContainer.Dvr ?? [], (dvr) =>
          pms(
            ctx,
            server,
            `List channels for DVR ${dvr.key}`,
            `/livetv/epg/channels?lineup=${encodeURIComponent(dvr.lineup)}`,
            Channels,
          ).pipe(Effect.map((c) => (c.MediaContainer.Channel ?? []).map(normalizeChannel))),
        ),
      ),
      Effect.map((lists) => lists.flat()),
    ),

  isPlayable: (item: MediaItem) =>
    playableTypes.has(item.type) && item.Media?.[0]?.Part[0] !== undefined,

  /** Server-relative image transcode; works for posters, stills, album art and photos. */
  imageUrl: (server: VerifiedServer, path: string, width: number, height: number) => {
    const url = new URL("/photo/:/transcode", server.uri);
    url.searchParams.set("width", String(Math.round(width)));
    url.searchParams.set("height", String(Math.round(height)));
    url.searchParams.set("minSize", "1");
    url.searchParams.set("upscale", "1");
    url.searchParams.set("url", path);
    url.searchParams.set("X-Plex-Token", server.accessToken);
    return url.href;
  },
} as const;
