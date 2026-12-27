export const thumb = "/fixtures/still.png";
/** An item's own artwork path, shaped as Plex sends it, so every title draws different art. */
export const artworkOf = (kind: "metadata" | "collections", id: string) =>
  `/library/${kind}/${id}/thumb/1700000000`;
/** A title's name as artwork on a clear background. */
export const logoOf = (id: string) => `/library/metadata/${id}/clearLogo/1700000000`;
export const transcode = "/video/:/transcode/universal/start.m3u8";
const videoStreams = () => [
  {
    id: 1,
    streamType: 1,
    codec: "h264",
    width: 1920,
    height: 1080,
    displayTitle: "1080p (H.264)",
    selected: true,
  },
  {
    id: 2,
    streamType: 2,
    codec: "ac3",
    channels: 6,
    language: "English",
    languageCode: "eng",
    displayTitle: "English (AC3 5.1)",
    selected: true,
  },
  {
    id: 3,
    streamType: 2,
    codec: "aac",
    channels: 2,
    language: "Japanese",
    languageCode: "jpn",
    displayTitle: "Japanese (AAC Stereo)",
    selected: false,
  },
  {
    id: 4,
    streamType: 3,
    codec: "srt",
    language: "English",
    languageCode: "eng",
    displayTitle: "English (SRT)",
    selected: false,
    forced: false,
  },
  {
    id: 5,
    streamType: 3,
    codec: "srt",
    language: "English",
    languageCode: "eng",
    displayTitle: "English Forced (SRT)",
    selected: false,
    forced: true,
  },
];
export const markers = [
  { type: "intro", startTimeOffset: 5000, endTimeOffset: 45000 },
  { type: "credits", startTimeOffset: 100000, endTimeOffset: 120000 },
];
/** Movies have four, one without a name of its own, as files often do. */
export const chaptersOf = (id: string) =>
  ["Opening", "The Signal", "", "Credits"].map((tag, i) => ({
    index: i + 1,
    ...(tag === "" ? {} : { tag }),
    startTimeOffset: i * 30_000,
    endTimeOffset: (i + 1) * 30_000,
    thumb: `/library/media/${id}/chapterImages/${i + 1}`,
  }));
export const channel = {
  ...playable("301", "channel", "Multiplex TV", "/livetv/301/live.m3u8", "m3u8", 0),
  stream: "/livetv/301/live.ts",
  id: "301",
  gridKey: "301",
  vcn: "1",
  callSign: "MPX",
};
export const sections = [
  ["1", "movie", "Movies"],
  ["2", "show", "TV Shows"],
  ["3", "livetv", "Live TV"],
  ["4", "artist", "Music"],
  ["5", "photo", "Photos"],
].map(([key, type, title]) => ({
  key,
  type,
  title,
  uuid: `section-${key}`,
  scanner: "Multiplex",
  agent: "multiplex",
  allowSync: true,
}));
export function item(id: string, type: string, title: string, parentRatingKey?: string) {
  return {
    ratingKey: id,
    key: `/library/metadata/${id}`,
    guid: `plex://${type}/${id}`,
    type,
    title,
    thumb: artworkOf("metadata", id),
    addedAt: 1700000000,
    ...(parentRatingKey ? { parentRatingKey } : {}),
  };
}
function playable(
  id: string,
  type: string,
  title: string,
  key: string,
  container: string,
  duration: number,
  parent?: string,
) {
  return {
    ...item(id, type, title, parent),
    duration,
    Media: [
      {
        id: Number(id),
        duration,
        container,
        Part: [
          {
            id: Number(id),
            key,
            container,
            duration,
            ...(type === "movie" || type === "episode" ? { Stream: videoStreams() } : {}),
          },
        ],
      },
    ],
  };
}
function episode(id: string, season: string, parentIndex: number, index: number) {
  return {
    ...playable(
      id,
      "episode",
      `Orbit ${(parentIndex - 1) * 2 + index}`,
      transcode + `?path=/library/metadata/${id}`,
      "m3u8",
      120000,
      season,
    ),
    grandparentRatingKey: "201",
    grandparentTitle: "Orbital",
    grandparentThumb: artworkOf("metadata", "201"),
    grandparentArt: artworkOf("metadata", "201"),
    parentIndex,
    index,
  };
}
function movie(id: string, title: string, year: number, rating: number, addedAt: number) {
  return {
    ...playable(id, "movie", title, transcode + "?path=/library/metadata/" + id, "m3u8", 120000),
    year,
    rating,
    addedAt,
  };
}
const items = [
  movie("101", "First Light", 2024, 7.9, 1750000000),
  movie("102", "Afterglow", 2025, 8.3, 1740000000),
  item("201", "show", "Orbital"),
  { ...item("202", "season", "Season 1", "201"), index: 1 },
  episode("203", "202", 1, 1),
  episode("204", "202", 1, 2),
  { ...item("205", "season", "Season 2", "201"), index: 2 },
  episode("206", "205", 2, 1),
  episode("207", "205", 2, 2),
  channel,
  item("401", "artist", "The Oscillators"),
  item("402", "album", "Signals", "401"),
  playable("403", "track", "Third Harmonic", "/fixtures/tone.mp3", "mp3", 3000, "402"),
  item("501", "photoalbum", "Test Images"),
  playable("502", "photo", "Test Pattern", thumb, "png", 0, "501"),
  playable("503", "photo", "Aperture", "/fixtures/photo.svg", "svg", 0, "501"),
] as const;

