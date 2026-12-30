import { Effect, Result, Schema as S, SchemaTransformation } from "effect";
import { ClientIdentity, type PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import {
  type DecodeError,
  HttpStatusError,
  ItemNotFound,
  LiveTvUnavailable,
  NetworkError,
  type RequestError,
  UnsafeServerPath,
} from "./errors";
import { Format } from "./format";
import { RequestFailure, requestBlob, requestJson, requestText } from "./http";
import { type FoundPerson, People } from "./people";
import { pms, pmsVoid, query, resolve } from "./pms";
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
type Section = typeof Section.Type;

/** One elementary stream of a part. `streamType` 1 is video, 2 audio, 3 subtitles. */
const Stream = S.Struct({
  id: S.Int,
  streamType: S.Int,
  codec: S.optionalKey(S.String),
  /** Audio channel count: 2 is stereo, 6 is 5.1. */
  channels: S.optionalKey(S.Int),
  audioChannelLayout: S.optionalKey(S.String),
  samplingRate: S.optionalKey(S.Finite),
  bitrate: S.optionalKey(S.Finite),
  bitDepth: S.optionalKey(S.Int),
  width: S.optionalKey(S.Int),
  height: S.optionalKey(S.Int),
  frameRate: S.optionalKey(S.Finite),
  profile: S.optionalKey(S.String),
  colorSpace: S.optionalKey(S.String),
  colorTrc: S.optionalKey(S.String),
  displayTitle: S.optionalKey(S.String),
  extendedDisplayTitle: S.optionalKey(S.String),
  title: S.optionalKey(S.String),
  language: S.optionalKey(S.String),
  languageCode: S.optionalKey(S.String),
  selected: S.optionalKey(S.Boolean),
  default: S.optionalKey(S.Boolean),
  forced: S.optionalKey(S.Boolean),
  hearingImpaired: S.optionalKey(S.Boolean),
  /** Present for sidecar (external) subtitle files. */
  key: S.optionalKey(S.String),
});
/**
 * A part's streams. Plex can list captions built into the video before it gives them an id. They
 * cannot be picked without one, and must not cost the whole item.
 */
const Listed = S.Union([Stream, S.Struct({ id: S.optionalKey(S.Undefined) })]);
type Listed = typeof Listed.Type;
const IdentifiedStreams = S.Array(Listed).pipe(
  S.decodeTo(
    S.Array(S.toType(Stream)),
    SchemaTransformation.transform({
      decode: (streams): readonly (typeof Stream.Type)[] =>
        streams.filter((stream) => stream.id !== undefined),
      encode: (streams: readonly (typeof Stream.Type)[]): readonly Listed[] => streams,
    }),
  ),
);
export type Stream = typeof Stream.Type;

const MetadataTag = S.Struct({
  tag: S.String,
});

const MetadataRole = S.Struct({
  id: S.optionalKey(S.Int),
  /** What lists everything else with this person in it, such as `actor=5`. */
  filter: S.optionalKey(S.String),
  tag: S.String,
  role: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});
export type MetadataRole = typeof MetadataRole.Type;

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
  file: S.optionalKey(S.String),
  size: S.optionalKey(S.Finite),
  duration: S.optionalKey(S.Finite),
  container: S.optionalKey(S.String),
  videoProfile: S.optionalKey(S.String),
  audioProfile: S.optionalKey(S.String),
  Stream: S.optionalKey(IdentifiedStreams),
});
const Media = S.Struct({
  id: S.optionalKey(S.Int),
  container: S.optionalKey(S.String),
  duration: S.optionalKey(S.Finite),
  videoCodec: S.optionalKey(S.String),
  videoResolution: S.optionalKey(S.String),
  videoFrameRate: S.optionalKey(S.String),
  videoProfile: S.optionalKey(S.String),
  audioCodec: S.optionalKey(S.String),
  audioChannels: S.optionalKey(S.Int),
  audioProfile: S.optionalKey(S.String),
  aspectRatio: S.optionalKey(S.Finite),
  width: S.optionalKey(S.Int),
  height: S.optionalKey(S.Int),
  bitrate: S.optionalKey(S.Finite),
  Part: S.Array(Part),
});

/** Plex JSON sends some counts as numbers and others as numeric strings. */
export const PlexCount = S.Union([S.Finite, S.FiniteFromString]);
/** PMS sends a flag, such as `smart`, as a boolean, a bit or a bit string depending on version and endpoint. */
export const PlexFlag = S.Union([
  S.Boolean,
  S.BooleanFromBit,
  S.Literals(["0", "1"]).pipe(
    S.decodeTo(
      S.Boolean,
      SchemaTransformation.transform({
        decode: (bit) => bit === "1",
        encode: (flag): "0" | "1" => (flag ? "1" : "0"),
      }),
    ),
  ),
]);

