import { Effect } from "effect";
import type { Marker, MediaItem, Stream } from "./library";

const present = (value: string | undefined) =>
  value !== undefined && value.trim() !== "" ? value.trim() : undefined;

const mentions = (label: string, word: string) => label.toLowerCase().includes(word.toLowerCase());

/** Whole-word match, so `ASS` is not found inside `Bass`. */
const hasWord = (label: string, word: string) =>
  label
    .toLowerCase()
    .split(/[^\p{L}\p{N}-]+/u)
    .includes(word.toLowerCase());

/**
 * Viewer-facing names for codec tokens Plex reports raw (`MOV_TEXT`, `HDMV_PGS_SUBTITLE`). An
 * empty name means the token says nothing a viewer needs: MP4 timed text is plain text.
 */
const codecNames: ReadonlyMap<string, string> = new Map([
  ["mov_text", ""],
  ["tx3g", ""],
  ["subrip", "SRT"],
  ["srt", "SRT"],
  ["ass", "ASS"],
  ["ssa", "ASS"],
  ["pgs", "PGS"],
  ["hdmv_pgs_subtitle", "PGS"],
  ["vobsub", "VobSub"],
  ["dvd_subtitle", "VobSub"],
  ["webvtt", "WebVTT"],
  ["vtt", "WebVTT"],
  ["dca", "DTS"],
  ["truehd", "TrueHD"],
  ["opus", "Opus"],
  ["vorbis", "Vorbis"],
]);

/** A codec as a disambiguating tag; plain-text formats read `Text` rather than vanishing. */
const plainText = "Text";
const codecTag = (codec: string) => {
  const name = codecNames.get(codec.toLowerCase());
  return name === undefined ? codec.toUpperCase() : name === "" ? plainText : name;
};

/** Rewrite raw codec tokens in Plex's parenthesised details: `English (MOV_TEXT)` to `English`. */
const readable = (title: string) =>
  title
    .replace(/\s*\(([^)]*)\)/g, (_match, inner: string) => {
      const words = inner
        .split(/\s+/)
        .map((word) => codecNames.get(word.toLowerCase()) ?? word)
        .filter((word) => word !== "");
      return words.length > 0 ? ` (${words.join(" ")})` : "";
    })
    .trim();

/** An audio layout as viewers name it: `Stereo`, `5.1`, `7.1`. */
const layoutNames: ReadonlyMap<number, string> = new Map([
  [1, "Mono"],
  [2, "Stereo"],
  [3, "2.1"],
  [6, "5.1"],
  [7, "6.1"],
  [8, "7.1"],
]);
const layoutTag = (stream: Stream) =>
  stream.streamType !== 2 || stream.channels === undefined || stream.channels < 1
    ? undefined
    : (layoutNames.get(stream.channels) ?? `${stream.channels} ch`);

/** Facts that tell two same-language tracks apart, in the order a viewer cares about them. */
function distinctions(stream: Stream, label: string, peers: readonly Stream[]): readonly string[] {
  const title = present(stream.title);
  const tag = stream.codec === undefined ? undefined : codecTag(stream.codec);
  const layout = layoutTag(stream);
  // A layout only earns a place when a same-named peer has a different one.
  const laidOut =
    layout !== undefined && !mentions(label, layout) && peers.some((p) => layoutTag(p) !== layout);
  // `Text` only earns a place when a same-named peer is in another format.
  const tagged =
    tag !== undefined &&
    !hasWord(label, tag) &&
    (tag !== plainText || peers.some((p) => p.codec === undefined || codecTag(p.codec) !== tag));
  return [
    ...(title !== undefined && !mentions(label, title) ? [title] : []),
    ...(stream.forced === true && !mentions(label, "forced") ? ["Forced"] : []),
    ...(stream.hearingImpaired === true && !mentions(label, "sdh") ? ["SDH"] : []),
    ...(stream.key !== undefined && !mentions(label, "external") ? ["External"] : []),
    ...(tagged ? [tag] : []),
    ...(laidOut ? [layout] : []),
  ];
}

