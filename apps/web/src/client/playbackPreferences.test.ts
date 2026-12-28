import { expect, test } from "bun:test";
import { Schema as S } from "effect";
import vectors from "../../../../spec/conformance/playback-preferences.vectors.json";
import { MediaItem } from "./library";
import { Preferences, PlaybackPreferences } from "./playbackPreferences";

const titled = (streams: unknown) =>
  S.decodeUnknownSync(MediaItem)({
    ratingKey: "1",
    key: "/library/metadata/1",
    type: "movie",
    title: "Film",
    Media: [{ Part: [{ id: 1, key: "/library/parts/1/file.mkv", Stream: streams }] }],
  });

for (const { name, device, preferences, streams, expect: expected } of vectors.cases)
  test(name, () => {
    const wanted = S.decodeUnknownSync(PlaybackPreferences)({
      ...Preferences.standard,
      audioLanguage: preferences.audio,
      subtitleLanguage: preferences.subtitles,
      showSubtitles: preferences.show,
    });
    const { audio, subtitle } = Preferences.tracks(titled(streams), wanted, device ?? undefined);
    expect({ audio: audio?.id ?? null, subtitle: subtitle?.id ?? null }).toEqual(expected);
  });

test("home is where the server's connection is local", () => {
  const preferences = { ...Preferences.standard, qualityAtHome: "1080p", qualityAway: "480p" };
  const id = (local: boolean) => {
    const quality = Preferences.quality(preferences, { local });
    return quality.kind === "Capped" ? quality.id : quality.kind;
  };
  expect([id(true), id(false)]).toEqual(["1080p", "480p"]);
  expect(Preferences.quality(Preferences.standard, { local: true }).kind).toBe("Original");
});

test("a device's language is understood however it is written", () => {
  expect(["en-US", "pt-BR", "nb-NO", "iw", "tlh"].map(Preferences.tagOfCode)).toEqual([
    "en",
    "pt",
    "no",
    "he",
    undefined,
  ]);
});

test("a title whose tracks are already right is not touched", () => {
  const item = titled([{ id: 1, streamType: 2, languageCode: "eng", selected: true }]);
  expect(Preferences.select(item, { ...Preferences.standard, audioLanguage: "en" }, "en")).toBe(
    item,
  );
});
