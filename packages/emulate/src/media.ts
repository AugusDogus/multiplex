import { tunerStream } from "./transport";

export const machineIdentifier = "multiplex-local-pms";
const epg = "tv.plex.providers.epg.xmltv:71";
const thumb = "/fixtures/still.png";
const transcode = "/video/:/transcode/universal/start.m3u8";
const channel = {
  id: "301",
  gridKey: "301",
  vcn: "1",
  callSign: "MPX",
  title: "Multiplex TV",
  thumb,
};
const sections = [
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
function item(id: string, type: string, title: string, parentRatingKey?: string) {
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
      { id: Number(id), duration, container, Part: [{ id: Number(id), key, container, duration }] },
    ],
  };
}
function episode(id: string, i: number) {
  return {
    ...playable(
      id,
      "episode",
      `Orbit ${i + 1}`,
      transcode + `?path=/library/metadata/${id}`,
      "m3u8",
      120000,
      "202",
    ),
    grandparentRatingKey: "201",
    index: i + 1,
  };
}
const items = [
  playable(
    "101",
    "movie",
    "First Light",
    transcode + "?path=/library/metadata/101",
    "m3u8",
    120000,
  ),
  item("201", "show", "Orbital"),
  item("202", "season", "Season 1", "201"),
  ...["203", "204"].map(episode),
  {
    ...playable("301", "channel", channel.title, "/livetv/301/live.m3u8", "m3u8", 0),
    stream: "/livetv/301/live.ts",
  },
  item("401", "artist", "The Oscillators"),
  item("402", "album", "Signals", "401"),
  playable("403", "track", "Third Harmonic", "/fixtures/tone.mp3", "mp3", 3000, "402"),
  item("501", "photoalbum", "Test Images"),
  playable("502", "photo", "Test Pattern", thumb, "png", 0, "501"),
  playable("503", "photo", "Aperture", "/fixtures/photo.svg", "svg", 0, "501"),
];
function metadata(Metadata: readonly unknown[]) {
  return Response.json({ MediaContainer: { size: Metadata.length, Metadata } });
}
function guide(path: string, url: URL) {
  if (path === "/livetv/dvrs") {
    const tuner = {
      parentID: 1,
      key: "1",
      uuid: "tuner",
      uri: url.origin,
      protocol: "http",
      status: "available",
      state: "idle",
      lastSeenAt: 1700000000,
      canTranscode: "1",
      deviceId: "mpx",
      make: "Multiplex",
      model: "Local",
      modelNumber: "1",
      source: "antenna",
      sources: "antenna",
      thumb,
      title: channel.title,
      tuners: "1",
      ChannelMapping: [
        { channelKey: channel.id, deviceIdentifier: "mpx", enabled: "1", lineupIdentifier: "dvr" },
      ],
      Setting: [],
    };
    const dvr = {
      key: "1",
      uuid: "dvr",
      language: "en",
      lineupTitle: "Local",
      lineup: "dvr",
      country: "US",
      refreshedAt: 1700000000,
      epgIdentifier: epg,
      Device: [tuner],
      Lineup: [{ id: "dvr", title: "Local" }],
      Setting: [],
    };
    return Response.json({ MediaContainer: { size: 1, Dvr: [dvr] } });
  }
  if (
    path === `/${epg}/lineups/dvr/channels` ||
    path === "/livetv/channels" ||
    path === "/livetv/epg/channels"
  )
    return Response.json({ MediaContainer: { size: 1, Channel: [channel] } });
  if (path === `/${epg}/grid` || path === "/livetv/epg") {
    const beginsAt = Math.floor(Date.now() / 1800000) * 1800;
    return metadata([
      {
        ...item("301", "clip", "On Air"),
        onAir: true,
        Media: [
          {
            id: 301,
            channelID: 301,
            channelIdentifier: channel.id,
            channelCallSign: channel.callSign,
            channelTitle: channel.title,
            channelVcn: channel.vcn,
            channelThumb: thumb,
            protocol: "hls",
            videoResolution: "90",
            audioChannels: 1,
            beginsAt,
            endsAt: beginsAt + 1800,
            onAir: true,
            Part: [{ key: "/livetv/301/live.m3u8" }],
          },
        ],
      },
    ]);
  }
}
export function library(url: URL) {
  const path = url.pathname;
  if (path === "/library/sections")
    return Response.json({ MediaContainer: { size: sections.length, Directory: sections } });
  const section = /^\/library\/sections\/(\d+)\/all$/.exec(path)?.[1];
  if (section && sections.some((s) => s.key === section))
    return metadata(items.filter((i) => i.ratingKey.startsWith(section)));
  const match = /^\/library\/metadata\/(\d+)(\/children)?$/.exec(path);
  if (match && items.some((i) => i.ratingKey === match[1]))
    return metadata(
      items.filter((i) => (match[2] ? i.parentRatingKey === match[1] : i.ratingKey === match[1])),
    );
  return guide(path, url);
}

