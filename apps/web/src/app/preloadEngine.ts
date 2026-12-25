import { browserMediaEnvironment } from "../client/browser";
import type { MediaItem } from "../client/library";

const videoTypes = new Set(["movie", "show", "season", "episode", "clip", "channel"]);

/**
 * Fetch hls.js, a large download most videos need, before the player asks for it. The player
 * imports it again, and says so if that fails.
 */
export function preloadEngine(item: MediaItem) {
  if (videoTypes.has(item.type) && browserMediaEnvironment().mseSupported)
    import("hls.js").catch(() => undefined);
}
