export const thumb = "/fixtures/still.png";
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
    thumb,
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
    grandparentThumb: thumb,
    grandparentArt: thumb,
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
export const items = [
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