/**
 * The last fact before falling back to a position: of tracks still sharing a label, the one
 * Plex marks as the default says so.
 */
function markDefault(streams: readonly Stream[], labels: readonly string[]): readonly string[] {
  return labels.map((label, i) => {
    const twins = labels.flatMap((l, j) => (j !== i && l === label ? [streams[j]] : []));
    const own = streams[i]?.default === true;
    return twins.length > 0 &&
      own &&
      twins.every((t) => t?.default !== true) &&
      !mentions(label, "default")
      ? `${label} · Default`
      : label;
  });
}

const count = (label: string, labels: readonly string[]) =>
  labels.filter((l) => l === label).length;

export type StreamChoice = { readonly stream: Stream; readonly label: string };

/** Audio and subtitle tracks of an item's first part, as Plex reports them. */
export const Streams = {
  partId: (item: MediaItem) => item.Media?.[0]?.Part[0]?.id,
  all: (item: MediaItem): readonly Stream[] => item.Media?.[0]?.Part[0]?.Stream ?? [],
  audio: (item: MediaItem) => Streams.all(item).filter((s) => s.streamType === 2),
  subtitles: (item: MediaItem) => Streams.all(item).filter((s) => s.streamType === 3),
  video: (item: MediaItem) => Streams.all(item).find((s) => s.streamType === 1),
  /** Whether Plex lists the video as HDR10, HLG or Dolby Vision. */
  isHdr: (video: Stream | undefined) =>
    video?.colorTrc === "smpte2084" || video?.colorTrc === "arib-std-b67",
  /**
   * The audio track Plex plays for the part: the selected one, else the default, else the first.
   * Undefined only when the part has no audio. Subtitles never fall back this way (see
   * `selectedSubtitle`), so this takes the item rather than any stream list.
   */
  currentAudio: (item: MediaItem): Stream | undefined => {
    const audio = Streams.audio(item);
    return (
      audio.find((s) => s.selected === true) ?? audio.find((s) => s.default === true) ?? audio[0]
    );
  },
  /**
   * Whether a browser playing the file directly plays `currentAudio`: a `<video>` element plays
   * the file's first audio track and cannot switch embedded tracks, so a selected or default track
   * past the first is only heard through the transcoder.
   */
  directPlaysCurrentAudio: (item: MediaItem) =>
    Streams.currentAudio(item)?.id === Streams.audio(item)[0]?.id,
  /** The subtitle Plex has selected for the part; subtitles are off when none is. */
  selectedSubtitle: (item: MediaItem) => Streams.subtitles(item).find((s) => s.selected === true),
  /**
   * The item as the server holds it once `selectStreams` saved this pair: exactly the named audio
   * and subtitle streams of the first part are `selected` (`off` selects no subtitle). Other
   * streams, parts and media are untouched. An empty `audioId` (a part with no audio) leaves
   * audio flags as they are. Planning reads these flags, so a re-plan must see the new pair.
   */
  withSelection: (
    item: MediaItem,
    pick: { readonly audioId: string; readonly subtitleId: string },
  ): MediaItem => {
    const [media, ...otherMedia] = item.Media ?? [];
    const [part, ...otherParts] = media?.Part ?? [];
    if (media === undefined || part === undefined || part.Stream === undefined) return item;
    const select = (stream: Stream): Stream => {
      const chosen =
        stream.streamType === 2 && pick.audioId !== ""
          ? pick.audioId
          : stream.streamType === 3
            ? pick.subtitleId
            : undefined;
      return chosen === undefined ? stream : { ...stream, selected: String(stream.id) === chosen };
    };
    return {
      ...item,
      Media: [
        { ...media, Part: [{ ...part, Stream: part.Stream.map(select) }, ...otherParts] },
        ...otherMedia,
      ],
    };
  },
  /**
   * Plex's richest name first: `extendedDisplayTitle`, then `displayTitle`, then the language.
   * Raw codec tokens are rewritten for viewers (`MOV_TEXT` dropped, `SUBRIP` read as `SRT`).
   */
  label: (stream: Stream) => {
    const title = present(stream.extendedDisplayTitle) ?? present(stream.displayTitle);
    const named = title === undefined ? undefined : present(readable(title));
    return named ?? present(stream.language) ?? present(stream.title) ?? `Track ${stream.id}`;
  },
  /**
   * Picker labels that never repeat: tracks sharing a label (two "Chinese (SRT)" files, say) gain
   * their title, Forced, SDH, External, codec or channel layout, then Default, and finally a
   * position only if still identical.
   */
  choices: (streams: readonly Stream[]): readonly StreamChoice[] => {
    const base = streams.map((stream) => Streams.label(stream));
    const distinct = streams.map((stream, i) => {
      const label = base[i] ?? Streams.label(stream);
      if (count(label, base) < 2) return label;
      const extra = distinctions(
        stream,
        label,
        streams.filter((_peer, j) => j !== i && base[j] === label),
      );
      return extra.length > 0 ? `${label} · ${extra.join(" · ")}` : label;
    });
    const refined = markDefault(streams, distinct);
    return streams.map((stream, i) => {
      const label = refined[i] ?? Streams.label(stream);
      if (count(label, refined) < 2) return { stream, label };
      const position = count(label, refined.slice(0, i + 1));
      return { stream, label: `${label} #${position}` };
    });
  },
} as const;

