import type { MediaEnvironment } from "./playback";

// TypeScript does not know it yet.
declare const ManagedMediaSource: typeof MediaSource | undefined;

/**
 * Safari on iPhone has only the managed kind, which hls.js uses as well. Its own player would do too,
 * but its clock is seconds off after a start in the middle of a film that is sent as it is.
 */
function mediaSource() {
  if (typeof MediaSource !== "undefined") return MediaSource;
  if (typeof ManagedMediaSource !== "undefined") return ManagedMediaSource;
  return undefined;
}

/** The real browser's capabilities. MSE with H.264/AAC is what hls.js needs. */
export function browserMediaEnvironment(): MediaEnvironment {
  const probe = document.createElement("video");
  const mse = mediaSource()?.isTypeSupported('video/mp4; codecs="avc1.42E01E,mp4a.40.2"') === true;
  return {
    decodingInfo: (config) =>
      "mediaCapabilities" in navigator
        ? navigator.mediaCapabilities.decodingInfo(config)
        : Promise.resolve({ supported: false, smooth: false }),
    canPlayNativeHls: probe.canPlayType("application/vnd.apple.mpegurl") !== "",
    mseSupported: mse,
    hdrScreen: window.matchMedia("(dynamic-range: high)").matches,
  };
}
