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
/** A book has one every few minutes. They have no pictures. */
export const bookChapters = (length: number) =>
  Array.from({ length: Math.floor(length / 900_000) }, (_, i) => ({
    index: i + 1,
    tag: `Tide ${i + 1}`,
    startTimeOffset: i * 900_000,
    endTimeOffset: (i + 1) * 900_000,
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
  // Plex names no picture of a library here. Its mosaic is at `/library/sections/:key/composite/:updatedAt`.
  ...(type === "livetv" ? {} : { updatedAt: 1700000000 }),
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
            ...(["movie", "episode", "clip"].includes(type) ? { Stream: videoStreams() } : {}),
          },
        ],
      },
    ],
  };
}
function showSeason(id: string, index: number, showId: string, showTitle: string) {
  return {
    ...item(id, "season", `Season ${index}`, showId),
    parentTitle: showTitle,
    parentThumb: artworkOf("metadata", showId),
    index,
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
    parentTitle: `Season ${parentIndex}`,
    parentThumb: artworkOf("metadata", season),
    grandparentRatingKey: "201",
    grandparentTitle: "Orbital",
    grandparentThumb: artworkOf("metadata", "201"),
    grandparentArt: artworkOf("metadata", "201"),
    parentIndex,
    index,
  };
}
/** Where the file of a song is. The number in the middle is when it last changed. */
export const partKey = (id: string) => `/library/parts/${id}/1700000000/file.mp3`;
type Release = { id: string; title: string; by: string; artist: string };
const signals: Release = { id: "402", title: "Signals", by: "The Oscillators", artist: "401" };
/** A spoken book: libraries of music hold them, and one chapter can last a day. */
const book: Release = { id: "408", title: "The Tide Tables", by: "Wren Aldous", artist: "407" };
function song(id: string, title: string, index: number, duration: number, on = signals) {
  return {
    ...playable(id, "track", title, partKey(id), "mp3", duration, on.id),
    parentTitle: on.title,
    parentThumb: artworkOf("metadata", on.id),
    grandparentRatingKey: on.artist,
    grandparentTitle: on.by,
    grandparentThumb: artworkOf("metadata", on.artist),
    parentIndex: 1,
    index,
  };
}
export function movie(id: string, title: string, year: number, rating: number, addedAt: number) {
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
  showSeason("202", 1, "201", "Orbital"),
  episode("203", "202", 1, 1),
  episode("204", "202", 1, 2),
  showSeason("205", 2, "201", "Orbital"),
  episode("206", "205", 2, 1),
  episode("207", "205", 2, 2),
  channel,
  {
    ...item("401", "artist", "The Oscillators"),
    summary: "Four people, one signal generator and a very long cable.",
  },
  {
    ...item("402", "album", "Signals", "401"),
    parentTitle: "The Oscillators",
    year: 2024,
    leafCount: 4,
  },
  song("403", "Third Harmonic", 1, 3000),
  song("404", "Slow Envelope", 2, 14000),
  song("405", "Carrier Wave", 3, 8000),
  song("406", "Square One", 4, 6000),
  item("407", "artist", "Wren Aldous"),
  {
    ...item("408", "album", "The Tide Tables", "407"),
    parentTitle: "Wren Aldous",
    year: 2023,
    leafCount: 2,
  },
  song("409", "Low Water", 1, 5_400_000, book),
  song("410", "The Whole Year Aloud", 2, 111_600_000, book),
  item("501", "photoalbum", "Test Images"),
  playable("502", "photo", "Test Pattern", thumb, "png", 0, "501"),
  playable("503", "photo", "Aperture", "/fixtures/photo.svg", "svg", 0, "501"),
  // A home video lies among the photos.
  playable(
    "504",
    "clip",
    "Harbor Walk",
    transcode + "?path=/library/metadata/504",
    "m3u8",
    120000,
    "501",
  ),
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
    parentTitle: `Season ${parentIndex}`,
    parentThumb: artworkOf("metadata", season),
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
  {
    ...showSeason(
      "211",
      1,
      "210",
      "Chronicles of the Intergalactic Orbital Cartography Collective",
    ),
    addedAt: 1758000000,
  },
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

/** How long the track at a transcoder's `path` plays, in milliseconds. */
export function songLength(path: string | null) {
  const track = items.find((entry) => entry.type === "track" && entry.key === path);
  return track && "duration" in track ? track.duration : undefined;
}