export type SkipKind = "intro" | "credits" | "commercial";
export type SkipMarker = {
  readonly kind: SkipKind;
  readonly startMs: number;
  readonly endMs: number;
};

const isSkipKind = (type: string): type is SkipKind =>
  type === "intro" || type === "credits" || type === "commercial";

export const Markers = {
  /** Intro, credits and commercial markers with a positive span; other marker types are ignored. */
  of: (item: MediaItem): readonly SkipMarker[] =>
    (item.Marker ?? []).flatMap((marker: Marker) =>
      isSkipKind(marker.type) && marker.endTimeOffset > marker.startTimeOffset
        ? [{ kind: marker.type, startMs: marker.startTimeOffset, endMs: marker.endTimeOffset }]
        : [],
    ),
} as const;

/** The episode after `current` within its season, by index. */
export function nextEpisode(episodes: readonly MediaItem[], current: MediaItem) {
  if (current.index === undefined) return undefined;
  const after = current.index;
  return episodes
    .filter((e) => e.type === "episode" && e.index !== undefined && e.index > after)
    .toSorted((a, b) => (a.index ?? 0) - (b.index ?? 0))[0];
}

const byIndex = (a: MediaItem, b: MediaItem) => (a.index ?? 0) - (b.index ?? 0);

/** The season after `seasonIndex` among a show's children, by index. */
function nextSeason(seasons: readonly MediaItem[], seasonIndex: number) {
  return seasons
    .filter((s) => s.type === "season" && s.index !== undefined && s.index > seasonIndex)
    .toSorted(byIndex)[0];
}

/**
 * What plays after an episode: the next one in its season, else the first episode of the next
 * season of the show. `children` lists a metadata item's children (seasons or episodes).
 */
export function resolveUpNext<E>(
  current: MediaItem,
  children: (ratingKey: string) => Effect.Effect<readonly MediaItem[], E>,
): Effect.Effect<MediaItem | undefined, E> {
  return Effect.gen(function* () {
    if (current.type !== "episode" || current.parentRatingKey === undefined) return undefined;
    const inSeason = nextEpisode(yield* children(current.parentRatingKey), current);
    if (inSeason) return inSeason;
    if (current.grandparentRatingKey === undefined || current.parentIndex === undefined)
      return undefined;
    const season = nextSeason(yield* children(current.grandparentRatingKey), current.parentIndex);
    if (!season) return undefined;
    return (yield* children(season.ratingKey))
      .filter((e) => e.type === "episode")
      .toSorted(byIndex)[0];
  });
}
