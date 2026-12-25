import { browserMediaEnvironment } from "../client/browser";

const videoTypes = new Set(["movie", "show", "season", "episode", "clip", "channel"]);

/** One download per page; one the network dropped may be tried again. */
let requested = false;

/**
 * Bring hls.js, a large download most videos need, into the browser's cache before the player
 * imports it. Fetched rather than imported: a browser can remember a failed import until the page
 * reloads, while a failed fetch costs nothing. The build names the file; without one this does
 * nothing.
 */
export function preloadEngine(itemType: string) {
  const url = document.querySelector<HTMLMetaElement>('meta[name="mpx-hls-engine"]')?.content;
  if (requested || url === undefined || !videoTypes.has(itemType)) return;
  if (!browserMediaEnvironment().mseSupported) return;
  requested = true;
  fetch(url)
    .then((response) => response.arrayBuffer())
    .catch(() => {
      requested = false;
    });
}
