import type { MediaEnvironment } from "./playback";

/** The real browser's capabilities. MSE with H.264/AAC is what hls.js needs. */
export function browserMediaEnvironment(): MediaEnvironment {
  const probe = document.createElement("video");
  const mse =
    typeof MediaSource !== "undefined" &&
    MediaSource.isTypeSupported('video/mp4; codecs="avc1.42E01E,mp4a.40.2"');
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
