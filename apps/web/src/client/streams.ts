import type { Marker, MediaItem, Stream } from "./library";

/** Audio and subtitle tracks of an item's first part, as Plex reports them. */
export const Streams = {
  partId: (item: MediaItem) => item.Media?.[0]?.Part[0]?.id,
  all: (item: MediaItem): readonly Stream[] => item.Media?.[0]?.Part[0]?.Stream ?? [],
  audio: (item: MediaItem) => Streams.all(item).filter((s) => s.streamType === 2),
  subtitles: (item: MediaItem) => Streams.all(item).filter((s) => s.streamType === 3),
  /** The track Plex will play: the selected one, else the default, else the first. */
  current: (streams: readonly Stream[]) =>
    streams.find((s) => s.selected === true) ?? streams.find((s) => s.default === true),
  label: (stream: Stream) =>
    stream.extendedDisplayTitle ??
    stream.displayTitle ??
    stream.title ??
    stream.language ??
    `Track ${stream.id}`,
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
