import { Effect } from "effect";
import type { Marker, MediaItem, Stream } from "./library";

const present = (value: string | undefined) =>
  value !== undefined && value.trim() !== "" ? value.trim() : undefined;

const mentions = (label: string, word: string) => label.toLowerCase().includes(word.toLowerCase());

/** Facts that tell two same-language tracks apart, in the order a viewer cares about them. */
function distinctions(stream: Stream, label: string): readonly string[] {
  const title = present(stream.title);
  return [
    ...(title !== undefined && !mentions(label, title) ? [title] : []),
    ...(stream.forced === true && !mentions(label, "forced") ? ["Forced"] : []),
    ...(stream.hearingImpaired === true && !mentions(label, "sdh") ? ["SDH"] : []),
    ...(stream.key !== undefined && !mentions(label, "external") ? ["External"] : []),
    ...(stream.codec !== undefined && !mentions(label, stream.codec)
      ? [stream.codec.toUpperCase()]
      : []),
  ];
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
  /** The track Plex will play: the selected one, else the default, else the first. */
  current: (streams: readonly Stream[]) =>
    streams.find((s) => s.selected === true) ?? streams.find((s) => s.default === true),
  /** The subtitle Plex has selected for the part; subtitles are off when none is. */
  selectedSubtitle: (item: MediaItem) => Streams.subtitles(item).find((s) => s.selected === true),
  /** Plex's richest name first: `extendedDisplayTitle`, then `displayTitle`, then the language. */
  label: (stream: Stream) =>
    present(stream.extendedDisplayTitle) ??
    present(stream.displayTitle) ??
    present(stream.language) ??
    present(stream.title) ??
    `Track ${stream.id}`,
  /**
   * Picker labels that never repeat: tracks sharing a label (two "Chinese (SRT)" files, say) gain
   * their title, Forced, SDH, External or codec, and finally a position if still identical.
   */
  choices: (streams: readonly Stream[]): readonly StreamChoice[] => {
    const base = streams.map((stream) => Streams.label(stream));
    const refined = streams.map((stream, i) => {
      const label = base[i] ?? Streams.label(stream);
      if (count(label, base) < 2) return label;
      const extra = distinctions(stream, label);
      return extra.length > 0 ? `${label} · ${extra.join(" · ")}` : label;
    });
    return streams.map((stream, i) => {
      const label = refined[i] ?? Streams.label(stream);
      if (count(label, refined) < 2) return { stream, label };
      const position = count(label, refined.slice(0, i + 1));
      return { stream, label: `${label} #${position}` };
    });
  },
} as const;

export type SkipKind = "intro" | "credits";
export type SkipMarker = {
  readonly kind: SkipKind;
  readonly startMs: number;
  readonly endMs: number;
};

const isSkipKind = (type: string): type is SkipKind => type === "intro" || type === "credits";

export const Markers = {
  /** Intro and credits markers with a positive span; other marker types are ignored. */
  of: (item: MediaItem): readonly SkipMarker[] =>
    (item.Marker ?? []).flatMap((marker: Marker) =>
      isSkipKind(marker.type) && marker.endTimeOffset > marker.startTimeOffset
        ? [{ kind: marker.type, startMs: marker.startTimeOffset, endMs: marker.endTimeOffset }]
        : [],
    ),
  /** The marker the playhead is inside, if any. */
  at: (markers: readonly SkipMarker[], positionMs: number) =>
    markers.find((m) => m.startMs <= positionMs && positionMs < m.endMs),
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