export const MediaItem = S.Struct({
  ratingKey: S.String,
  key: S.String,
  /** Plex agent GUID; `plex://movie/<id>` names the title on Plex Discover too. */
  guid: S.optionalKey(S.String),
  type: S.String,
  title: S.String,
  tagline: S.optionalKey(S.String),
  summary: S.optionalKey(S.String),
  contentRating: S.optionalKey(S.String),
  studio: S.optionalKey(S.String),
  rating: S.optionalKey(S.Finite),
  audienceRating: S.optionalKey(S.Finite),
  originallyAvailableAt: S.optionalKey(S.String),
  librarySectionTitle: S.optionalKey(S.String),
  librarySectionID: S.optionalKey(S.Union([S.Finite, S.FiniteFromString])),
  thumb: S.optionalKey(S.String),
  art: S.optionalKey(S.String),
  year: S.optionalKey(S.Int),
  index: S.optionalKey(S.Int),
  parentIndex: S.optionalKey(S.Int),
  duration: S.optionalKey(S.Finite),
  viewOffset: S.optionalKey(S.Finite),
  viewCount: S.optionalKey(S.Finite),
  /** In seconds, as Plex counts time. */
  lastViewedAt: S.optionalKey(S.Finite),
  leafCount: S.optionalKey(S.Finite),
  viewedLeafCount: S.optionalKey(S.Finite),
  /** Collections in search results can carry this as a numeric string. */
  childCount: S.optionalKey(PlexCount),
  /** Its number in the playlist it was listed from. */
  playlistItemID: S.optionalKey(PlexCount),
  parentRatingKey: S.optionalKey(S.String),
  parentTitle: S.optionalKey(S.String),
  /** Who a song is by, where the album is by somebody else. */
  originalTitle: S.optionalKey(S.String),
  grandparentRatingKey: S.optionalKey(S.String),
  grandparentTitle: S.optionalKey(S.String),
  grandparentArt: S.optionalKey(S.String),
  grandparentThumb: S.optionalKey(S.String),
  parentThumb: S.optionalKey(S.String),
  Genre: S.optionalKey(S.Array(MetadataTag)),
  Director: S.optionalKey(S.Array(MetadataTag)),
  Writer: S.optionalKey(S.Array(MetadataTag)),
  Country: S.optionalKey(S.Array(MetadataTag)),
  Role: S.optionalKey(S.Array(MetadataRole)),
  Media: S.optionalKey(S.Array(Media)),
  Marker: S.optionalKey(S.Array(Marker)),
});
export type MediaItem = typeof MediaItem.Type;

const Metadata = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(MediaItem)) }),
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
    Hub: S.optionalKey(
      S.Array(
        S.Struct({
          type: S.optionalKey(S.String),
          Metadata: S.optionalKey(S.Array(S.Unknown)),
          Directory: S.optionalKey(S.Array(S.Unknown)),
        }),
      ),
    ),
    Metadata: S.optionalKey(S.Array(S.Unknown)),
  }),
});
const decodeItem = S.decodeUnknownResult(MediaItem);
function hubItems(response: typeof Hubs.Type): readonly MediaItem[] {
  return decodeItems([
    ...(response.MediaContainer.Hub ?? []).flatMap((hub) => hub.Metadata ?? []),
    ...(response.MediaContainer.Metadata ?? []),
  ]);
}

const hubPeople = (response: typeof Hubs.Type): readonly FoundPerson[] =>
  People.each(
    (response.MediaContainer.Hub ?? [])
      .filter((hub) => People.hubs.has(hub.type ?? ""))
      .flatMap((hub) => hub.Directory ?? []),
  );

/** Items decoded one by one, first of each rating key kept; entries that do not fit are skipped. */
function decodeItems(raw: readonly unknown[]): readonly MediaItem[] {
  const seen = new Set<string>();
  return raw.flatMap((entry) => {
    const decoded = decodeItem(entry);
    if (Result.isFailure(decoded) || seen.has(decoded.success.ratingKey)) return [];
    seen.add(decoded.success.ratingKey);
    return [decoded.success];
  });
}

/** `/hubs/sections/{key}`: a section's own hubs (Continue Watching, Recently Added, ...). */
const SectionHubs = S.Struct({
  MediaContainer: S.Struct({ Hub: S.optionalKey(S.Array(S.Unknown)) }),
});
const decodeHub = S.decodeUnknownResult(
  S.Struct({
    hubIdentifier: S.optionalKey(S.String),
    key: S.optionalKey(S.String),
    more: S.optionalKey(PlexFlag),
    title: S.String,
    Metadata: S.optionalKey(S.Array(S.Unknown)),
  }),
);

/** One hub of a library section, with the items Multiplex can show. */
export type SectionHub = {
  readonly id: string;
  readonly title: string;
  /** Lists everything in the hub; absent when `items` is all there is. */
  readonly key?: string;
  readonly items: readonly MediaItem[];
};

/** A collection in a library section (`/library/sections/{key}/collections`). */
const Collection = S.Struct({
  ratingKey: S.String,
  key: S.String,
  title: S.String,
  summary: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
  art: S.optionalKey(S.String),
  childCount: S.optionalKey(PlexCount),
});
export type Collection = typeof Collection.Type;
const decodeCollection = S.decodeUnknownResult(Collection);

/** A list endpoint whose entries are decoded one by one (collections, playlists, their items). */
export const Listing = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(S.Unknown)) }),
});

const collectionPageSize = 50;
const CollectionPage = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.optionalKey(S.Array(S.Unknown)),
    totalSize: S.optionalKey(PlexCount),
  }),
});

