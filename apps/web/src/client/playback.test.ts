import { expect, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { PlaybackUnsupported } from "./errors";
import { candidates, type Resource, type VerifiedServer } from "./discovery";
import type { MediaItem, Stream } from "./library";
import { type MediaEnvironment, planPlayback, Quality } from "./playback";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("planner-test") };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};
const viewport = { width: 1920, height: 1080 };

function env(
  supported: boolean,
  overrides: Partial<MediaEnvironment> = {},
): MediaEnvironment & {
  readonly asked: MediaDecodingConfiguration[];
} {
  const asked: MediaDecodingConfiguration[] = [];
  return {
    asked,
    decodingInfo: (config) => {
      asked.push(config);
      return Promise.resolve({ supported, smooth: supported });
    },
    canPlayNativeHls: false,
    mseSupported: true,
    ...overrides,
  };
}

const movie: MediaItem = {
  ratingKey: "9",
  key: "/library/metadata/9",
  type: "movie",
  title: "Film",
  duration: 6_000_000,
  Media: [
    {
      container: "mp4",
      videoCodec: "h264",
      audioCodec: "aac",
      width: 1920,
      height: 1080,
      bitrate: 6000,
      Part: [{ key: "/library/parts/9/file.mp4", container: "mp4" }],
    },
  ],
};

const plan = (item: MediaItem, e: MediaEnvironment, offsetSeconds = 0) =>
  Effect.runPromise(Effect.result(planPlayback(ctx, server, item, e, { offsetSeconds, viewport })));

test("direct play when MediaCapabilities says the file decodes smoothly", async () => {
  const e = env(true);
  const result = await plan(movie, e);
  expect(Result.getOrThrow(result)).toMatchObject({
    kind: "Direct",
    media: "video",
    mimeType: "video/mp4",
  });
  expect(e.asked).toEqual([
    {
      type: "file",
      video: {
        contentType: 'video/mp4; codecs="avc1.640028, mp4a.40.2"',
        width: 1920,
        height: 1080,
        bitrate: 6_000_000,
        framerate: 24,
      },
    },
  ]);
});

test("falls back to universal HLS with waitForSegments=1 and the resume offset", async () => {
  const intent = Result.getOrThrow(await plan(movie, env(false), 42));
  expect(intent).toMatchObject({ kind: "Hls", engine: "hls.js", live: false, startSeconds: 42 });
  if (intent.kind !== "Hls") return;
  const url = new URL(intent.url);
  expect(url.pathname).toBe("/video/:/transcode/universal/start.m3u8");
  expect(Object.fromEntries(url.searchParams)).toMatchObject({
    path: "/library/metadata/9",
    offset: "42",
    waitForSegments: "1",
    "X-Plex-Token": "server-token",
    "X-Plex-Client-Identifier": "planner-test",
  });
});

test("a quality cap skips direct play and asks the transcoder for that bitrate and size", async () => {
  const capped = Quality.presets.find((q) => Quality.id(q) === "720p");
  if (!capped) throw new Error("720p preset");
  const e = env(true);
  const intent = Result.getOrThrow(
    await Effect.runPromise(
      Effect.result(
        planPlayback(ctx, server, movie, e, { offsetSeconds: 0, viewport, quality: capped }),
      ),
    ),
  );
  expect(e.asked).toEqual([]);
  if (intent.kind !== "Hls") throw new Error("expected HLS");
  expect(Object.fromEntries(new URL(intent.url).searchParams)).toMatchObject({
    maxVideoBitrate: "4000",
    videoResolution: "1280x720",
  });
  expect(Quality.presets.map(Quality.label)).toEqual([
    "Original",
    "1080p · 12 Mbps",
    "720p · 4 Mbps",
    "480p · 1.5 Mbps",
  ]);
});

/** The movie as an MP4 with English 5 then French 7 embedded, flagged as given. */
const bilingual = (english: Partial<Stream>, french: Partial<Stream>): MediaItem => ({
  ...movie,
  Media: [
    {
      container: "mp4",
      videoCodec: "h264",
      audioCodec: "aac",
      Part: [
        {
          id: 90,
          key: "/library/parts/9/file.mp4",
          container: "mp4",
          Stream: [
            { id: 1, streamType: 1 },
            { id: 5, streamType: 2, language: "English", ...english },
            { id: 7, streamType: 2, language: "French", ...french },
          ],
        },
      ],
    },
  ],
});

