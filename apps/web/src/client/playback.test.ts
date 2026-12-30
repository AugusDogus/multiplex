import { expect, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { PlaybackUnsupported } from "./errors";
import { candidates, type Resource, type VerifiedServer } from "./discovery";
import { Library, type MediaItem, type Stream } from "./library";
import {
  type MediaEnvironment,
  Playback,
  type PlaybackIntent,
  planPlayback,
  Quality,
} from "./playback";
import { Streams } from "./streams";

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
    hdrScreen: true,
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
    // The current audio alone first, then the file as a whole.
    { type: "file", audio: { contentType: 'audio/mp4; codecs="mp4a.40.2"' } },
    {
      type: "file",
      video: {
        contentType: 'video/mp4; codecs="avc1.640028"',
        width: 1920,
        height: 1080,
        bitrate: 6_000_000,
        framerate: 24,
      },
      audio: { contentType: 'audio/mp4; codecs="mp4a.40.2"' },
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

const channel = (key: string, part: string): MediaItem => ({
  ratingKey: "301",
  key,
  type: "channel",
  title: "News",
  Media: [{ container: "m3u8", Part: [{ key: part, container: "m3u8" }] }],
});

test("a tuned channel plays its live session through the transcoder; a guide part plays as is", async () => {
  const tuned = Result.getOrThrow(
    await plan(channel("/livetv/sessions/abc", "/livetv/sessions/abc/1/index.m3u8"), env(true), 42),
  );
  expect(tuned).toMatchObject({ kind: "Hls", live: true, startSeconds: 0 });
  if (tuned.kind !== "Hls") throw new Error("expected HLS");
  const url = new URL(tuned.url);
  expect(url.pathname).toBe("/video/:/transcode/universal/start.m3u8");
  expect(url.searchParams.get("path")).toBe("/livetv/sessions/abc");
  expect(url.searchParams.get("directStreamAudio")).toBe("0");
  expect(tuned.session?.id).toBe(url.searchParams.get("session") ?? "missing");

  const guide = Result.getOrThrow(
    await plan(channel("/livetv/301/news.m3u8", "/livetv/301/news.m3u8"), env(true)),
  );
  if (guide.kind !== "Hls") throw new Error("expected HLS");
  expect(new URL(guide.url).pathname).toBe("/livetv/301/news.m3u8");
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
  // Only the audio is probed (to copy or convert it, by file and then by hls.js's MSE); the
  // file is never asked to direct play.
  expect(e.asked).toEqual([
    { type: "file", audio: { contentType: 'audio/mp4; codecs="mp4a.40.2"' } },
    { type: "media-source", audio: { contentType: 'audio/mp4; codecs="mp4a.40.2"' } },
  ]);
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
            { id: 5, streamType: 2, codec: "aac", language: "English", ...english },
            { id: 7, streamType: 2, codec: "aac", language: "French", ...french },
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
            Stream: [{ id: 5, streamType: 2, codec: "aac" }],
          },
        ],
      },
    ],
  };
  expect(Result.getOrThrow(await plan(mono, env(true))).kind).toBe("Direct");
});

/** The movie as an H.264 MP4 whose media reports `audioCodec` and whose part holds `audio`. */
const withAudio = (audioCodec: string, audio: readonly Partial<Stream>[]): MediaItem => ({
  ...movie,
  Media: [
    {
      container: "mp4",
      videoCodec: "h264",
      audioCodec,
      Part: [
        {
          key: "/library/parts/9/file.mp4",
          container: "mp4",
          Stream: [
            { id: 1, streamType: 1 },
            ...audio.map((stream, i) => ({ id: 5 + i, streamType: 2, ...stream })),
          ],
        },
      ],
    },
  ],
});

const audioParams = (intent: PlaybackIntent) => {
  if (intent.kind !== "Hls") throw new Error(`expected HLS, got ${intent.kind}`);
  const params = new URL(intent.url).searchParams;
  return {
    directPlay: params.get("directPlay"),
    directStreamAudio: params.get("directStreamAudio"),
  };
};

