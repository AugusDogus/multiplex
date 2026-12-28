import { Schema as S } from "effect";
import type { VerifiedServer } from "./discovery";
import languages from "./languages.json";
import type { MediaItem, Stream } from "./library";
import { Quality } from "./playback";
import { Streams } from "./streams";

const SubtitleMode = S.Literals(["plex", "always", "foreign", "never"]);
export type SubtitleMode = typeof SubtitleMode.Type;

/**
 * What the viewer wants titles to start with on this device. A `null` language is "Set by Plex": what
 * the server marks as selected for the title. Never sent to Plex.
 */
export const PlaybackPreferences = S.Struct({
  qualityAtHome: S.String,
  qualityAway: S.String,
  /** A tag from `languages.json`. */
  audioLanguage: S.NullOr(S.String),
  subtitleLanguage: S.NullOr(S.String),
  showSubtitles: SubtitleMode,
});
export type PlaybackPreferences = typeof PlaybackPreferences.Type;

type Tracks = { readonly audio: Stream | undefined; readonly subtitle: Stream | undefined };

const standard: PlaybackPreferences = {
  qualityAtHome: Quality.id(Quality.original),
  qualityAway: Quality.id(Quality.original),
  audioLanguage: null,
  subtitleLanguage: null,
  showSubtitles: "plex",
};

/** The language of any code for it: `ger`, `deu`, `de` or `de-AT`. */
function tagOfCode(value: string): string | undefined {
  const code = value.toLowerCase().split(/[-_]/)[0];
  return languages.find(({ tag, codes }) => tag === code || codes.some((known) => known === code))
    ?.tag;
}

const tagOf = (stream: Stream): string | undefined =>
  (stream.languageCode === undefined ? undefined : tagOfCode(stream.languageCode)) ??
  languages.find(({ name }) => name.toLowerCase() === stream.language?.toLowerCase())?.tag;

const isCommentary = (stream: Stream) =>
  /commentary/i.test(`${Streams.label(stream)} ${stream.title ?? ""}`);

/** The selected track if it is in `language`, else a plain one before SDH, forced or commentary. */
function pick(
  streams: readonly Stream[],
  language: string | null | undefined,
  selected: Stream | undefined,
): Stream | undefined {
  if (language === null || language === undefined) return undefined;
  const rank = (track: Stream) =>
    track === selected
      ? 0
      : track.forced === true || isCommentary(track)
        ? 3
        : track.hearingImpaired === true
          ? 2
          : 1;
  return streams
    .filter((track) => tagOf(track) === language)
    .toSorted((a, b) => rank(a) - rank(b))[0];
}

/**
 * The tracks a title starts with. Where it has none in a preferred language, Plex's choice stays.
 * Audio is foreign when it is not in the preferred language, or without one in the device's.
 *
 * The other apps decide the same way. `spec/conformance/playback-preferences.vectors.json` holds
 * the cases.
 */
function tracks(
  item: MediaItem,
  preferences: PlaybackPreferences,
  /** The language of the device, as a tag of `languages.json`, when it is one of them. */
  device: string | undefined,
): Tracks {
  const { audioLanguage, subtitleLanguage, showSubtitles } = preferences;
  const plexAudio = Streams.currentAudio(item);
  const audio = pick(Streams.audio(item), audioLanguage, plexAudio) ?? plexAudio;

  const subtitles = Streams.subtitles(item);
  const plexSubtitle = Streams.selectedSubtitle(item);
  const wanted = pick(subtitles, subtitleLanguage, plexSubtitle);
  const any = () =>
    wanted ??
    plexSubtitle ??
    pick(subtitles, device, undefined) ??
    subtitles.find((track) => track.default === true) ??
    subtitles.find((track) => track.forced !== true);

  switch (showSubtitles) {
    case "plex":
      return { audio, subtitle: plexSubtitle && (wanted ?? plexSubtitle) };
    case "never":
      return { audio, subtitle: undefined };
    case "always":
      return { audio, subtitle: any() };
    case "foreign": {
      const heard = audio === undefined ? undefined : tagOf(audio);
      const own = audioLanguage ?? device;
      const foreign = heard !== undefined && own !== undefined && heard !== own;
      // Forced subtitles translate only what is foreign in the film.
      const forced = plexSubtitle?.forced === true ? plexSubtitle : undefined;
      return { audio, subtitle: foreign ? any() : forced };
    }
  }
}

export const Preferences = {
  standard,
  languages,
  tagOfCode,
  tracks,

  /** The ceiling for a title from this server. Home is where its connection is local. */
  quality: (preferences: PlaybackPreferences, server: Pick<VerifiedServer, "local">) => {
    const id = server.local ? preferences.qualityAtHome : preferences.qualityAway;
    return Quality.presets.find((preset) => Quality.id(preset) === id) ?? Quality.original;
  },

  /** `item` with the preferred tracks selected, or itself when they are the ones Plex selected. */
  select: (
    item: MediaItem,
    preferences: PlaybackPreferences,
    device: string | undefined,
  ): MediaItem => {
    const { audio, subtitle } = tracks(item, preferences, device);
    return audio?.id === Streams.currentAudio(item)?.id &&
      subtitle?.id === Streams.selectedSubtitle(item)?.id
      ? item
      : Streams.withSelection(item, {
          audioId: String(audio?.id ?? ""),
          subtitleId: String(subtitle?.id ?? "off"),
        });
  },
} as const;