const fixture = (name: string) => Bun.file(new URL("../fixtures/" + name, import.meta.url));
const clip = (i: number) => fixture(`clip${i % 4}.mpegts`);
function photo(q: URLSearchParams) {
  const width = Number(q.get("width") ?? 320),
    height = Number(q.get("height") ?? 180),
    blur = Number(q.get("blur") ?? 0);
  if (
    ![width, height].every((n) => Number.isInteger(n) && n > 0 && n <= 8192) ||
    !Number.isFinite(blur) ||
    blur < 0 ||
    blur > 100
  )
    return Response.json({ error: "Invalid dimensions or blur" }, { status: 400 });
  return new Response(
    `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}" viewBox="0 0 320 180"><filter id="b"><feGaussianBlur stdDeviation="${blur}"/></filter><circle cx="160" cy="90" r="72" filter="url(#b)"/></svg>`,
    { headers: { "Content-Type": "image/svg+xml" } },
  );
}
const tsHeaders = { "Content-Type": "video/mp2t" };
async function playlist(q: URLSearchParams, live: boolean) {
  const offset = Number(q.get("offset") ?? 0);
  if (!Number.isFinite(offset) || offset < 0 || offset >= 120)
    return Response.json({ error: "Offset outside 120 second fixture" }, { status: 416 });
  const first = live ? Math.floor(Date.now() / 2000) - 3 : Math.floor(offset / 2);
  const lines = [
    "#EXTM3U",
    "#EXT-X-VERSION:6",
    "#EXT-X-TARGETDURATION:2",
    `#EXT-X-MEDIA-SEQUENCE:${first}`,
  ];
  if (live) lines.push(`#EXT-X-DISCONTINUITY-SEQUENCE:${Math.floor(first / 4)}`);
  else if (offset % 2) lines.push(`#EXT-X-START:TIME-OFFSET=${offset % 2},PRECISE=YES`);
  // The four pre-encoded segments share one continuous eight-second timeline.
  if (q.get("waitForSegments") === "1")
    await Promise.all([0, 1, 2, 3].map((i) => clip(i).arrayBuffer()));
  for (let i = first; i < (live ? first + 4 : 60); i++) {
    if (i > first && i % 4 === 0) lines.push("#EXT-X-DISCONTINUITY");
    lines.push("#EXTINF:2.000,", `/video/segments/${i}.ts`);
  }
  if (!live) lines.push("#EXT-X-ENDLIST");
  return new Response(lines.join("\n") + "\n", {
    headers: { "Content-Type": "application/vnd.apple.mpegurl", "Cache-Control": "no-store" },
  });
}
export async function streams(url: URL) {
  const path = url.pathname;
  if (path === transcode || path === "/livetv/301/live.m3u8")
    return playlist(url.searchParams, path !== transcode);
  const index = /^\/video\/segments\/(\d+)\.ts$/.exec(path)?.[1];
  if (index && Number.isSafeInteger(Number(index)))
    return new Response(clip(Number(index)), { headers: tsHeaders });
  if (path === "/livetv/301/live.ts")
    return new Response(tunerStream(clip), { headers: tsHeaders });
  if (path === "/photo/:/transcode" || path === "/fixtures/photo.svg")
    return photo(url.searchParams);
  if (path === "/fixtures/still.png") return new Response(fixture("still.png"));
  if (path === "/fixtures/tone.mp3")
    return new Response(fixture("tone.mp3"), { headers: { "Content-Type": "audio/mpeg" } });
}