test("DTS audio never direct plays, even when the browser decodes the H.264 video", async () => {
  const cases = [
    // The media and its first selected stream both report DTS.
    withAudio("dts", [{ codec: "dts", selected: true }]),
    // The aggregate says AAC, but the track Plex plays is DTS.
    withAudio("aac", [{ codec: "dts", selected: true }]),
  ];
  const planned = await Promise.all(cases.map((item) => plan(item, env(true))));
  for (const result of planned)
    expect(audioParams(Result.getOrThrow(result))).toEqual({
      directPlay: "0",
      directStreamAudio: "0",
    });
});

test("AAC audio still direct plays and is copied as is when the quality is capped", async () => {
  const aac = withAudio("aac", [{ codec: "aac", selected: true }]);
  expect(Result.getOrThrow(await plan(aac, env(true))).kind).toBe("Direct");
  const capped = Quality.presets.find((q) => Quality.id(q) === "720p");
  if (!capped) throw new Error("720p preset");
  const intent = await Effect.runPromise(
    planPlayback(ctx, server, aac, env(true), { offsetSeconds: 0, viewport, quality: capped }),
  );
  expect(audioParams(intent)).toEqual({ directPlay: "0", directStreamAudio: "1" });
});

const planTracks = (subtitles: "off" | "burn", item: MediaItem = movie) =>
  Effect.runPromise(
    planPlayback(ctx, server, item, env(true), {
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

test("burned subtitles over DTS audio ask the transcoder to convert the audio", async () => {
  const burned = await planTracks("burn", withAudio("dts", [{ codec: "dts", selected: true }]));
  expect(audioParams(burned)).toEqual({ directPlay: "0", directStreamAudio: "0" });
});

/** H.264 video decodes; audio-only probes are answered by `audio` (by its `codecs` value). */
const rejecting = (audio: (codecs: string) => boolean): MediaEnvironment => ({
  decodingInfo: (config) => {
    const codecs = /codecs="([^"]*)"/.exec(config.audio?.contentType ?? "")?.[1];
    const supported = codecs === undefined || audio(codecs);
    return Promise.resolve({ supported, smooth: supported });
  },
  canPlayNativeHls: false,
  mseSupported: true,
  hdrScreen: true,
});

const planWith = (
  item: MediaItem,
  e: MediaEnvironment,
  options: { readonly quality?: Quality; readonly burn?: boolean } = {},
) =>
  Effect.runPromise(
    planPlayback(ctx, server, item, e, {
      offsetSeconds: 0,
      viewport,
      ...(options.quality === undefined ? {} : { quality: options.quality }),
      ...(options.burn === true ? { tracks: { kind: "Transcoded", subtitles: "burn" } } : {}),
    }),
  );

/** The same H.264 file and audio as an MKV, which browsers never direct play. */
const asMkv = (item: MediaItem): MediaItem => ({
  ...item,
  Media: [
    {
      container: "mkv",
      videoCodec: "h264",
      Part: [
        { key: "/library/parts/9/file.mkv", container: "mkv", Stream: [...Streams.all(item)] },
      ],
    },
  ],
});

test("a mapped audio codec the browser rejects (Opus) is converted, never copied", async () => {
  const capped = Quality.presets.find((q) => Quality.id(q) === "720p");
  if (!capped) throw new Error("720p preset");
  const noOpus = rejecting((codecs) => codecs !== "opus");
  const opus = withAudio("opus", [{ codec: "opus", selected: true }]);
  const converted = { directPlay: "0", directStreamAudio: "0" };
  expect(audioParams(await planWith(opus, noOpus))).toEqual(converted);
  expect(audioParams(await planWith(asMkv(opus), noOpus))).toEqual(converted);
  expect(audioParams(await planWith(opus, noOpus, { quality: capped }))).toEqual(converted);
  expect(audioParams(await planWith(opus, noOpus, { burn: true }))).toEqual(converted);
  // FLAC is mapped too, and converted just the same when the browser rejects it.
  const flac = withAudio("flac", [{ codec: "flac", selected: true }]);
  expect(
    audioParams(
      await planWith(
        flac,
        rejecting((c) => c !== "flac"),
      ),
    ),
  ).toEqual(converted);
});

test("audio the browser accepts (AAC) still direct plays and is copied when transcoding", async () => {
  const capped = Quality.presets.find((q) => Quality.id(q) === "720p");
  if (!capped) throw new Error("720p preset");
  const noOpus = rejecting((codecs) => codecs !== "opus");
  const aac = withAudio("aac", [{ codec: "aac", selected: true }]);
  const copied = { directPlay: "0", directStreamAudio: "1" };
  expect((await planWith(aac, noOpus)).kind).toBe("Direct");
  expect(audioParams(await planWith(asMkv(aac), noOpus))).toEqual(copied);
  expect(audioParams(await planWith(aac, noOpus, { quality: capped }))).toEqual(copied);
  expect(audioParams(await planWith(aac, noOpus, { burn: true }))).toEqual(copied);
});

/** Every file probe passes; `media-source` audio probes are answered by `mse` (by codecs). */
const mseRejecting = (
  mse: (codecs: string) => boolean,
  overrides: Partial<MediaEnvironment> = {},
): MediaEnvironment & { readonly asked: MediaDecodingConfiguration[] } => {
  const asked: MediaDecodingConfiguration[] = [];
  return {
    asked,
    decodingInfo: (config) => {
      asked.push(config);
      const codecs = /codecs="([^"]*)"/.exec(config.audio?.contentType ?? "")?.[1];
      const supported = config.type !== "media-source" || codecs === undefined || mse(codecs);
      return Promise.resolve({ supported, smooth: supported });
    },
    canPlayNativeHls: false,
    mseSupported: true,
    hdrScreen: true,
    ...overrides,
  };
};

