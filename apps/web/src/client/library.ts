import { Effect, Result, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { ItemNotFound, LiveTvUnavailable, UnsafeServerPath } from "./errors";
import { requestJson, requestVoid } from "./http";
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

/** One elementary stream of a part. `streamType` 1 is video, 2 audio, 3 subtitles. */
const Stream = S.Struct({
  id: S.Int,
  streamType: S.Int,
  codec: S.optionalKey(S.String),
  displayTitle: S.optionalKey(S.String),
  extendedDisplayTitle: S.optionalKey(S.String),
  title: S.optionalKey(S.String),
  language: S.optionalKey(S.String),
  languageCode: S.optionalKey(S.String),
  selected: S.optionalKey(S.Boolean),
  default: S.optionalKey(S.Boolean),
  /** Present for sidecar (external) subtitle files. */
  key: S.optionalKey(S.String),
});
export type Stream = typeof Stream.Type;

/** Intro and credits markers from `includeMarkers=1`; offsets are milliseconds. */
const Marker = S.Struct({
  type: S.String,
  startTimeOffset: S.Finite,
  endTimeOffset: S.Finite,
});
export type Marker = typeof Marker.Type;

const Part = S.Struct({
  id: S.optionalKey(S.Int),
  key: S.String,
  container: S.optionalKey(S.String),
  Stream: S.optionalKey(S.Array(Stream)),
});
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
  parentIndex: S.optionalKey(S.Int),
  duration: S.optionalKey(S.Finite),
  viewOffset: S.optionalKey(S.Finite),
  viewCount: S.optionalKey(S.Finite),
  leafCount: S.optionalKey(S.Finite),
  viewedLeafCount: S.optionalKey(S.Finite),
  parentRatingKey: S.optionalKey(S.String),
  parentTitle: S.optionalKey(S.String),
  grandparentRatingKey: S.optionalKey(S.String),
  grandparentTitle: S.optionalKey(S.String),
  grandparentArt: S.optionalKey(S.String),
  Media: S.optionalKey(S.Array(Media)),
  Marker: S.optionalKey(S.Array(Marker)),
});
export type MediaItem = typeof MediaItem.Type;

const Metadata = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(MediaItem)) }),
});
const Page = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.optionalKey(S.Array(MediaItem)),
    offset: S.optionalKey(S.Int),
    totalSize: S.optionalKey(S.Int),
  }),
});
const Sections = S.Struct({
  MediaContainer: S.Struct({ Directory: S.optionalKey(S.Array(Section)) }),
});

/**
 * Hub responses (`/hubs/search`, `/hubs/continueWatching`) mix item shapes; tag hubs carry
 * `Directory` entries and some metadata lacks fields we need. Items are decoded one by one
 * so a single odd entry never hides the rest.
 */
const Hubs = S.Struct({
  MediaContainer: S.Struct({
    Hub: S.optionalKey(S.Array(S.Struct({ Metadata: S.optionalKey(S.Array(S.Unknown)) }))),
    Metadata: S.optionalKey(S.Array(S.Unknown)),
  }),
});
const decodeItem = S.decodeUnknownResult(MediaItem);
function hubItems(response: typeof Hubs.Type): readonly MediaItem[] {
  const raw = [
    ...(response.MediaContainer.Hub ?? []).flatMap((hub) => hub.Metadata ?? []),
    ...(response.MediaContainer.Metadata ?? []),
  ];
  const seen = new Set<string>();
  return raw.flatMap((entry) => {
    const decoded = decodeItem(entry);
    if (Result.isFailure(decoded) || seen.has(decoded.success.ratingKey)) return [];
    seen.add(decoded.success.ratingKey);
    return [decoded.success];
  });
}

const RawChannel = S.Struct({
  id: S.optionalKey(S.String),
  key: S.optionalKey(S.String),
  identifier: S.optionalKey(S.String),
  gridKey: S.optionalKey(S.String),
  title: S.String,
  callSign: S.optionalKey(S.String),
  vcn: S.optionalKey(S.String),
  channelVcn: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});