test("direct play only when the browser's first audio track is the one Plex plays", async () => {
  // A <video> plays an MP4's first audio track and cannot switch: French 7 needs the transcoder.
  const cases = [
    { item: bilingual({ default: true }, { selected: true }), kind: "Hls" },
    { item: bilingual({}, { default: true }), kind: "Hls" },
    { item: bilingual({ selected: true }, {}), kind: "Direct" },
    { item: bilingual({ default: true, selected: true }, {}), kind: "Direct" },
    { item: bilingual({}, {}), kind: "Direct" },
  ] as const;
  const planned = await Promise.all(
    cases.map(async ({ item, kind }) => ({
      kind,
      intent: Result.getOrThrow(await plan(item, env(true))),
    })),
  );
  for (const { kind, intent } of planned) {
    expect(intent.kind).toBe(kind);
    if (intent.kind !== "Hls") continue;
    expect(intent.session?.media).toBe("video");
    expect(Object.fromEntries(new URL(intent.url).searchParams)).toMatchObject({
      path: "/library/metadata/9",
      directPlay: "0",
      directStream: "1",
    });
  }
  // A single audio track always direct plays, whatever its flags.
  const mono: MediaItem = {
    ...movie,
    Media: [
      {
        container: "mp4",
        videoCodec: "h264",
        audioCodec: "aac",
        Part: [
          {
            key: "/library/parts/9/file.mp4",
            container: "mp4",
            Stream: [{ id: 5, streamType: 2 }],
          },
        ],
      },
    ],
  };
  expect(Result.getOrThrow(await plan(mono, env(true))).kind).toBe("Direct");
});

const planTracks = (subtitles: "off" | "burn") =>
  Effect.runPromise(
    planPlayback(ctx, server, movie, env(true), {
      offsetSeconds: 0,
      viewport,
      tracks: { kind: "Transcoded", subtitles },
    }),
  );

test("burned subtitles set directPlay=0, directStream=0, subtitleSize=100; Off asks for none", async () => {
  const burned = await planTracks("burn");
  const off = await planTracks("off");
  if (burned.kind !== "Hls" || off.kind !== "Hls") throw new Error("expected HLS");
  expect(Object.fromEntries(new URL(burned.url).searchParams)).toMatchObject({
    directPlay: "0",
    directStream: "0",
    subtitles: "burn",
    subtitleSize: "100",
  });
  expect(new URL(off.url).searchParams.get("subtitles")).toBe("none");
});

test("Safari-style native HLS is used only without MSE", async () => {
  const intent = Result.getOrThrow(
    await plan(movie, env(false, { mseSupported: false, canPlayNativeHls: true })),
  );
  expect(intent).toMatchObject({ kind: "Hls", engine: "native" });
});

test("no HLS engine and no direct path is a typed failure", async () => {
  const result = await plan(movie, env(false, { mseSupported: false }));
  expect(Result.isFailure(result) && result.failure).toBeInstanceOf(PlaybackUnsupported);
  expect(Result.isFailure(result) && result.failure).toMatchObject({ ratingKey: "9" });
});

test("photos become sized image transcodes", async () => {
  const photo: MediaItem = {
    ratingKey: "5",
    key: "/library/metadata/5",
    type: "photo",
    title: "Pic",
    Media: [{ Part: [{ key: "/library/parts/5/pic.jpg" }] }],
  };
  const intent = Result.getOrThrow(await plan(photo, env(true)));
  expect(intent.kind).toBe("Image");
  if (intent.kind !== "Image") return;
  expect(new URL(intent.url).searchParams.get("width")).toBe("1920");
});

test("discovery tries https first and never falls back to plain HTTP against live Plex", () => {
  const plain = {
    protocol: "http",
    address: "10.0.0.2",
    port: 32400,
    uri: "http://10.0.0.2:32400",
    local: true,
    relay: false,
  };
  const relay = {
    protocol: "https",
    address: "relay",
    port: 443,
    uri: "https://relay.plex.direct",
    local: false,
    relay: true,
  };
  const direct = {
    protocol: "https",
    address: "10.0.0.2",
    port: 32400,
    uri: "https://10-0-0-2.abc.plex.direct:32400",
    local: true,
    relay: false,
  };
  const resource: Resource = {
    name: "Home",
    product: "Plex Media Server",
    provides: "server",
    clientIdentifier: "abc",
    connections: [plain, relay, direct],
  };
  expect(candidates(resource, Endpoints.live())).toEqual([
    { kind: "Try", connection: direct },
    { kind: "Try", connection: relay },
    {
      kind: "Refused",
      uri: "http://10.0.0.2:32400",
      outcome: "refused: plain HTTP is only allowed against the local emulator",
    },
  ]);
  const local = Endpoints.emulator("http://127.0.0.1:32401");
  expect(candidates(resource, local).map((c) => c.kind)).toEqual(["Try", "Try", "Try"]);
  expect(candidates({ ...resource, httpsRequired: true }, local).map((c) => c.kind)).toEqual([
    "Try",
    "Try",
    "Refused",
  ]);
});