test("audio a file decodes but hls.js's MSE rejects (Opus, FLAC) is converted when transcoding", async () => {
  const capped = Quality.presets.find((q) => Quality.id(q) === "720p");
  if (!capped) throw new Error("720p preset");
  const converted = { directPlay: "0", directStreamAudio: "0" };
  const check = async (codec: "opus" | "flac") => {
    const noMse = mseRejecting((c) => c !== codec);
    const item = withAudio(codec, [{ codec, selected: true }]);
    // Direct play is judged on the file alone and still direct plays.
    expect((await planWith(item, noMse)).kind).toBe("Direct");
    expect(audioParams(await planWith(asMkv(item), noMse))).toEqual(converted);
    expect(audioParams(await planWith(item, noMse, { quality: capped }))).toEqual(converted);
    // A non-first audio track cannot direct play, so it goes through the transcoder too.
    const second = withAudio(codec, [{ codec: "aac" }, { codec, selected: true }]);
    expect(audioParams(await planWith(second, noMse))).toEqual(converted);
    expect(noMse.asked).toContainEqual({
      type: "media-source",
      audio: { contentType: `audio/mp4; codecs="${codec}"` },
    });
  };
  await Promise.all([check("opus"), check("flac")]);
  // Safari's native HLS does not go through MSE: the file probe alone decides.
  const native = mseRejecting(() => false, { mseSupported: false, canPlayNativeHls: true });
  const opus = asMkv(withAudio("opus", [{ codec: "opus", selected: true }]));
  expect(audioParams(await planWith(opus, native))).toEqual({
    directPlay: "0",
    directStreamAudio: "1",
  });
  expect(native.asked.some((config) => config.type === "media-source")).toBe(false);
});

test("audio hls.js's MSE accepts (AAC) is copied when transcoding", async () => {
  const mse = mseRejecting((c) => c === "mp4a.40.2");
  const aac = asMkv(withAudio("aac", [{ codec: "aac", selected: true }]));
  expect(audioParams(await planWith(aac, mse))).toEqual({
    directPlay: "0",
    directStreamAudio: "1",
  });
  expect(mse.asked).toContainEqual({
    type: "media-source",
    audio: { contentType: 'audio/mp4; codecs="mp4a.40.2"' },
  });
});

/** An MKV (never direct played) with the given video, and DTS audio unless told otherwise. */
const mkv = (
  videoCodec: string,
  bitDepth?: number,
  extra: readonly Stream[] = [],
  video: Partial<Stream> = {},
): MediaItem => ({
  ...movie,
  Media: [
    {
      container: "mkv",
      videoCodec,
      width: 3840,
      height: 2160,
      Part: [
        {
          key: "/library/parts/9/file.mkv",
          container: "mkv",
          Stream: [
            { id: 1, streamType: 1, ...(bitDepth === undefined ? {} : { bitDepth }), ...video },
            { id: 5, streamType: 2, codec: "dts", selected: true },
            ...extra,
          ],
        },
      ],
    },
  ],
});