/** Entries of a listing that decode; one odd entry never hides the rest. */
export function decodeEach<A>(
  decode: (entry: unknown) => Result.Result<A, unknown>,
  listing: typeof Listing.Type,
): readonly A[] {
  return (listing.MediaContainer.Metadata ?? []).flatMap((entry) => {
    const decoded = decode(entry);
    return Result.isSuccess(decoded) ? [decoded.success] : [];
  });
}

/** Items of a listing Multiplex can show, one per rating key. */
export const listingItems = (listing: typeof Listing.Type) =>
  decodeItems(listing.MediaContainer.Metadata ?? []);

/** One row of a long list, at its own place there. */
export type ListRow =
  | { readonly kind: "Title"; readonly item: MediaItem }
  /** Something that Multiplex cannot show, under the name the server gives it, if any. */
  | { readonly kind: "Unshown"; readonly title: string | undefined };

const Core = S.Struct({ ratingKey: S.String, key: S.String, type: S.String, title: S.String });
const decodeCore = S.decodeUnknownResult(Core);
const decodeName = S.decodeUnknownResult(S.Struct({ title: S.String }));

/** An item without the details that make no sense, as long as it can be named and opened. */
function decodeLeniently(raw: unknown): Result.Result<MediaItem, unknown> {
  const whole = decodeItem(raw);
  const core = decodeCore(raw);
  if (Result.isSuccess(whole) || Result.isFailure(core)) return whole;
  let fitting: Record<string, unknown> = { ...core.success };
  for (const [name, value] of Object.entries(raw ?? {})) {
    const more = { ...fitting, [name]: value };
    if (Result.isSuccess(decodeItem(more))) fitting = more;
  }
  return decodeItem(fitting);
}

/**
 * Every row of a listing, so that each keeps its place: with one left out, all that follow would
 * move up as soon as its page is read.
 */
export const listedRows = (listing: typeof Listing.Type): readonly ListRow[] =>
  (listing.MediaContainer.Metadata ?? []).map((raw): ListRow => {
    const item = decodeLeniently(raw);
    if (Result.isSuccess(item)) return { kind: "Title", item: item.success };
    const named = decodeName(raw);
    return { kind: "Unshown", title: Result.isSuccess(named) ? named.success.title : undefined };
  });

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
  /** The DVR guide this channel is listed in; an antenna can be set up without one. */
  readonly epgIdentifier?: string;
  /** DVR and lineup channel a real PMS tunes with `POST /livetv/dvrs/{dvr}/channels/{id}/tune`. */
  readonly tuning?: { readonly dvrKey: string; readonly channelIdentifier: string };
  readonly gridKey?: string;
  readonly callSign?: string;
  readonly vcn?: string;
  readonly thumb?: string;
};

