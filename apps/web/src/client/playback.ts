import { Effect, Result, Schema as S } from "effect";
import { ClientIdentity, type PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { type HttpStatusError, type NetworkError, PlaybackUnsupported } from "./errors";
import { RequestFailure, requestJson } from "./http";
import type { MediaItem, Stream } from "./library";
import { ServerPath } from "./serverPath";
import { Streams } from "./streams";
import { Subtitles } from "./subtitles";

/** What the browser can do, injected so planning stays testable outside a DOM. */
export type MediaEnvironment = {
  readonly decodingInfo: (
    config: MediaDecodingConfiguration,
  ) => Promise<{ readonly supported: boolean; readonly smooth: boolean }>;
  readonly canPlayNativeHls: boolean;
  readonly mseSupported: boolean;
  /** Whether the screen shows HDR. Native HLS refuses an HDR stream outright when it does not. */
  readonly hdrScreen: boolean;
};

type HlsEngine = "native" | "hls.js";

/** A playback quality ceiling. `Capped` always goes through the universal transcoder. */
export type Quality =
  | { readonly kind: "Original" }
  | {
      readonly kind: "Capped";
      readonly id: string;
      readonly label: string;
      readonly maxVideoBitrateKbps: number;
      readonly videoResolution: string;
    };

const original: Quality = { kind: "Original" };

export const Quality = {
  original,
  presets: [
    original,
    {
      kind: "Capped",
      id: "1080p",
      label: "1080p · 12 Mbps",
      maxVideoBitrateKbps: 12_000,
      videoResolution: "1920x1080",
    },
    {
      kind: "Capped",
      id: "720p",
      label: "720p · 4 Mbps",
      maxVideoBitrateKbps: 4_000,
      videoResolution: "1280x720",
    },
    {
      kind: "Capped",
      id: "480p",
      label: "480p · 1.5 Mbps",
      maxVideoBitrateKbps: 1_500,
      videoResolution: "720x480",
    },
  ] satisfies readonly Quality[],
  id: (quality: Quality) => (quality.kind === "Original" ? "original" : quality.id),
  label: (quality: Quality) => (quality.kind === "Original" ? "Original" : quality.label),
} as const;

/**
 * How the viewer's audio/subtitle choice reaches the picture. Browsers cannot switch tracks
 * of a direct-played file, so an audio choice moves playback onto the transcoder, which reads
 * the part's selected streams. Subtitles there are `off` (`subtitles=none`) or `burn` (every
 * embedded subtitle: PMS over `protocol=hls` delivers no browser-playable subtitle rendition).
 * External SRT/ASS/VTT subtitles never come through here: the client renders them itself.
 */
export type TrackDelivery =
  | { readonly kind: "ServerDefault" }
  | { readonly kind: "Transcoded"; readonly subtitles: "off" | "burn" };

/**
 * A universal transcode session. `media` names the transcoder it runs on (`/video` or
 * `/music`), which is also the one that must stop it.
 */
export type TranscodeSession = { readonly id: string; readonly media: "video" | "audio" };

/**
 * What the video transcoder does with the current audio: `Copy` it as is (`directStreamAudio=1`)
 * when the browser decodes its codec, else `Convert` it (`directStreamAudio=0`).
 */
type AudioDelivery = "Copy" | "Convert";

/**
 * What converted music has to be. PMS knows no such format by itself, and without one it refuses
 * to convert at all.
 */
const musicProfile =
  "add-transcode-target(type=musicProfile&context=streaming&protocol=hls&container=mpegts&audioCodec=aac)";

/** The codecs PMS may put in the stream when it copies the video, in PMS's own names. */
type CopyTarget = { readonly video: readonly string[]; readonly audio: readonly string[] };

/**
 * Without a client profile PMS only streams H.264 up to 1080p with stereo audio, so it re-encodes
 * everything else. This one has it copy the video, and convert audio not listed to the first codec.
 */
const copyProfile = (target: CopyTarget) =>
  `add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mp4&videoCodec=${target.video.join(",")}&audioCodec=${target.audio.join(",")}&replace=true)`;

const transcoderRoot = (media: "video" | "audio") =>
  media === "video" ? "/video/:/transcode/universal" : "/music/:/transcode/universal";

export type PlanOptions = {
  readonly offsetSeconds: number;
  readonly viewport: { readonly width: number; readonly height: number };
  readonly quality?: Quality;
  readonly tracks?: TrackDelivery;
  /** The name a channel was tuned under. PMS streams it to no other. */
  readonly tunedId?: string;
};

export type PlaybackIntent =
  | {
      readonly kind: "Hls";
      readonly engine: HlsEngine;
      readonly media: "video" | "audio";
      readonly url: string;
      readonly live: boolean;
      readonly startSeconds: number;
      /** The video could have stayed as it is, if no subtitle had to be drawn into it. */
      readonly encodedForSubtitle?: true;
      /**
       * The universal transcode session behind this playlist, stopped with
       * `Playback.stopTranscode` once playback moves off it. Absent for server-native HLS.
       */
      readonly session?: TranscodeSession;
    }
  | {
      readonly kind: "Direct";
      readonly media: "video" | "audio";
      readonly url: string;
      readonly mimeType: string;
    };

const videoCodecs: Record<string, string> = {
  h264: "avc1.640028",
  hevc: "hvc1.1.6.L120.90",
  vp9: "vp09.00.10.08",
  av1: "av01.0.08M.08",
};
/** Browsers that decode HEVC Main may still reject Main 10. */
const hevcMain10 = "hvc1.2.4.L153.B0";
/** Dolby audio the transcoder may deliver besides AAC, to browsers that decode it. */
const dolbyCodecs = [
  ["ac3", "ac-3"],
  ["eac3", "ec-3"],
] as const;
const audioCodecs: Record<string, string> = {
  aac: "mp4a.40.2",
  mp3: "mp3",
  opus: "opus",
  flac: "flac",
  alac: "alac",
};
const audioMime: Record<string, string> = {
  mp3: "audio/mpeg",
  flac: "audio/flac",
  m4a: "audio/mp4",
  mp4: "audio/mp4",
  aac: "audio/mp4",
  ogg: "audio/ogg",
};
const videoMime: Record<string, string> = {
  mp4: "video/mp4",
  mov: "video/mp4",
  webm: "video/webm",
};

/** An MP4 can hold AAC as well as ALAC, which few browsers decode, so its codec has to be named. */
const audioType = (mime: string, codec: string | undefined) =>
  mime === "audio/mp4" && codec !== undefined ? `${mime}; codecs="${codec}"` : mime;

/** Live sessions a real PMS opens when it tunes a channel. Only its transcoder can stream them. */
const tunedSessions = "/livetv/sessions/";

function hlsEngine(env: MediaEnvironment): HlsEngine | undefined {
  if (env.mseSupported) return "hls.js";
  if (env.canPlayNativeHls) return "native";
  return undefined;
}

/**
 * The codec to probe before PMS may copy this video into MP4 segments. Undefined for video it has
 * to encode anyway, for bit depths no browser plays (10-bit H.264, 12-bit HEVC), and for Dolby
 * Vision profile 5, which decodes as Main 10 in the wrong colours. HEVC of unknown depth is probed
 * as Main 10, whose decoders play Main too.
 */
function copiedVideoCodec(name: string | undefined, stream: Stream | undefined) {
  const bitDepth = stream?.bitDepth;
  if (stream?.DOVIProfile === 5) return undefined;
  if (name === "h264" && (bitDepth ?? 8) === 8) return videoCodecs[name];
  if (name === "hevc" && (bitDepth ?? 10) <= 10)
    return bitDepth === 8 ? videoCodecs[name] : hevcMain10;
  return undefined;
}

function sessionParams(url: URL, ctx: PlexContext, server: VerifiedServer) {
  for (const [name, value] of Object.entries(ClientIdentity.headers(ctx.identity)))
    url.searchParams.set(name, value);
  url.searchParams.set("X-Plex-Token", server.accessToken);
}

/**
 * Universal transcode request. `waitForSegments=1` makes PMS hold the playlist until
 * the first segments exist, so the player never stalls on an empty manifest. Every call mints a
 * fresh `session`, so a re-plan (audio, subtitles, quality) never rejoins a stale PMS session.
 */
function transcodeUrl(
  ctx: PlexContext,
  server: VerifiedServer,
  item: MediaItem,
  media: "video" | "audio",
  offsetSeconds: number,
  options: {
    readonly quality?: Quality;
    readonly tracks?: TrackDelivery;
    readonly audio: AudioDelivery;
    readonly tunedId?: string;
    /** Set only when PMS should copy the video: the profile lifts its 1080p limit on encoding. */
    readonly copy?: CopyTarget;
  },
): { readonly url: string; readonly session: TranscodeSession } {
  const session: TranscodeSession = { id: crypto.randomUUID(), media };
  const url = new URL(`${transcoderRoot(media)}/start.m3u8`, server.uri);
  url.searchParams.set("session", session.id);
  url.searchParams.set("path", item.key);
  url.searchParams.set("protocol", "hls");
  // Never the file as is: the transcoder streams the part's selected audio, copying video.
  url.searchParams.set("directPlay", "0");
  url.searchParams.set("directStream", "1");
  url.searchParams.set("offset", String(offsetSeconds));
  url.searchParams.set("waitForSegments", "1");
  const { quality, tracks, audio, tunedId, copy } = options;
  if (tunedId !== undefined) url.searchParams.set("X-Plex-Session-Identifier", tunedId);
  if (media === "audio") url.searchParams.set("X-Plex-Client-Profile-Extra", musicProfile);
  if (media === "video") url.searchParams.set("directStreamAudio", audio === "Copy" ? "1" : "0");
  if (media === "video" && quality?.kind === "Capped") {
    url.searchParams.set("maxVideoBitrate", String(quality.maxVideoBitrateKbps));
    url.searchParams.set("videoResolution", quality.videoResolution);
    url.searchParams.set("videoQuality", "100");
  }
  if (media === "video" && tracks?.kind === "Transcoded") {
    switch (tracks.subtitles) {
      case "burn":
        // Burning subtitles requires video transcoding; directPlay/directStream must be 0.
        url.searchParams.set("directPlay", "0");
        url.searchParams.set("directStream", "0");
        url.searchParams.set("subtitles", "burn");
        url.searchParams.set("subtitleSize", "100");
        break;
      case "off":
        // The part may still have a subtitle selected (rendered client-side); never burn it.
        url.searchParams.set("subtitles", "none");
        break;
    }
  }
  if (copy !== undefined) {
    url.searchParams.set("X-Plex-Client-Profile-Name", "Generic");
    url.searchParams.set("X-Plex-Client-Profile-Extra", copyProfile(copy));
  }
  sessionParams(url, ctx, server);
  return { url: url.href, session };
}

type StopFailure = NetworkError | HttpStatusError;

export const Playback = {
  /**
   * Have PMS decide how it will transcode `intent`, without which it answers the stream itself with
   * HTTP 400. The decision counts only for the session it names, so it repeats the stream's query.
   */
  decide: (ctx: PlexContext, server: VerifiedServer, item: MediaItem, intent: PlaybackIntent) => {
    if (intent.kind !== "Hls" || intent.session === undefined) return Effect.succeed(intent);
    const url = new URL(intent.url);
    url.pathname = `${transcoderRoot(intent.session.media)}/decision`;
    return requestJson(`Prepare "${item.title}" on ${server.name}`, url, S.Unknown, {
      identity: ctx.identity,
      token: server.accessToken,
    }).pipe(Effect.as(intent));
  },

  /**
   * End a universal transcode session so PMS frees the transcoder at once instead of after its
   * idle timeout; audio sessions stop on `/music`, video ones on `/video`. `fetch` starts
   * synchronously; with `keepalive` (page exit) the request outlives the page, and the client
   * headers and token travel as query parameters so it stays a simple request: an unloading page
   * cannot wait for a CORS preflight. Redirects are never followed.
   */
  stopTranscode: (
    server: VerifiedServer,
    identity: ClientIdentity,
    session: TranscodeSession,
    options: { readonly keepalive?: boolean } = {},
  ): Promise<Result.Result<void, StopFailure>> => {
    const op = `Stop ${session.media} transcode session ${session.id} on ${server.name}`;
    const url = new URL(`${transcoderRoot(session.media)}/stop`, server.uri);
    url.searchParams.set("session", session.id);
    const plex = { ...ClientIdentity.headers(identity), "X-Plex-Token": server.accessToken };
    const keepalive = options.keepalive === true;
    if (keepalive)
      for (const [name, value] of Object.entries(plex)) url.searchParams.set(name, value);
    return fetch(url, {
      method: "GET",
      redirect: "error",
      credentials: "omit",
      ...(keepalive ? { keepalive: true } : { headers: { Accept: "application/json", ...plex } }),
    }).then(
      (response): Result.Result<void, StopFailure> =>
        // 404: PMS already ended it, as it does with one left paused.
        response.ok || response.status === 404
          ? Result.void
          : Result.fail(RequestFailure.refused(op, url, response.status, "")),
      (cause: unknown) => Result.fail(RequestFailure.unreachable(op, url, cause)),
    );
  },
} as const;

function hlsFromPart(
  ctx: PlexContext,
  server: VerifiedServer,
  part: URL,
  live: boolean,
  offsetSeconds: number,
) {
  const url = new URL(part);
  if (!live) {
    url.searchParams.set("offset", String(offsetSeconds));
    url.searchParams.set("waitForSegments", "1");
  }
  sessionParams(url, ctx, server);
  return url.href;
}

function directUrl(server: VerifiedServer, part: URL) {
  const url = new URL(part);
  url.searchParams.set("X-Plex-Token", server.accessToken);
  return url.href;
}

const unsupported = (item: MediaItem, why: string) =>
  new PlaybackUnsupported({
    ratingKey: item.ratingKey,
    message: `This browser cannot play it, and the server did not offer a version it can. Try another browser, or ask the server's owner to turn on transcoding.`,
    detail: why,
  });

/**
 * Decide how this browser plays an item: direct when `navigator.mediaCapabilities` says the
 * file's video and current audio decode smoothly and its first audio track is the one Plex plays
 * for the part, HLS (native or hls.js) otherwise. A video's current audio is
 * copied or direct played only when `decodingInfo` confirms the browser decodes its codec on its
 * own (and, for a copy played through hls.js, that MSE accepts it); any other audio (unmapped,
 * missing, or rejected) is converted by the transcoder.
 */
export function planPlayback(
  ctx: PlexContext,
  server: VerifiedServer,
  item: MediaItem,
  env: MediaEnvironment,
  options: PlanOptions,
): Effect.Effect<PlaybackIntent, PlaybackUnsupported> {
  return Effect.gen(function* () {
    const media = item.Media?.[0];
    const part = media?.Part[0];
    if (!media || !part) return yield* unsupported(item, "it has no playable media part");
    const partUrl = ServerPath.resolve(server.uri, part.key);
    if (Result.isFailure(partUrl))
      return yield* unsupported(item, `its media part key ${partUrl.failure}`);
    const container = (part.container ?? media.container ?? "").toLowerCase();

    const isAudio = item.type === "track";
    const kind = isAudio ? "audio" : "video";
    const live = item.type === "channel" || (container === "m3u8" && !item.duration);
    const offsetSeconds =
      live || !Number.isFinite(options.offsetSeconds) ? 0 : Math.max(0, options.offsetSeconds);
    const quality: Quality = options.quality ?? Quality.original;
    const tracks: TrackDelivery = options.tracks ?? { kind: "ServerDefault" };
    // A quality cap or a track choice only takes effect through the universal transcoder.
    const mustTranscode =
      !isAudio && !live && (quality.kind === "Capped" || tracks.kind === "Transcoded");
    // Direct play would sound the file's first audio track, not the part's selected or default one.
    const directAudioMatches = isAudio || Streams.directPlaysCurrentAudio(item);

    if (live && item.key.startsWith(tunedSessions)) {
      const engine = hlsEngine(env);
      if (!engine)
        return yield* unsupported(item, "this browser supports neither MSE nor native HLS");
      // The tuner's audio codec is unknown here (often AC-3), so it is always converted.
      const { url, session } = transcodeUrl(ctx, server, item, kind, 0, {
        quality,
        audio: "Convert",
        ...(options.tunedId === undefined ? {} : { tunedId: options.tunedId }),
      });
      return {
        kind: "Hls",
        engine,
        media: kind,
        url,
        session,
        live: true,
        startSeconds: 0,
      } satisfies PlaybackIntent;
    }

    if (container === "m3u8" && !mustTranscode) {
      const engine = hlsEngine(env);
      if (!engine)
        return yield* unsupported(item, "this browser supports neither MSE nor native HLS");
      return {
        kind: "Hls",
        engine,
        media: kind,
        url: hlsFromPart(ctx, server, partUrl.success, live, offsetSeconds),
        live,
        startSeconds: offsetSeconds,
      } satisfies PlaybackIntent;
    }

    // The codec Plex plays for the part: the current audio track's, which the media's aggregate
    // `audioCodec` can misreport when the part carries several tracks. A listed track without a
    // codec is unknown, never the aggregate's.
    const current = Streams.currentAudio(item);
    const audioName = (current === undefined ? media.audioCodec : current.codec)
      ?.trim()
      .toLowerCase();
    const hasAudio = current !== undefined || (audioName !== undefined && audioName !== "");
    const audioCodec =
      audioName === undefined || audioName === "" ? undefined : audioCodecs[audioName];
    const probe = (config: MediaDecodingConfiguration) =>
      Effect.promise(() =>
        env.decodingInfo(config).catch(() => ({ supported: false, smooth: false })),
      );
    // No audio needs no decoder. Otherwise the browser must confirm it decodes the codec on its
    // own: an unmapped (DTS, TrueHD, AC-3) or missing codec is never assumed decodable, and a
    // mapped one (Opus, FLAC) may still be rejected. Music files are judged by `decodingInfo` on
    // their own MIME type instead.
    const audioDecodable =
      isAudio || !hasAudio
        ? true
        : audioCodec === undefined
          ? false
          : (yield* probe({
              type: "file",
              audio: { contentType: `audio/mp4; codecs="${audioCodec}"` },
            })).supported;

    const mime = isAudio ? audioMime[container] : videoMime[container];
    const videoName = media.videoCodec?.trim().toLowerCase();
    const videoCodec = videoName ? videoCodecs[videoName] : undefined;
    // MediaCapabilities takes one codec per configuration: audio is checked on its own.
    const videoConfig = (contentType: string) => ({
      contentType,
      width: media.width ?? 1920,
      height: media.height ?? 1080,
      bitrate: (media.bitrate ?? 8000) * 1000,
      framerate: 24,
    });
    const config: MediaDecodingConfiguration | undefined = !mime
      ? undefined
      : isAudio
        ? { type: "file", audio: { contentType: audioType(mime, audioCodec) } }
        : videoCodec
          ? {
              type: "file",
              video: videoConfig(`${mime}; codecs="${videoCodec}"`),
              ...(audioCodec === undefined
                ? {}
                : {
                    audio: {
                      contentType: `${mime.replace("video/", "audio/")}; codecs="${audioCodec}"`,
                    },
                  }),
            }
          : undefined;
    if (config && mime && !mustTranscode && directAudioMatches && (isAudio || audioDecodable)) {
      const info = yield* probe(config);
      if (info.supported && (isAudio || info.smooth))
        return {
          kind: "Direct",
          media: kind,
          url: directUrl(server, partUrl.success),
          mimeType: mime,
        } satisfies PlaybackIntent;
    }

    const engine = hlsEngine(env);
    if (!engine)
      return yield* unsupported(
        item,
        "the file needs transcoding and this browser cannot play HLS",
      );
    // hls.js feeds copied audio to MSE as fMP4, which can reject a codec (Opus, FLAC) the browser
    // decodes from a file, so under hls.js audio is copied only when MSE accepts it too.
    const audio: AudioDelivery = !audioDecodable
      ? "Convert"
      : isAudio || audioCodec === undefined || engine !== "hls.js"
        ? "Copy"
        : (yield* probe({
              type: "media-source",
              audio: { contentType: `audio/mp4; codecs="${audioCodec}"` },
            })).supported
          ? "Copy"
          : "Convert";
    // The player draws a subtitle file itself, so the server need not put it into the picture too.
    const delivery: TrackDelivery =
      tracks.kind === "ServerDefault" &&
      Subtitles.plan(Streams.selectedSubtitle(item)).kind === "Client"
        ? { kind: "Transcoded", subtitles: "off" }
        : tracks;
    // Another subtitle selected on the part and not refused may be burned, which encodes the video.
    const mayBurn =
      delivery.kind === "Transcoded"
        ? delivery.subtitles === "burn"
        : Streams.selectedSubtitle(item) !== undefined;
    const videoStream = Streams.video(item);
    const refusesHdr = engine === "native" && !env.hdrScreen && Streams.isHdr(videoStream);
    const copyCodec =
      isAudio || live || quality.kind === "Capped" || refusesHdr
        ? undefined
        : copiedVideoCodec(videoName, videoStream);
    const type = engine === "hls.js" ? "media-source" : "file";
    const copied =
      copyCodec === undefined
        ? undefined
        : yield* probe({ type, video: videoConfig(`video/mp4; codecs="${copyCodec}"`) });
    const isCopyable = copied?.supported === true && copied.smooth;
    let copy: CopyTarget | undefined;
    if (isCopyable && !mayBurn) {
      const dolby = yield* Effect.filter(dolbyCodecs, ([, codec]) =>
        probe({ type, audio: { contentType: `audio/mp4; codecs="${codec}"` } }).pipe(
          Effect.map((info) => info.supported),
        ),
      );
      copy = {
        video: videoName === "hevc" ? ["h264", "hevc"] : ["h264"],
        audio: ["aac", ...dolby.map(([name]) => name)],
      };
    }
    const transcode = transcodeUrl(ctx, server, item, kind, offsetSeconds, {
      quality,
      tracks: delivery,
      audio,
      ...(copy === undefined ? {} : { copy }),
    });
    return {
      kind: "Hls",
      engine,
      media: kind,
      url: transcode.url,
      session: transcode.session,
      live: false,
      startSeconds: offsetSeconds,
      ...(isCopyable && mayBurn ? { encodedForSubtitle: true } : {}),
    } satisfies PlaybackIntent;
  });
}