/** A browser that decodes exactly these codecs, however it is asked. */
const decoding = (
  codecs: readonly string[],
  overrides: Partial<MediaEnvironment> = {},
): MediaEnvironment & { readonly asked: MediaDecodingConfiguration[] } => {
  const asked: MediaDecodingConfiguration[] = [];
  return {
    asked,
    decodingInfo: (config) => {
      asked.push(config);
      const supported = [config.video, config.audio].every((track) => {
        const codec = /codecs="([^"]*)"/.exec(track?.contentType ?? "")?.[1];
        return codec === undefined || codecs.includes(codec);
      });
      return Promise.resolve({ supported, smooth: supported });
    },
    canPlayNativeHls: false,
    mseSupported: true,
    hdrScreen: true,
    ...overrides,
  };
};

const avc = "avc1.640028";
const main = "hvc1.1.6.L120.90";
const main10 = "hvc1.2.4.L153.B0";
const aac = "mp4a.40.2";

const profile = (intent: PlaybackIntent) => {
  if (intent.kind !== "Hls") throw new Error(`expected HLS, got ${intent.kind}`);
  const params = new URL(intent.url).searchParams;
  return {
    name: params.get("X-Plex-Client-Profile-Name"),
    extra: params.get("X-Plex-Client-Profile-Extra"),
  };
};
const keeps = (videoCodec: string, audioCodec: string) => ({
  name: "Generic",
  extra: `add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mp4&videoCodec=${videoCodec}&audioCodec=${audioCodec}&replace=true)`,
});
const unchanged = { name: null, extra: null };

test("Original quality asks PMS to copy video the browser decodes, converting only the audio", async () => {
  const chrome = decoding([avc, main, main10, aac]);
  const hdr = await planWith(mkv("hevc", 10), chrome);
  expect(profile(hdr)).toEqual(keeps("h264,hevc", "aac"));
  expect(audioParams(hdr)).toEqual({ directPlay: "0", directStreamAudio: "0" });
  // hls.js feeds MSE, so that is what must decode the copied video.
  expect(chrome.asked).toContainEqual({
    type: "media-source",
    video: {
      contentType: `video/mp4; codecs="${main10}"`,
      width: 3840,
      height: 2160,
      bitrate: 8_000_000,
      framerate: 24,
    },
  });
  expect(profile(await planWith(mkv("hevc", 8), chrome))).toEqual(keeps("h264,hevc", "aac"));
  expect(profile(await planWith(mkv("h264", 8), chrome))).toEqual(keeps("h264", "aac"));
  expect(profile(await planTracks("off", mkv("h264")))).toEqual(keeps("h264", "aac,ac3,eac3"));
});

test("native HLS is asked about the file, and Dolby audio it decodes is listed after AAC", async () => {
  const safari = decoding([avc, main, main10, aac, "ac-3", "ec-3"], {
    mseSupported: false,
    canPlayNativeHls: true,
  });
  expect(profile(await planWith(mkv("hevc", 10), safari))).toEqual(
    keeps("h264,hevc", "aac,ac3,eac3"),
  );
  expect(safari.asked.some((config) => config.type === "media-source")).toBe(false);
});

test("native HLS on a screen without HDR gets HDR video converted, since it refuses to play it", async () => {
  const native = { mseSupported: false, canPlayNativeHls: true, hdrScreen: false };
  const sdrScreen = decoding([avc, main, main10, aac], native);
  const hdr = mkv("hevc", 10, [], { colorTrc: "smpte2084" });
  expect(profile(await planWith(hdr, sdrScreen))).toEqual(unchanged);
  expect(profile(await planWith(mkv("hevc", 10), sdrScreen))).toEqual(keeps("h264,hevc", "aac"));
  // hls.js hands the browser the frames, which it tone maps.
  const chrome = decoding([avc, main, main10, aac], { hdrScreen: false });
  expect(profile(await planWith(hdr, chrome))).toEqual(keeps("h264,hevc", "aac"));
});

