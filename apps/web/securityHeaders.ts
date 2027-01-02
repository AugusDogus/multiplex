import { createHash } from "node:crypto";

/** What a build made for the emulator says in its page. See `EmulatorSwitch`. */
export const emulatorMark = '<meta name="mpx-emulator"';

/** The hash that lets one inline script of the page run, such as the one that picks the theme. */
const scriptHashes = (page: string) =>
  Array.from(
    page.matchAll(/<script>([\s\S]*?)<\/script>/g),
    ([, script = ""]) => `'sha256-${createHash("sha256").update(script).digest("base64")}'`,
  );

/**
 * What the page may load and talk to. Only scripts of the build run, so text from a server that
 * ends up in the page can never read the Plex sign-in.
 *
 * - `connect-src https:` is wide on purpose: a Plex server may answer at its owner's own domain,
 *   and plex.tv is what says where. Everything else the app asks (plex.tv and its subdomains,
 *   *.plex.direct on any port, Open VSX for themes) is HTTPS too. Plain HTTP servers are refused.
 * - `wss:` is only for Watch Together, on the hosts `Together.syncplayUrl` accepts.
 * - `img-src https:` is artwork that Plex hosts elsewhere; the server's own arrives as `blob:`.
 * - `media-src` is the front door's clip and direct play from the server; HLS and subtitles arrive
 *   as `blob:`.
 * - `worker-src`: the service worker is this site's own, and hls.js unpacks a stream in a `blob:`.
 */
function contentSecurityPolicy(page: string) {
  // Its address may be any port here, and CSP cannot name [::1].
  const emulator = page.includes(emulatorMark) ? ["http:", "ws:"] : [];
  const directives: Readonly<Record<string, readonly string[]>> = {
    "default-src": ["'none'"],
    "script-src": ["'self'", ...scriptHashes(page)],
    "style-src": ["'self'"],
    "font-src": ["'self'"],
    "img-src": ["'self'", "data:", "blob:", "https:", ...emulator],
    "media-src": ["'self'", "blob:", "https:", ...emulator],
    "worker-src": ["'self'", "blob:"],
    "connect-src": [
      "'self'",
      "https:",
      "wss://*.plex.tv:*",
      "wss://*.syncplay.plex.services:*",
      ...emulator,
    ],
    "base-uri": ["'none'"],
    "form-action": ["'none'"],
    "frame-ancestors": ["'none'"],
  };
  return Object.entries(directives)
    .map(([name, sources]) => `${name} ${sources.join(" ")}`)
    .join("; ");
}

/** Headers for every answer, given the build's `index.html`. */
export const securityHeaders = (page: string) =>
  ({
    "content-security-policy": contentSecurityPolicy(page),
    // Browsers ignore it over plain HTTP, so it does not get in the way of self-hosting on a LAN.
    "strict-transport-security": "max-age=31536000",
    "permissions-policy":
      "camera=(), microphone=(), geolocation=(), payment=(), usb=(), midi=(), display-capture=()",
    "x-content-type-options": "nosniff",
    // For browsers that do not know `frame-ancestors`.
    "x-frame-options": "DENY",
    "referrer-policy": "strict-origin-when-cross-origin",
  }) as const;