export type EmulateFixture = "default" | "stress";

function showEpisode(
  id: string,
  season: string,
  showId: string,
  showTitle: string,
  title: string,
  parentIndex: number,
  index: number,
  addedAt = 1700000000,
) {
  return {
    ...playable(
      id,
      "episode",
      title,
      transcode + `?path=/library/metadata/${id}`,
      "m3u8",
      2700000,
      season,
    ),
    grandparentRatingKey: showId,
    grandparentTitle: showTitle,
    grandparentThumb: artworkOf("metadata", showId),
    grandparentArt: artworkOf("metadata", showId),
    parentIndex,
    index,
    addedAt,
  };
}

const stressItems = [
  ...items,
  movie("103", "X", 1999, 6.4, 1755000000),
  movie(
    "104",
    "The Extremely Long Unbroken Subtitle And Cinema Title That Stress Tests Truncation Across Cards Headers And Players",
    2026,
    9.1,
    1760000000,
  ),
  movie("105", "Solstice", 2023, 8.7, 1730000000),
  movie("106", "Neon Rain: Director's Cut (4K HDR Remaster)", 2021, 8.0, 1725000000),
  movie("107", "A Quiet Afternoon", 2019, 7.2, 1720000000),
  movie("108", "The Last Cartographer of the Northern Sea", 2022, 8.5, 1715000000),
  movie("109", "Zero", 2018, 7.5, 1710000000),
  movie("110", "Drift", 2020, 7.8, 1705000000),
  {
    ...item("210", "show", "Chronicles of the Intergalactic Orbital Cartography Collective"),
    year: 2025,
    addedAt: 1758000000,
  },
  { ...item("211", "season", "Season 1", "210"), index: 1, addedAt: 1758000000 },
  showEpisode(
    "212",
    "211",
    "210",
    "Chronicles of the Intergalactic Orbital Cartography Collective",
    "A",
    1,
    1,
    1758000000,
  ),
  showEpisode(
    "213",
    "211",
    "210",
    "Chronicles of the Intergalactic Orbital Cartography Collective",
    "The Episode Where Long Titles And Metadata Stress Horizontal Padding And Ellipsis Handling",
    1,
    2,
    1759000000,
  ),
] as const;

export function catalogFor(fixture: EmulateFixture = "default") {
  return fixture === "stress" ? stressItems : items;
}