test("video the browser cannot decode as it is keeps the server's own profile", async () => {
  const noHevc = decoding([avc, aac]);
  const mainOnly = decoding([avc, main, aac]);
  const all = decoding([avc, main, main10, aac]);
  const intents = await Promise.all([
    planWith(mkv("hevc", 8), noHevc),
    // Decoding Main does not mean decoding Main 10.
    planWith(mkv("hevc", 10), mainOnly),
    // Nor does it when Plex reports no bit depth.
    planWith(mkv("hevc"), mainOnly),
    planWith(mkv("hevc", 12), all),
    // Dolby Vision profile 5 decodes as Main 10, in the wrong colours.
    planWith(mkv("hevc", 10, [], { DOVIProfile: 5 }), all),
    planWith(mkv("h264", 10), all),
    planWith(mkv("mpeg2video", 8), all),
  ]);
  for (const intent of intents) expect(profile(intent)).toEqual(unchanged);
  // Profile 8 carries an ordinary Main 10 picture.
  const compatible = await planWith(mkv("hevc", 10, [], { DOVIProfile: 8 }), all);
  expect(profile(compatible)).toEqual(keeps("h264,hevc", "aac"));
});

test("the copy profile is never sent when PMS must encode the video", async () => {
  const capped = Quality.presets.find((q) => Quality.id(q) === "1080p");
  if (!capped) throw new Error("1080p preset");
  const all = env(true);
  const inside: Stream = { id: 7, streamType: 3, codec: "pgs", selected: true };
  const srt: Stream = { id: 8, streamType: 3, codec: "srt", key: "/s/8", selected: true };
  const track: MediaItem = {
    ratingKey: "7",
    key: "/library/metadata/7",
    type: "track",
    title: "Song",
    Media: [{ container: "ogg", Part: [{ key: "/library/parts/7/file.wma", container: "wma" }] }],
  };
  const intents = await Promise.all([
    planWith(mkv("hevc", 10), all, { quality: capped }),
    planWith(mkv("hevc", 10), all, { burn: true }),
    // One inside the file that is selected and not refused may be burned by PMS.
    planWith(mkv("hevc", 10, [inside]), all),
    planWith(channel("/livetv/sessions/abc", "/livetv/sessions/abc/1/index.m3u8"), all),
  ]);
  for (const intent of intents) expect(profile(intent)).toEqual(unchanged);
  // Only where the video could have stayed as it is does the subtitle cost anything.
  const refused = await planWith(mkv("hevc", 10, [inside]), env(false));
  const forSubtitle = [...intents, refused].map(
    (intent) => intent.kind === "Hls" && intent.encodedForSubtitle === true,
  );
  expect(forSubtitle).toEqual([false, true, true, false, false]);
  // Music has a profile of its own, which says nothing of video.
  expect(profile(await planWith(track, all)).extra).not.toContain("videoProfile");
  // Encoded, so PMS reads the profile as one parameter value.
  const kept = await planWith(mkv("hevc", 10), all);
  if (kept.kind !== "Hls") throw new Error("expected HLS");
  expect(kept.url).toContain("%28type%3DvideoProfile%26context%3Dstreaming%26");
  expect(kept.url).toContain("%26videoCodec%3Dh264%2Chevc%26audioCodec%3Daac%2Cac3%2Ceac3%26");
  // A subtitle file is drawn by the player, and the server is told to leave it out.
  const drawn = await planWith(mkv("hevc", 10, [srt]), all);
  expect(profile(drawn).name).toBe("Generic");
  if (drawn.kind !== "Hls") throw new Error("expected HLS");
  expect(new URL(drawn.url).searchParams.get("subtitles")).toBe("none");
  // Refusing one (`subtitles=none`) keeps the video as it is too.
  expect(profile(await planTracks("off", mkv("hevc", 10, [srt]))).name).toBe("Generic");
});

/** Plans the AAC movie with Plex's `videoCodec` spelled as given; returns its intent and probes. */
const planVideoCodec = async (videoCodec: string) => {
  const item: MediaItem = {
    ...movie,
    Media: [
      {
        container: "mp4",
        videoCodec,
        audioCodec: "aac",
        Part: [{ key: "/library/parts/9/file.mp4", container: "mp4" }],
      },
    ],
  };
  const e = env(true);
  const intent = await planWith(item, e);
  return { kind: intent.kind, videoProbes: e.asked.map((config) => config.video?.contentType) };
};