const Dvrs = S.Struct({
  MediaContainer: S.Struct({
    Dvr: S.optionalKey(
      S.Array(
        S.Struct({ key: S.String, epgIdentifier: S.optionalKey(S.String), lineup: S.String }),
      ),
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
/** `/{epg}/hubs/onnow/all`: the guide's "On Now" hub, programs grouped into hubs or listed flat. */
const OnNow = S.Struct({
  MediaContainer: S.Struct({
    Hub: S.optionalKey(S.Array(S.Struct({ Metadata: S.optionalKey(S.Array(GridProgram)) }))),
    Metadata: S.optionalKey(S.Array(GridProgram)),
  }),
});
type GridProgram = typeof GridProgram.Type;

/**
 * A tuned program: `/livetv/dvrs/{dvr}/channels/{id}/tune` answers with its live session. `key` is
 * the session, which only the universal transcoder can stream; the part's own playlist is a 404.
 */
const TunedProgram = S.Struct({
  key: S.String,
  ratingKey: S.optionalKey(S.String),
  title: S.optionalKey(S.String),
  Media: S.optionalKey(
    S.Array(S.Struct({ Part: S.optionalKey(S.Array(S.Struct({ key: S.String }))) })),
  ),
});
/**
 * A channel Plex tuned for this browser. It holds one of the server's tuners until it is reported
 * stopped. `id` is what the tune, the stream and every report call it: PMS serves no media to
 * another name.
 */
export type TunedSession = {
  readonly id: string;
  readonly key: string;
  readonly ratingKey: string;
};
/** A channel ready to play; `tuned` is absent when its stream came from the guide itself. */
export type LiveStream = { readonly item: MediaItem; readonly tuned?: TunedSession };

/** PMS answers once the tuner delivers, which can take well over ten seconds. */
const tuneTimeoutMs = 30_000;
const Tuned = S.Struct({
  MediaContainer: S.Struct({
    /** Why nothing was tuned. The status is still 200. */
    message: S.optionalKey(S.String),
    MediaSubscription: S.optionalKey(
      S.Array(
        S.Struct({
          MediaGrabOperation: S.optionalKey(
            S.Array(
              S.Struct({
                Metadata: S.optionalKey(S.Union([TunedProgram, S.Array(TunedProgram)])),
              }),
            ),
          ),
        }),
      ),
    ),
  }),
});

/** The first tuned program with a stream part: its live session and that part. */
function tunedSession(response: typeof Tuned.Type) {
  const programs = (response.MediaContainer.MediaSubscription ?? [])
    .flatMap((sub) => sub.MediaGrabOperation ?? [])
    .flatMap((grab) =>
      grab.Metadata === undefined
        ? []
        : Array.isArray(grab.Metadata)
          ? grab.Metadata
          : [grab.Metadata],
    );
  for (const program of programs) {
    const part = program.Media?.[0]?.Part?.[0]?.key;
    if (part !== undefined)
      return { title: program.title, key: program.key, ratingKey: program.ratingKey, part };
  }
  return undefined;
}

/** Plex EPG identifiers look like `tv.plex.providers.epg.xmltv:73`; the colon stays literal. */
const epgIdentifierPattern = /^[A-Za-z0-9._:-]+$/;

function normalizeChannel(
  raw: typeof RawChannel.Type,
  dvr: { readonly key: string; readonly epgIdentifier?: string },
): Channel {
  const vcn = raw.vcn ?? raw.channelVcn;
  // `/livetv/epg/channels` names the guide's grid key `key`; other channel lists say `gridKey`.
  const gridKey = raw.gridKey ?? raw.key;
  // The same key tunes the channel. Its `identifier` is the tuner's own number, which Plex refuses.
  const tuned = raw.key ?? raw.identifier;
  return {
    id: raw.id ?? raw.key ?? raw.identifier ?? raw.title,
    title: raw.title,
    ...(dvr.epgIdentifier === undefined ? {} : { epgIdentifier: dvr.epgIdentifier }),
    ...(tuned !== undefined ? { tuning: { dvrKey: dvr.key, channelIdentifier: tuned } } : {}),
    ...(gridKey !== undefined ? { gridKey } : {}),
    ...(raw.callSign !== undefined ? { callSign: raw.callSign } : {}),
    ...(vcn !== undefined ? { vcn } : {}),
    ...(raw.thumb !== undefined ? { thumb: raw.thumb } : {}),
  };
}

/** A library section Multiplex can present, before any of its items are loaded. */
export type LibrarySection = {
  readonly kind: MediaKind;
  readonly section: Section;
};

export type Library = LibrarySection & { readonly items: readonly MediaItem[] };

/** Plex playback state names for `/:/timeline`. */
export type TimelineState = "playing" | "paused" | "buffering" | "stopped";

export type TimelineReport = {
  readonly ratingKey: string;
  readonly key: string;
  readonly state: TimelineState;
  readonly timeMs: number;
  readonly durationMs: number;
  /** The tuned session this is about, for Live TV. */
  readonly sessionIdentifier?: string;
};

type SearchKind = "movies" | "shows" | "episodes" | "music" | "collections" | "photos";
type SearchGroup = {
  readonly kind: SearchKind;
  readonly label: string;
  readonly items: readonly MediaItem[];
};
/** What one server found: titles by kind, and people. */
export type SearchResults = {
  readonly groups: readonly SearchGroup[];
  readonly people: readonly FoundPerson[];
};
/** The groups search results are shown in, in order. */
export const searchGroups: readonly {
  readonly kind: SearchKind;
  readonly label: string;
  readonly types: readonly string[];
}[] = [
  { kind: "movies", label: "Movies", types: ["movie"] },
  { kind: "shows", label: "TV Shows", types: ["show"] },
  { kind: "episodes", label: "Episodes", types: ["episode"] },
  { kind: "music", label: "Music", types: ["artist", "album", "track"] },
  { kind: "collections", label: "Collections", types: ["collection"] },
  { kind: "photos", label: "Photos", types: ["photoalbum", "photo"] },
];

const libraryIdentifier = "com.plexapp.plugins.library";
const downloadTimeoutMs = 6 * 60 * 60_000;

const playableTypes = new Set(["movie", "episode", "track", "channel", "clip"]);
/** A song this long is no song: music libraries hold spoken books, whose place is worth keeping. */
const longSongMs = 20 * 60 * 1000;
const leafTypes = new Set(["movie", "episode", "track", "clip"]);

const timelinePath = (report: TimelineReport) =>
  `/:/timeline?${query({
    ratingKey: report.ratingKey,
    key: report.key,
    state: report.state,
    time: Math.max(0, Math.round(report.timeMs)),
    duration: Math.max(0, Math.round(report.durationMs)),
    identifier: libraryIdentifier,
    ...(report.sessionIdentifier === undefined
      ? {}
      : { "X-Plex-Session-Identifier": report.sessionIdentifier }),
  })}`;

/** The same request may succeed a moment later. */
const isTransient = (error: UnsafeServerPath | NetworkError | HttpStatusError | DecodeError) =>
  error instanceof NetworkError || (error instanceof HttpStatusError && error.status >= 500);

/** A missing guide (404) is "nothing on", not a failure to report. */
const noGuideOn404 = (error: HttpStatusError) =>
  error.status === 404 ? Effect.succeed<readonly GridProgram[]>([]) : Effect.fail(error);

/** Programs airing now on `channel` that carry a stream part. */
function airingOn(programs: readonly GridProgram[], channel: Channel, now: number) {
  return programs.flatMap((program) =>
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
}

export const Library = {
  /** The sections Multiplex knows how to present, in the server's order. */
  sections: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List library sections", "/library/sections", Sections).pipe(
      Effect.map((r): readonly LibrarySection[] =>
        (r.MediaContainer.Directory ?? []).flatMap((section) => {
          const kind = MediaKind.fromSectionType(section.type);
          return kind ? [{ kind, section }] : [];
        }),
      ),
    ),

  /** A section's newest items, enough to tell which libraries have anything to show. */
  items: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    pms(
      ctx,
      server,
      `List library section ${sectionKey}`,
      `/library/sections/${encodeURIComponent(sectionKey)}/all?${query({
        sort: "addedAt:desc",
        "X-Plex-Container-Start": 0,
        "X-Plex-Container-Size": 24,
      })}`,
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

  /** Every song of an artist, album after album. */
  songs: (ctx: PlexContext, server: VerifiedServer, artistKey: string) =>
    pms(
      ctx,
      server,
      `List songs of ${artistKey}`,
      `/library/metadata/${encodeURIComponent(artistKey)}/allLeaves`,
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
                message: `${server.name} does not have this title any more. Pick something else to watch.`,
                detail: `No item at ${key}`,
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

  /** Every presentable section with its items, fetched concurrently. */
  all: (ctx: PlexContext, server: VerifiedServer) =>
    Library.sections(ctx, server).pipe(
      Effect.flatMap((sections) =>
        Effect.forEach(
          sections,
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
   * hub answer 404 and fall back to the classic On Deck list. `sectionKeys` keeps it to those
   * libraries.
   */
  continueWatching: (
    ctx: PlexContext,
    server: VerifiedServer,
    sectionKeys?: readonly string[] | undefined,
  ) =>
    pms(
      ctx,
      server,
      "Load Continue Watching",
      sectionKeys === undefined
        ? "/hubs/continueWatching"
        : `/hubs/continueWatching?${query({ contentDirectoryID: sectionKeys.join(",") })}`,
      Hubs,
    ).pipe(
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404
          ? pms(ctx, server, "Load On Deck", "/library/onDeck", Hubs)
          : Effect.fail(error),
      ),
      Effect.map(hubItems),
      // On Deck is of every library.
      Effect.map((items) =>
        sectionKeys === undefined
          ? items
          : items.filter(
              ({ librarySectionID: section }) =>
                section === undefined || sectionKeys.includes(String(section)),
            ),
      ),
    ),

  /**
   * `PUT /actions/removeFromContinueWatching`: hide an item from Continue Watching. Its watch
   * history stays on the server.
   */
  removeFromContinueWatching: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pmsVoid(
      ctx,
      server,
      `Remove ${ratingKey} from Continue Watching`,
      `/actions/removeFromContinueWatching?${query({ ratingKey })}`,
      "PUT",
    ),

  /**
   * A section's own hubs, each with the items Multiplex can show; hubs left empty are dropped.
   * Servers without section hubs answer 404, which is no hubs rather than a failure.
   */
  sectionHubs: (ctx: PlexContext, server: VerifiedServer, sectionKey: string, count = 12) =>
    pms(
      ctx,
      server,
      `Load hubs for library section ${sectionKey}`,
      `/hubs/sections/${encodeURIComponent(sectionKey)}?${query({ count })}`,
      SectionHubs,
    ).pipe(
      Effect.map((r): readonly SectionHub[] =>
        (r.MediaContainer.Hub ?? []).flatMap((raw) => {
          const hub = decodeHub(raw);
          if (Result.isFailure(hub)) return [];
          const { hubIdentifier, key, more, title } = hub.success;
          const received = hub.success.Metadata ?? [];
          const items = decodeItems(received);
          if (items.length === 0) return [];
          const all = key !== undefined && (more ?? received.length >= count) ? { key } : {};
          return [{ id: hubIdentifier ?? title, title, ...all, items }];
        }),
      ),
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404 ? Effect.succeed<readonly SectionHub[]>([]) : Effect.fail(error),
      ),
    ),

  /** All of a section's collections, page by page. */
  collections: (ctx: PlexContext, server: VerifiedServer, sectionKey: string) =>
    Effect.gen(function* () {
      const collections: Collection[] = [];
      let offset = 0;
      while (true) {
        const r = yield* pms(
          ctx,
          server,
          `List collections in library section ${sectionKey}`,
          `/library/sections/${encodeURIComponent(sectionKey)}/collections?${query({
            "X-Plex-Container-Start": offset,
            "X-Plex-Container-Size": collectionPageSize,
          })}`,
          CollectionPage,
        );
        collections.push(...decodeEach(decodeCollection, r));
        const received = r.MediaContainer.Metadata?.length ?? 0;
        offset += received;
        if (received === 0 || offset >= (r.MediaContainer.totalSize ?? 0)) return collections;
      }
    }),

  /** The items in one collection. */
  collectionItems: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) =>
    pms(
      ctx,
      server,
      `List items in collection ${ratingKey}`,
      `/library/collections/${encodeURIComponent(ratingKey)}/children`,
      Listing,
    ).pipe(Effect.map(listingItems)),

  /**
   * The collection that holds `items`, with its cover and art. Only the library it is in lists
   * those, which its titles name.
   */
  collectionOf: (
    ctx: PlexContext,
    server: VerifiedServer,
    ratingKey: string,
    items: readonly MediaItem[],
  ) => {
    const section = items.find((item) => item.librarySectionID !== undefined)?.librarySectionID;
    return section === undefined
      ? Effect.succeed(undefined)
      : Library.collections(ctx, server, String(section)).pipe(
          Effect.map((all) => all.find((collection) => collection.ratingKey === ratingKey)),
        );
  },

  /**
   * Global search across every library on the server, grouped by what the results are. Plex leaves
   * collections out unless asked for them.
   */
  search: (ctx: PlexContext, server: VerifiedServer, text: string) =>
    pms(
      ctx,
      server,
      `Search for "${text}"`,
      `/hubs/search?${query({ query: text, limit: 12, includeCollections: 1 })}`,
      Hubs,
    ).pipe(
      Effect.map((r): SearchResults => ({
        groups: Library.groupSearch(hubItems(r)),
        people: hubPeople(r),
      })),
    ),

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
      timelinePath(report),
    ),

  /**
   * The last timeline report while the page is torn down (tab close, reload, navigation away).
   * `fetch` is called synchronously with `keepalive` so the request outlives the page, and the
   * token and client headers travel as query parameters so it is a simple request: an unloading
   * page cannot wait for a CORS preflight. Nobody may be left to read the outcome.
   */
  timelineOnExit: (
    ctx: PlexContext,
    server: VerifiedServer,
    report: TimelineReport,
  ): Result.Result<
    Promise<Result.Result<void, NetworkError | HttpStatusError>>,
    UnsafeServerPath
  > => {
    const op = `Report ${report.state} on page exit for ${report.ratingKey}`;
    const path = timelinePath(report);
    const resolved = ServerPath.resolve(server.uri, path);
    if (Result.isFailure(resolved))
      return Result.fail(
        new UnsafeServerPath({
          key: path,
          message: "Progress since the last report was not saved.",
          detail: `${op}: ${resolved.failure}`,
        }),
      );
    const url = resolved.success;
    for (const [name, value] of Object.entries(ClientIdentity.headers(ctx.identity)))
      url.searchParams.set(name, value);
    url.searchParams.set("X-Plex-Token", server.accessToken);
    return Result.succeed(
      fetch(url, { method: "GET", keepalive: true, credentials: "omit" }).then(
        (response): Result.Result<void, NetworkError | HttpStatusError> =>
          response.ok
            ? Result.void
            : Result.fail(RequestFailure.refused(op, url, response.status, "")),
        (cause: unknown) => Result.fail(RequestFailure.unreachable(op, url, cause)),
      ),
    );
  },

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

  /**
   * Live TV channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint.
   * Shared/non-admin accounts receive HTTP 403 on `/livetv/dvrs` when Live TV is not granted;
   * treat 403/404 as no channels rather than surfacing a raw error banner on Home.
   */
  channels: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List DVRs", "/livetv/dvrs", Dvrs).pipe(
      Effect.catchTag("HttpStatusError", (err) =>
        err.status === 403 || err.status === 404
          ? Effect.succeed({ MediaContainer: { Dvr: [] } })
          : Effect.fail(err),
      ),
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
              (c.MediaContainer.Channel ?? []).map((raw) => normalizeChannel(raw, dvr)),
            ),
          ),
        ),
      ),
      Effect.map((lists) => lists.flat()),
    ),

  /**
   * What a channel is airing now, as a playable live item. Reads the DVR guide grid first and
   * the guide's "On Now" hub second; a 404 or empty answer from either is treated as no data.
   * Fails with `LiveTvUnavailable` when nothing on air has a stream (no tuner, no guide data).
   */
  liveStream: (
    ctx: PlexContext,
    server: VerifiedServer,
    channel: Channel,
    options: { readonly id?: string } = {},
  ): Effect.Effect<
    LiveStream,
    LiveTvUnavailable | UnsafeServerPath | NetworkError | HttpStatusError | DecodeError
  > => {
    const now = Math.floor(Date.now() / 1000);
    const unavailable = (why: string, detail?: string) =>
      new LiveTvUnavailable({
        channelId: channel.id,
        message: why,
        ...(detail === undefined ? {} : { detail }),
      });
    const playable = (key: string, part: string, program: string | undefined): MediaItem => ({
      ratingKey: channel.id,
      key,
      type: "channel",
      title: program === undefined ? channel.title : `${channel.title} · ${program}`,
      ...(channel.thumb !== undefined ? { thumb: channel.thumb } : {}),
      Media: [{ container: "m3u8", Part: [{ key: part, container: "m3u8" }] }],
    });
    // A server hands out a live session for the channel. One without a tuner may list a stream.
    if (channel.tuning !== undefined) {
      const { dvrKey, channelIdentifier } = channel.tuning;
      const op = `Tune ${channel.title}`;
      const id = options.id ?? crypto.randomUUID();
      const path = `/livetv/dvrs/${encodeURIComponent(dvrKey)}/channels/${encodeURIComponent(channelIdentifier)}/tune`;
      return resolve(server, op, path).pipe(
        Effect.flatMap((url) =>
          requestJson(op, url, Tuned, {
            identity: ctx.identity,
            token: server.accessToken,
            method: "POST",
            timeoutMs: tuneTimeoutMs,
            headers: { "X-Plex-Session-Identifier": id },
          }),
        ),
        // A disk waking up can outlast one request. Plex hands the same browser the same session,
        // so asking again takes no second tuner.
        Effect.retry({ times: 1, while: isTransient }),
        Effect.flatMap((response) =>
          Effect.gen(function* () {
            const tuned = tunedSession(response);
            if (tuned === undefined)
              return yield* unavailable(
                // Plex words this one for viewers itself.
                response.MediaContainer.message === undefined
                  ? "Every tuner may be busy. Try again later, or check the DVR in the server's Plex settings."
                  : `${server.name} says: ${response.MediaContainer.message}`,
                `${op}: no stream`,
              );
            return {
              item: playable(tuned.key, tuned.part, tuned.title),
              tuned: { id, key: tuned.key, ratingKey: tuned.ratingKey ?? channel.id },
            };
          }),
        ),
      );
    }
    if (channel.epgIdentifier === undefined)
      return Effect.fail(
        unavailable("The server has no tuner for it. Check the DVR in the server's Plex settings."),
      );
    if (!epgIdentifierPattern.test(channel.epgIdentifier))
      return Effect.fail(
        unavailable(
          "Its guide is one that Multiplex does not understand. Set up the DVR guide again in the server's Plex settings.",
          `Unexpected guide identifier "${channel.epgIdentifier}"`,
        ),
      );
    // Built as a literal path so `tv.plex.providers.epg.xmltv:73` keeps its colon (never `%3A`).
    const base = `/${channel.epgIdentifier}`;
    const params = new URLSearchParams({ type: "1" });
    if (channel.gridKey !== undefined) params.set("channelGridKey", channel.gridKey);
    params.set("beginsAt<", String(now));
    params.set("endsAt>", String(now));
    const grid = pms(
      ctx,
      server,
      `Load the guide for ${channel.title}`,
      `${base}/grid?${params}`,
      Grid,
    ).pipe(
      Effect.map((r): readonly GridProgram[] => r.MediaContainer.Metadata ?? []),
      Effect.catchTag("HttpStatusError", noGuideOn404),
    );
    const onNow = pms(
      ctx,
      server,
      `Load what is on now for ${channel.title}`,
      `${base}/hubs/onnow/all`,
      OnNow,
    ).pipe(
      Effect.map((r): readonly GridProgram[] => [
        ...(r.MediaContainer.Hub ?? []).flatMap((hub) => hub.Metadata ?? []),
        ...(r.MediaContainer.Metadata ?? []),
      ]),
      Effect.catchTag("HttpStatusError", noGuideOn404),
    );
    return grid.pipe(
      Effect.flatMap((programs) => {
        const fromGrid = airingOn(programs, channel, now);
        return fromGrid.length > 0
          ? Effect.succeed(fromGrid)
          : onNow.pipe(Effect.map((more) => airingOn(more, channel, now)));
      }),
      Effect.flatMap((airing) => {
        const [first] = airing;
        if (!first)
          return Effect.fail(
            unavailable(
              "Nothing on it can be played right now. Every tuner may be busy, or the guide has no program for this hour. Try again later.",
            ),
          );
        return Effect.succeed({
          item: playable(first.part.key, first.part.key, first.program.title),
        });
      }),
    );
  },

  /** Whether the item is a single file the viewer can save: a leaf with a media part. */
  canDownload: (item: MediaItem) =>
    leafTypes.has(item.type) && item.Media?.[0]?.Part[0] !== undefined,

  /**
   * The original file on the verified server, as an attachment (`download=1`). The part key is
   * resolved against the server origin, so a hostile key can never carry the token elsewhere.
   * The URL itself holds no token: {@link Library.download} sends it as a header.
   */
  downloadUrl: (server: VerifiedServer, item: MediaItem): Result.Result<string, string> => {
    const part = item.Media?.[0]?.Part[0];
    if (!Library.canDownload(item) || !part)
      return Result.fail(`"${item.title}" has no single file to download`);
    return Result.map(ServerPath.resolve(server.uri, part.key), (url) => {
      url.searchParams.set("download", "1");
      return url.href;
    });
  },

  /**
   * The original file as a Blob, fetched with the server token in a header so it never lands in
   * a link, the address bar or browser history. `filename` is the part's own file name.
   */
  download: (ctx: PlexContext, server: VerifiedServer, item: MediaItem) => {
    const op = `Download ${item.title}`;
    return Effect.fromResult(Library.downloadUrl(server, item)).pipe(
      Effect.mapError(
        (why) =>
          new UnsafeServerPath({
            key: item.key,
            message: `${item.title} is not a file that can be downloaded.`,
            detail: `${op}: ${why}`,
          }),
      ),
      Effect.flatMap((href) => {
        const url = new URL(href);
        // Part keys all end in `file.mkv`; the path on the server has the file's own name.
        const path = item.Media?.[0]?.Part[0]?.file ?? decodeURIComponent(url.pathname);
        const name = path.split(/[/\\]/).at(-1) || item.title;
        // A whole film can take a long time; only a stalled connection should give up.
        return requestBlob(op, url, {
          identity: ctx.identity,
          token: server.accessToken,
          timeoutMs: downloadTimeoutMs,
        }).pipe(Effect.map((blob) => ({ blob, filename: name })));
      }),
    );
  },

  /**
   * Artwork from {@link Library.imageUrl}, fetched with the server token in a header. Only URLs
   * on the verified server's origin are fetched, so the token never goes anywhere else.
   */
  /** An item's metadata as the server's own XML, to read or attach to a bug report. */
  xml: (ctx: PlexContext, server: VerifiedServer, ratingKey: string) => {
    const op = "Load Plex XML";
    const path = `/library/metadata/${encodeURIComponent(ratingKey)}?${query({ includeChapters: 1, includeMarkers: 1 })}`;
    return resolve(server, op, path).pipe(
      Effect.flatMap((url) =>
        requestText(op, url, {
          identity: ctx.identity,
          token: server.accessToken,
          accept: "application/xml",
        }),
      ),
    );
  },

  image: (
    ctx: PlexContext,
    server: VerifiedServer,
    href: string,
  ): Effect.Effect<Blob, RequestError | UnsafeServerPath> => {
    const op = "Load artwork";
    const url = URL.canParse(href) ? new URL(href) : undefined;
    if (url === undefined || url.origin !== new URL(server.uri).origin)
      return Effect.fail(
        new UnsafeServerPath({
          key: href,
          message: "This picture could not be loaded.",
          detail: `${op}: it is not on ${server.name}, so the server token was not sent.`,
        }),
      );
    return requestBlob(op, url, { identity: ctx.identity, token: server.accessToken });
  },

  isPlayable: (item: MediaItem) =>
    playableTypes.has(item.type) && item.Media?.[0]?.Part[0] !== undefined,

  /** Items whose watch progress the server tracks. */
  tracksProgress: (item: MediaItem) => leafTypes.has(item.type),

  /** Fully watched: a played leaf with no resume point, or a container with every leaf played. */
  isWatched: (item: MediaItem) => {
    if (leafTypes.has(item.type)) return (item.viewCount ?? 0) > 0 && Library.resumeMs(item) === 0;
    return (
      item.leafCount !== undefined &&
      item.leafCount > 0 &&
      (item.viewedLeafCount ?? 0) >= item.leafCount
    );
  },

  /** Any recorded watch state (in progress or watched), so "Mark Unwatched" applies. */
  hasWatchProgress: (item: MediaItem) => {
    if (leafTypes.has(item.type)) return (item.viewCount ?? 0) > 0 || Library.resumeMs(item) > 0;
    return (item.viewedLeafCount ?? 0) > 0;
  },

  /** Whether "Mark Watched" applies: leaves and the containers that hold them. */
  canMarkWatched: (item: MediaItem) =>
    leafTypes.has(item.type) || ["show", "season", "album", "artist"].includes(item.type),

  /** The one mark a menu offers: a title begun but not finished is still to be watched. */
  markOffered: (item: MediaItem): "Watched" | "Unwatched" | undefined =>
    !Library.canMarkWatched(item) ? undefined : Library.isWatched(item) ? "Unwatched" : "Watched",

  isShortSong: (item: MediaItem) => item.type === "track" && (item.duration ?? 0) < longSongMs,

  /** Where Play goes on from, or 0. A song starts over; a spoken book is where it was left. */
  resumeMs: (item: MediaItem) => (Library.isShortSong(item) ? 0 : (item.viewOffset ?? 0)),

  /** Watched fraction for a progress bar, if the item is partly played. */
  progress: (item: MediaItem) => {
    const resumeMs = Library.resumeMs(item);
    return resumeMs > 0 && item.duration ? Math.min(1, resumeMs / item.duration) : undefined;
  },

  /** `S1 · E2`, when the item is an episode with both indexes. */
  episodeCode: (item: MediaItem) =>
    item.type === "episode" && item.parentIndex !== undefined && item.index !== undefined
      ? Format.episodeCode(item.parentIndex, item.index)
      : undefined,

  /**
   * Server-relative image transcode; works for posters, stills, album art and photos. It holds no
   * token: load it through {@link Library.image}, which sends the token as a header.
   */
  imageUrl: (server: VerifiedServer, path: string, width: number, height: number) => {
    const url = new URL("/photo/:/transcode", server.uri);
    url.searchParams.set("width", String(Math.round(width)));
    url.searchParams.set("height", String(Math.round(height)));
    url.searchParams.set("minSize", "1");
    url.searchParams.set("upscale", "1");
    url.searchParams.set("url", path);
    return url.href;
  },

  /** A photo large enough for the whole window, or `undefined` when the server names no file. */
  photoUrl: (
    server: VerifiedServer,
    photo: MediaItem,
    size: { readonly width: number; readonly height: number },
  ) => {
    const key = photo.Media?.[0]?.Part[0]?.key;
    return key === undefined ? undefined : Library.imageUrl(server, key, size.width, size.height);
  },
} as const;