export type Channel = {
  readonly id: string;
  readonly title: string;
  /** The DVR guide this channel is listed in, for looking up what is on air. */
  readonly epgIdentifier: string;
  readonly gridKey?: string;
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

/** One guide entry: a program and the channel stream it airs on. */
const GridProgram = S.Struct({
  title: S.String,
  Media: S.optionalKey(
    S.Array(
      S.Struct({
        channelIdentifier: S.optionalKey(S.String),
        channelVcn: S.optionalKey(S.String),
        onAir: S.optionalKey(S.Boolean),
        beginsAt: S.optionalKey(S.Finite),
        endsAt: S.optionalKey(S.Finite),
        Part: S.optionalKey(S.Array(S.Struct({ key: S.String }))),
      }),
    ),
  ),
});
const Grid = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(GridProgram)) }),
});

function normalizeChannel(raw: typeof RawChannel.Type, epgIdentifier: string): Channel {
  const vcn = raw.vcn ?? raw.channelVcn;
  return {
    id: raw.id ?? raw.key ?? raw.identifier ?? raw.title,
    title: raw.title,
    epgIdentifier,
    ...(raw.gridKey !== undefined ? { gridKey: raw.gridKey } : {}),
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

/** Sort orders offered when browsing a whole section. Values are Plex `sort=` parameters. */
export type LibrarySort = "addedAt:desc" | "titleSort" | "year:desc" | "rating:desc";
export const LibrarySort = {
  all: ["addedAt:desc", "titleSort", "year:desc", "rating:desc"] as const,
  label: (sort: LibrarySort) =>
    ({
      "addedAt:desc": "Recently Added",
      titleSort: "Title A-Z",
      "year:desc": "Year",
      "rating:desc": "Rating",
    })[sort],
} as const;

export type LibraryPage = {
  readonly items: readonly MediaItem[];
  readonly offset: number;
  readonly totalSize: number;
};

/** Plex playback state names for `/:/timeline`. */
export type TimelineState = "playing" | "paused" | "buffering" | "stopped";

export type TimelineReport = {
  readonly ratingKey: string;
  readonly key: string;
  readonly state: TimelineState;
  readonly timeMs: number;
  readonly durationMs: number;
};

export type SearchKind = "movies" | "shows" | "episodes" | "music" | "photos";
export type SearchGroup = {
  readonly kind: SearchKind;
  readonly label: string;
  readonly items: readonly MediaItem[];
};
const searchGroups: readonly {
  readonly kind: SearchKind;
  readonly label: string;
  readonly types: readonly string[];
}[] = [
  { kind: "movies", label: "Movies", types: ["movie"] },
  { kind: "shows", label: "TV Shows", types: ["show"] },
  { kind: "episodes", label: "Episodes", types: ["episode"] },
  { kind: "music", label: "Music", types: ["artist", "album", "track"] },
  { kind: "photos", label: "Photos", types: ["photoalbum", "photo"] },
];

const libraryIdentifier = "com.plexapp.plugins.library";

function resolve(server: VerifiedServer, op: string, path: string) {
  return Effect.fromResult(ServerPath.resolve(server.uri, path)).pipe(
    Effect.mapError(
      (why) =>
        new UnsafeServerPath({
          key: path,
          message: `${op} was refused: ${why}, so the server token was not sent. Pick another item; if this keeps happening, the server returned unexpected metadata.`,
        }),
    ),
  );
}

function pms<A>(
  ctx: PlexContext,
  server: VerifiedServer,
  op: string,
  path: string,
  schema: S.Decoder<A>,
) {
  return resolve(server, op, path).pipe(
    Effect.flatMap((url) =>
      requestJson(op, url, schema, { identity: ctx.identity, token: server.accessToken }),
    ),
  );
}

/** A same-origin PMS call whose response body is irrelevant (timeline, scrobble, stream choice). */
function pmsVoid(
  ctx: PlexContext,
  server: VerifiedServer,
  op: string,
  path: string,
  method: "GET" | "PUT" = "GET",
) {
  return resolve(server, op, path).pipe(
    Effect.flatMap((url) =>
      requestVoid(op, url, { identity: ctx.identity, token: server.accessToken, method }),
    ),
  );
}

const query = (params: Record<string, string | number>) =>
  new URLSearchParams(
    Object.entries(params).map(([name, value]): [string, string] => [name, String(value)]),
  ).toString();

const playableTypes = new Set(["movie", "episode", "track", "photo", "channel", "clip"]);
const leafTypes = new Set(["movie", "episode", "track", "clip"]);

export const Library = {
  sections: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List library sections", "/library/sections", Sections).pipe(
      Effect.map((r) => r.MediaContainer.Directory ?? []),
    ),

  /** One page of a section. Servers that ignore paging still report a consistent total. */
  page: (
    ctx: PlexContext,
    server: VerifiedServer,
    sectionKey: string,
    options: { readonly start: number; readonly size: number; readonly sort: LibrarySort },
  ) =>
    pms(
      ctx,
      server,
      `List library section ${sectionKey}`,
      `/library/sections/${encodeURIComponent(sectionKey)}/all?${query({
        sort: options.sort,
        "X-Plex-Container-Start": options.start,
        "X-Plex-Container-Size": options.size,
      })}`,
      Page,
    ).pipe(
      Effect.map((r): LibraryPage => {
        const items = r.MediaContainer.Metadata ?? [];
        const offset = r.MediaContainer.offset ?? options.start;
        return { items, offset, totalSize: r.MediaContainer.totalSize ?? offset + items.length };
      }),
    ),

  items: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    Library.page(ctx, server, sectionKey, { start: 0, size: 24, sort: "addedAt:desc" }).pipe(
      Effect.map((page) => page.items),
    ),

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

  /** Full metadata with every audio/subtitle stream and intro/credits markers. */
  details: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    Library.item(
      ctx,
      server,
      `/library/metadata/${encodeURIComponent(ratingKey)}?includeMarkers=1`,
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

  /**
   * In-progress and next-up items. Uses `/hubs/continueWatching`; servers older than that
   * hub answer 404 and fall back to the classic On Deck list.
   */
  continueWatching: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "Load Continue Watching", "/hubs/continueWatching", Hubs).pipe(
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404
          ? pms(ctx, server, "Load On Deck", "/library/onDeck", Hubs)
          : Effect.fail(error),
      ),
      Effect.map(hubItems),
    ),

  /** Global search across every library on the server, grouped by what the results are. */
  search: (ctx: PlexContext, server: VerifiedServer, text: string) =>
    pms(
      ctx,
      server,
      `Search for "${text}"`,
      `/hubs/search?${query({ query: text, limit: 12 })}`,
      Hubs,
    ).pipe(Effect.map((r) => Library.groupSearch(hubItems(r)))),

  groupSearch: (items: readonly MediaItem[]): readonly SearchGroup[] =>
    searchGroups.flatMap((group) => {
      const matches = items.filter((item) => group.types.includes(item.type));
      return matches.length > 0 ? [{ kind: group.kind, label: group.label, items: matches }] : [];
    }),

  /** `/:/timeline`: tells the server where playback is so resume points and sessions stay current. */
  timeline: (ctx: PlexContext, server: VerifiedServer, report: TimelineReport) =>
    pmsVoid(
      ctx,
      server,
      `Report ${report.state} at ${Math.round(report.timeMs / 1000)}s for ${report.ratingKey}`,
      `/:/timeline?${query({
        ratingKey: report.ratingKey,
        key: report.key,
        state: report.state,
        time: Math.max(0, Math.round(report.timeMs)),
        duration: Math.max(0, Math.round(report.durationMs)),
        identifier: libraryIdentifier,
      })}`,
    ),

  /** Mark an item (or a whole show/season) watched. */
  scrobble: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pmsVoid(
      ctx,
      server,
      `Mark ${ratingKey} watched`,
      `/:/scrobble?${query({ identifier: libraryIdentifier, key: ratingKey })}`,
    ),

  unscrobble: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pmsVoid(
      ctx,
      server,
      `Mark ${ratingKey} unwatched`,
      `/:/unscrobble?${query({ identifier: libraryIdentifier, key: ratingKey })}`,
    ),

  /** Persist the audio/subtitle choice for a part; `subtitleStreamID: 0` turns subtitles off. */
  selectStreams: (
    ctx: PlexContext,
    server: VerifiedServer,
    partId: number,
    choice: { readonly audioStreamID?: number; readonly subtitleStreamID?: number },
  ) =>
    pmsVoid(
      ctx,
      server,
      `Select streams for part ${partId}`,
      `/library/parts/${partId}?${query({
        ...(choice.audioStreamID === undefined ? {} : { audioStreamID: choice.audioStreamID }),
        ...(choice.subtitleStreamID === undefined
          ? {}
          : { subtitleStreamID: choice.subtitleStreamID }),
        allParts: 1,
      })}`,
      "PUT",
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
          ).pipe(
            Effect.map((c) =>
              (c.MediaContainer.Channel ?? []).map((raw) =>
                normalizeChannel(raw, dvr.epgIdentifier),
              ),
            ),
          ),
        ),
      ),
      Effect.map((lists) => lists.flat()),
    ),

  /**
   * What a channel is airing now, as a playable live item, read from the DVR guide grid.
   * Fails with `LiveTvUnavailable` when nothing on air has a stream (no tuner, no guide data).
   */
  liveStream: (ctx: PlexContext, server: VerifiedServer, channel: Channel, nowMs = Date.now()) => {
    const now = Math.floor(nowMs / 1000);
    const params = new URLSearchParams({ type: "1" });
    if (channel.gridKey !== undefined) params.set("channelGridKey", channel.gridKey);
    params.set("beginsAt<", String(now));
    params.set("endsAt>", String(now));
    return pms(
      ctx,
      server,
      `Load the guide for ${channel.title}`,
      `/${channel.epgIdentifier}/grid?${params}`,
      Grid,
    ).pipe(
      Effect.flatMap((grid) => {
        const airing = (grid.MediaContainer.Metadata ?? []).flatMap((program) =>
          (program.Media ?? []).flatMap((media) => {
            const onChannel =
              media.channelIdentifier === channel.id ||
              (channel.vcn !== undefined && media.channelVcn === channel.vcn);
            const onAir =
              media.onAir === true ||
              (media.beginsAt !== undefined &&
                media.endsAt !== undefined &&
                media.beginsAt <= now &&
                now < media.endsAt);
            const part = media.Part?.[0];
            return onChannel && onAir && part ? [{ program, part }] : [];
          }),
        );
        const [first] = airing;
        if (!first)
          return Effect.fail(
            new LiveTvUnavailable({
              channelId: channel.id,
              message: `${channel.title} has nothing streamable on air right now. The DVR may have no free tuner or no guide data for this hour; check the DVR in Plex settings, then try again.`,
            }),
          );
        const item: MediaItem = {
          ratingKey: channel.id,
          key: first.part.key,
          type: "channel",
          title: `${channel.title} · ${first.program.title}`,
          ...(channel.thumb !== undefined ? { thumb: channel.thumb } : {}),
          Media: [{ container: "m3u8", Part: [{ key: first.part.key, container: "m3u8" }] }],
        };
        return Effect.succeed(item);
      }),
    );
  },

  isPlayable: (item: MediaItem) =>
    playableTypes.has(item.type) && item.Media?.[0]?.Part[0] !== undefined,

  /** Items whose watch progress the server tracks. */
  tracksProgress: (item: MediaItem) => leafTypes.has(item.type),

  /** Fully watched: a played leaf with no resume point, or a container with every leaf played. */
  isWatched: (item: MediaItem) => {
    if (leafTypes.has(item.type)) return (item.viewCount ?? 0) > 0 && !item.viewOffset;
    return (
      item.leafCount !== undefined &&
      item.leafCount > 0 &&
      (item.viewedLeafCount ?? 0) >= item.leafCount
    );
  },

  /** Whether "Mark Watched" applies: leaves and the containers that hold them. */
  canMarkWatched: (item: MediaItem) =>
    leafTypes.has(item.type) || ["show", "season", "album", "artist"].includes(item.type),

  /** Watched fraction for a progress bar, if the item is partly played. */
  progress: (item: MediaItem) =>
    item.viewOffset && item.duration ? Math.min(1, item.viewOffset / item.duration) : undefined,

  /** `S01E02`, when the item is an episode with both indexes. */
  episodeCode: (item: MediaItem) =>
    item.type === "episode" && item.parentIndex !== undefined && item.index !== undefined
      ? `S${String(item.parentIndex).padStart(2, "0")}E${String(item.index).padStart(2, "0")}`
      : undefined,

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
