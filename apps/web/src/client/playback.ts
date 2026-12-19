import { Effect, Result } from "effect";
import { ClientIdentity, type PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { PlaybackUnsupported } from "./errors";
import { Library, type MediaItem } from "./library";
import { ServerPath } from "./serverPath";

/** What the browser can do, injected so planning stays testable outside a DOM. */
export type MediaEnvironment = {
  readonly decodingInfo: (
    config: MediaDecodingConfiguration,
  ) => Promise<{ readonly supported: boolean; readonly smooth: boolean }>;
  readonly canPlayNativeHls: boolean;
  readonly mseSupported: boolean;
};

export type HlsEngine = "native" | "hls.js";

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
 * the part's selected streams. Subtitles there are `off` (`subtitles=none`), a WebVTT `sidecar`
 * rendition next to stream-copied video (embedded text), or `burn` (bitmap formats only).
 * External text subtitles never come through here: the client renders them itself.
 */
export type TrackDelivery =
  | { readonly kind: "ServerDefault" }
  | { readonly kind: "Transcoded"; readonly subtitles: "off" | "sidecar" | "burn" };

export type PlanOptions = {
  readonly offsetSeconds: number;
  readonly viewport: { readonly width: number; readonly height: number };
  readonly quality?: Quality;
  readonly tracks?: TrackDelivery;
};

export type PlaybackIntent =
  | {
      readonly kind: "Hls";
      readonly engine: HlsEngine;
      readonly media: "video" | "audio";
      readonly url: string;
      readonly live: boolean;
      readonly startSeconds: number;
      /** `sidecar`: the playlist carries a WebVTT subtitle rendition the player should show. */
      readonly textTracks: "none" | "sidecar";
    }
  | {
      readonly kind: "Direct";
      readonly media: "video" | "audio";
      readonly url: string;
      readonly mimeType: string;
    }
  | { readonly kind: "Image"; readonly url: string };

const videoCodecs: Record<string, string> = {
  h264: "avc1.640028",
  hevc: "hvc1.1.6.L120.90",
  vp9: "vp09.00.10.08",
  av1: "av01.0.08M.08",
};
const audioCodecs: Record<string, string> = {
  aac: "mp4a.40.2",
  mp3: "mp3",
  opus: "opus",
  flac: "flac",
};
const audioMime: Record<string, string> = {
  mp3: "audio/mpeg",
  flac: "audio/flac",
  m4a: "audio/mp4",
  aac: "audio/mp4",
  ogg: "audio/ogg",
};
const videoMime: Record<string, string> = {
  mp4: "video/mp4",
  mov: "video/mp4",
  webm: "video/webm",
};

function hlsEngine(env: MediaEnvironment): HlsEngine | undefined {
  if (env.mseSupported) return "hls.js";
  if (env.canPlayNativeHls) return "native";
  return undefined;
}

function sessionParams(url: URL, ctx: PlexContext, server: VerifiedServer) {
  for (const [name, value] of Object.entries(ClientIdentity.headers(ctx.identity)))
    url.searchParams.set(name, value);
  url.searchParams.set("X-Plex-Token", server.accessToken);
}

/**
 * Universal transcode request. `waitForSegments=1` makes PMS hold the playlist until
 * the first segments exist, so the player never stalls on an empty manifest.
 */
export function transcodeUrl(
  ctx: PlexContext,
  server: VerifiedServer,
  item: MediaItem,
  media: "video" | "audio",
  offsetSeconds: number,
  options: { readonly quality?: Quality; readonly tracks?: TrackDelivery } = {},
) {
  const path =
    media === "video"
      ? "/video/:/transcode/universal/start.m3u8"
      : "/music/:/transcode/universal/start.m3u8";
  const url = new URL(path, server.uri);
  url.searchParams.set("path", item.key);
  url.searchParams.set("protocol", "hls");
  url.searchParams.set("directStream", "1");
  url.searchParams.set("offset", String(offsetSeconds));
  url.searchParams.set("waitForSegments", "1");
  const { quality, tracks } = options;
  if (media === "video" && quality?.kind === "Capped") {
    url.searchParams.set("maxVideoBitrate", String(quality.maxVideoBitrateKbps));
    url.searchParams.set("videoResolution", quality.videoResolution);
    url.searchParams.set("videoQuality", "100");
  }
  if (media === "video" && tracks?.kind === "Transcoded") {
    switch (tracks.subtitles) {
      case "burn":
        url.searchParams.set("subtitles", "burn");
        break;
      case "sidecar":
        // Copy video and audio where the browser can take them; only the subtitles are converted.
        url.searchParams.set("subtitles", "sidecar");
        url.searchParams.set("directStreamAudio", "1");
        break;
      case "off":
        // The part may still have a subtitle selected (rendered client-side); never burn it.
        url.searchParams.set("subtitles", "none");
        break;
    }
  }
  sessionParams(url, ctx, server);
  return url.href;
}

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
    message: `Cannot play "${item.title}": ${why}. Try another browser, or ask the server owner to enable transcoding.`,
  });

/**
 * Decide how this browser plays an item: direct when `navigator.mediaCapabilities`
 * says the file decodes smoothly, HLS (native or hls.js) otherwise, images for photos.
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

    if (item.type === "photo")
      return {
        kind: "Image",
        url: Library.imageUrl(server, part.key, options.viewport.width, options.viewport.height),
      } satisfies PlaybackIntent;

    const isAudio = item.type === "track";
    const kind = isAudio ? "audio" : "video";
    const live = item.type === "channel" || (container === "m3u8" && !item.duration);
    const offsetSeconds = live ? 0 : Math.max(0, options.offsetSeconds);
    const transcodeOptions: { readonly quality: Quality; readonly tracks: TrackDelivery } = {
      quality: options.quality ?? Quality.original,
      tracks: options.tracks ?? { kind: "ServerDefault" },
    };
    // A quality cap or a track choice only takes effect through the universal transcoder.
    const mustTranscode =
      !isAudio &&
      !live &&
      (transcodeOptions.quality.kind === "Capped" || transcodeOptions.tracks.kind === "Transcoded");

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
        textTracks: "none",
      } satisfies PlaybackIntent;
    }

    const mime = isAudio ? audioMime[container] : videoMime[container];
    const videoCodec = media.videoCodec ? videoCodecs[media.videoCodec] : undefined;
    const audioCodec = media.audioCodec ? audioCodecs[media.audioCodec] : undefined;
    const config: MediaDecodingConfiguration | undefined = !mime
      ? undefined
      : isAudio
        ? { type: "file", audio: { contentType: mime } }
        : videoCodec
          ? {
              type: "file",
              video: {
                contentType: `${mime}; codecs="${[videoCodec, audioCodec].filter(Boolean).join(", ")}"`,
                width: media.width ?? 1920,
                height: media.height ?? 1080,
                bitrate: (media.bitrate ?? 8000) * 1000,
                framerate: 24,
              },
            }
          : undefined;
    if (config && mime && !mustTranscode) {
      const info = yield* Effect.promise(() =>
        env.decodingInfo(config).catch(() => ({ supported: false, smooth: false })),
      );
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
    return {
      kind: "Hls",
      engine,
      media: kind,
      url: transcodeUrl(ctx, server, item, kind, offsetSeconds, transcodeOptions),
      live: false,
      startSeconds: offsetSeconds,
      textTracks:
        !isAudio &&
        transcodeOptions.tracks.kind === "Transcoded" &&
        transcodeOptions.tracks.subtitles === "sidecar"
          ? "sidecar"
          : "none",
    } satisfies PlaybackIntent;
  });
}
