import { Format } from "./format";
import type { MediaItem } from "./library";

const typeLabels: Record<string, string> = {
  movie: "Movie",
  show: "TV Show",
  season: "Season",
  episode: "Episode",
  artist: "Artist",
  album: "Album",
  track: "Track",
  photo: "Photo",
  photoalbum: "Photo Album",
  clip: "Video",
  collection: "Collection",
};

const codecs: Record<string, string> = { h264: "H.264", hevc: "HEVC", mpeg2video: "MPEG-2" };

const present = (values: readonly (string | undefined)[]) =>
  values.filter((value): value is string => value !== undefined && value !== "");

/** What an item's page says about it, worded as v1 did. */
export const Facts = {
  /** What a video is when nothing is taken away: `Original (10.2 Mbps, 1080p HD)`. */
  originalQuality: (item: MediaItem): string => {
    const media = item.Media?.[0];
    const { bitrate, height, videoResolution } = media ?? {};
    // A wide film has fewer lines than the kind of picture it is.
    const resolution = videoResolution ?? (height === undefined ? "" : String(height));
    const lines = Number(resolution);
    const details = [
      bitrate === undefined || bitrate <= 0
        ? undefined
        : bitrate >= 1000
          ? `${(bitrate / 1000).toFixed(1)} Mbps`
          : `${bitrate} kbps`,
      resolution === ""
        ? undefined
        : Number.isNaN(lines)
          ? resolution.toUpperCase()
          : `${lines}p${lines >= 720 ? " HD" : ""}`,
    ].filter((detail) => detail !== undefined);
    return details.length === 0 ? "Original" : `Original (${details.join(", ")})`;
  },

  typeLabel: (type: string) => typeLabels[type] ?? type,

  /** Episodes and seasons are headed by their show, with their own title under it. */
  titles: (item: MediaItem): { readonly title: string; readonly subtitle: string | undefined } => {
    const show =
      item.type === "episode"
        ? item.grandparentTitle
        : item.type === "season"
          ? item.parentTitle
          : undefined;
    return show === undefined
      ? { title: item.title, subtitle: item.tagline }
      : { title: show, subtitle: item.title };
  },

  /** One line that also tells an episode or season apart from its show. */
  name: (item: MediaItem): string => {
    const { title, subtitle } = Facts.titles(item);
    return title === item.title || subtitle === undefined ? title : `${title}: ${subtitle}`;
  },

  summary: (item: MediaItem): readonly string[] => {
    const year = item.year === undefined ? undefined : String(item.year);
    const episodes = item.leafCount ? Format.episodeCount(item.leafCount) : undefined;
    switch (item.type) {
      case "show":
        return present([
          year,
          item.childCount ? Format.seasonCount(item.childCount) : undefined,
          episodes,
          item.contentRating,
        ]);
      case "season":
        return present([episodes]);
      default:
        return present([
          year,
          item.duration ? Format.duration(item.duration) : undefined,
          item.contentRating,
        ]);
    }
  },

  directors: (item: MediaItem) => {
    const names = item.Director?.map((director) => director.tag) ?? [];
    return names.length === 0 ? undefined : names.join(", ");
  },

  /** The first three genres, saying when there are more. */
  genres: (genres: readonly string[]) =>
    `${genres.slice(0, 3).join(", ")}${genres.length > 3 ? ", and more" : ""}`,

  /** Plex rates out of ten; shown as a percentage. */
  rating: (item: MediaItem) => {
    const rating = item.audienceRating ?? item.rating;
    if (!rating) return undefined;
    return `${Math.round(rating <= 10 ? rating * 10 : rating)}%`;
  },

  /** `Episode 2 • 45m`. */
  episodeLine: (item: MediaItem) =>
    present([
      item.index === undefined ? undefined : `Episode ${item.index}`,
      item.duration ? Format.duration(item.duration) : undefined,
    ]).join(" • "),

  /** The picture, sound and subtitles this item plays with by default. */
  technical: (item: MediaItem): readonly { readonly label: string; readonly value: string }[] => {
    const media = item.Media?.[0];
    const streams = media?.Part[0]?.Stream ?? [];
    const pick = (type: number) => {
      const ofType = streams.filter((stream) => stream.streamType === type);
      return (
        ofType.find((stream) => stream.selected) ??
        ofType.find((stream) => stream.default) ??
        ofType[0]
      );
    };
    const codec = pick(1)?.codec ?? media?.videoCodec;
    const resolution =
      media?.videoResolution === undefined
        ? undefined
        : /^\d+$/.test(media.videoResolution)
          ? `${media.videoResolution}p`
          : media.videoResolution.toUpperCase();
    const video = present([
      resolution,
      codec === undefined
        ? undefined
        : resolution === undefined
          ? (codecs[codec] ?? codec.toUpperCase())
          : `(${codecs[codec] ?? codec.toUpperCase()})`,
    ]).join(" ");
    const audio = pick(2);
    const subtitles = pick(3);
    return [
      { label: "Video", value: video },
      { label: "Audio", value: audio?.extendedDisplayTitle ?? audio?.displayTitle ?? "" },
      {
        label: "Subtitles",
        value: subtitles?.extendedDisplayTitle ?? subtitles?.displayTitle ?? "",
      },
    ].filter((row) => row.value !== "");
  },
} as const;