test("an uppercase or padded video codec (H264, HEVC) still direct plays", async () => {
  const [h264, hevc] = await Promise.all([planVideoCodec("H264"), planVideoCodec(" HEVC ")]);
  expect(h264.kind).toBe("Direct");
  expect(h264.videoProbes).toContain('video/mp4; codecs="avc1.640028"');
  expect(hevc.kind).toBe("Direct");
  expect(hevc.videoProbes).toContain('video/mp4; codecs="hvc1.1.6.L120.90"');
});

test("a listed audio track without a codec is converted, never taken from the aggregate", async () => {
  const blank = withAudio("aac", [{ codec: "", selected: true }]);
  expect(audioParams(await planWith(blank, env(true)))).toEqual({
    directPlay: "0",
    directStreamAudio: "0",
  });
  // A file with no audio at all needs no decoder: its (absent) audio is copied.
  const silent: MediaItem = {
    ...movie,
    Media: [{ container: "mkv", videoCodec: "h264", Part: [{ key: "/p.mkv", container: "mkv" }] }],
  };
  expect(audioParams(await planWith(silent, env(false)))).toEqual({
    directPlay: "0",
    directStreamAudio: "1",
  });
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

test("photos become sized image transcodes", () => {
  const photo: MediaItem = {
    ratingKey: "5",
    key: "/library/metadata/5",
    type: "photo",
    title: "Pic",
    Media: [{ Part: [{ key: "/library/parts/5/pic.jpg" }] }],
  };
  const url = new URL(Library.photoUrl(server, photo, { width: 1920, height: 1080 }) ?? "");
  expect(url.searchParams.get("width")).toBe("1920");
  expect(url.searchParams.get("url")).toBe("/library/parts/5/pic.jpg");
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

test("non-finite offsetSeconds clamps to offset=0 instead of NaN", async () => {
  const intent = Result.getOrThrow(await plan(asMkv(movie), env(true), Number.NaN));
  expect(intent.kind).toBe("Hls");
  if (intent.kind === "Hls") {
    expect(new URL(intent.url).searchParams.get("offset")).toBe("0");
    expect(intent.startSeconds).toBe(0);
  }
});

test("PMS decides a transcode under the stream's own session before it opens; other streams ask nothing", async () => {
  const asked: URL[] = [];
  const original = globalThis.fetch;
  globalThis.fetch = Object.assign(
    async (input: Parameters<typeof fetch>[0]) => {
      asked.push(new URL(input instanceof Request ? input.url : input));
      return Response.json({ MediaContainer: { generalDecisionCode: 1001 } });
    },
    { preconnect: original.preconnect },
  );
  try {
    const stream = Result.getOrThrow(await plan(movie, env(false)));
    if (stream.kind !== "Hls") throw new Error("expected HLS");
    await Effect.runPromise(Playback.decide(ctx, server, movie, stream));
    const direct = Result.getOrThrow(await plan(movie, env(true)));
    await Effect.runPromise(Playback.decide(ctx, server, movie, direct));
    expect(asked.map((url) => url.pathname)).toEqual(["/video/:/transcode/universal/decision"]);
    expect(asked[0]?.search).toBe(new URL(stream.url).search);
  } finally {
    globalThis.fetch = original;
  }
});

const mp4Song = (audioCodec: string): MediaItem => ({
  ...movie,
  type: "track",
  Media: [
    {
      container: "mp4",
      audioCodec,
      Part: [{ key: "/library/parts/9/book.mp4", container: "mp4" }],
    },
  ],
});

test("a song in an MP4 plays as it is when the browser decodes what is in it", async () => {
  const e = env(true);
  expect(Result.getOrThrow(await plan(mp4Song("aac"), e))).toMatchObject({
    kind: "Direct",
    media: "audio",
    mimeType: "audio/mp4",
  });
  await plan(mp4Song("alac"), e);
  expect(e.asked.map((config) => config.audio?.contentType)).toEqual([
    'audio/mp4; codecs="mp4a.40.2"',
    'audio/mp4; codecs="alac"',
  ]);
});
