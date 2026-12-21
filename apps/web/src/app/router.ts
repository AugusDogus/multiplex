import { Result, Schema as S } from "effect";
import { MediaKind } from "../client/library";

/**
 * Every address the web app answers, as one value. The address bar is the source of truth for
 * the page: Back/Forward and reloads restore it, and in-app navigation writes it.
 *
 * - `/` Home
 * - `/library` the Library, on the first kind the server has
 * - `/library/:kind` the Library on one kind (`movies`, `tv`, `music`, `live-tv`, `photos`)
 * - `/library?section=:key` the Library on one library section, by its Plex section key
 * - `/rooms` Watch Together rooms
 * - `/item/:ratingKey` an item's details
 * - `/watch/:ratingKey` solo playback
 * - `/room/:roomId` a Watch Together room; `/r/:roomId` and `?roomId=` (companion and shared
 *   invite links) parse to the same route
 *
 * Keys follow the companion's room-id pattern, so nothing else from the URL is ever acted on.
 */
export type Route =
  | { readonly kind: "Home" }
  /** `media` is `null` at bare `/library`: the app shows the first kind the server has. */
  | { readonly kind: "Library"; readonly media: MediaKind | null }
  /** One library section by its Plex key (a pinned library, or any section's tab). */
  | { readonly kind: "Section"; readonly sectionKey: string }
  | { readonly kind: "Rooms" }
  | { readonly kind: "Item"; readonly ratingKey: string }
  | { readonly kind: "Watch"; readonly ratingKey: string }
  | { readonly kind: "Room"; readonly roomId: string };

const keyPattern = /^[A-Za-z0-9_-]{1,128}$/;
const keyedPath = /^\/(item|watch|room|r)\/([^/]+)\/?$/;
const libraryPath = /^\/library(?:\/([^/]+))?\/?$/;
const roomsPath = /^\/rooms\/?$/;

/** URL segment for each media kind; kebab-case so addresses read naturally. */
const kindSlugs = {
  movies: "movies",
  tv: "tv",
  music: "music",
  liveTv: "live-tv",
  photos: "photos",
} as const satisfies Record<MediaKind, string>;

const kindOfSlug = (slug: string): MediaKind | undefined =>
  MediaKind.all.find((kind) => kindSlugs[kind] === slug);

function library(slug: string | undefined, section: string | null): Route | undefined {
  if (slug === undefined)
    return section !== null && isKey(section)
      ? { kind: "Section", sectionKey: section }
      : { kind: "Library", media: null };
  const media = kindOfSlug(slug);
  return media === undefined ? undefined : { kind: "Library", media };
}

const decodeSegment = (segment: string) => {
  try {
    return decodeURIComponent(segment);
  } catch {
    return undefined;
  }
};

const isKey = (value: string | undefined): value is string =>
  value !== undefined && keyPattern.test(value);

function keyed(prefix: string, key: string): Route | undefined {
  switch (prefix) {
    case "item":
      return { kind: "Item", ratingKey: key };
    case "watch":
      return { kind: "Watch", ratingKey: key };
    case "room":
    case "r":
      return { kind: "Room", roomId: key };
    default:
      return undefined;
  }
}

/** How deep into this tab's in-app history an entry is, kept in `history.state`. */
const Depth = S.Struct({ mpxDepth: S.Int });
const decodeDepth = S.decodeUnknownResult(Depth);
const home: Route = { kind: "Home" };

export const Route = {
  home,

  /** The route an address names, or `undefined` for an address the app has no page for. */
  parse: (href: string): Route | undefined => {
    if (!URL.canParse(href)) return undefined;
    const url = new URL(href);
    const roomId = url.searchParams.get("roomId");
    if (roomId !== null && isKey(roomId)) return { kind: "Room", roomId };
    if (url.pathname === "/" || url.pathname === "") return Route.home;
    if (roomsPath.test(url.pathname)) return { kind: "Rooms" };
    const shelf = libraryPath.exec(url.pathname);
    if (shelf) return library(shelf[1], url.searchParams.get("section"));
    const match = keyedPath.exec(url.pathname);
    const prefix = match?.[1];
    const key = match?.[2] === undefined ? undefined : decodeSegment(match[2]);
    return prefix !== undefined && isKey(key) ? keyed(prefix, key) : undefined;
  },

  /** The canonical address of a route; `parse(format(r))` is `r` for every valid route. */
  format: (route: Route): string => {
    switch (route.kind) {
      case "Home":
        return "/";
      case "Library":
        return route.media === null ? "/library" : `/library/${kindSlugs[route.media]}`;
      case "Section":
        return `/library?${new URLSearchParams({ section: route.sectionKey })}`;
      case "Rooms":
        return "/rooms";
      case "Item":
        return `/item/${encodeURIComponent(route.ratingKey)}`;
      case "Watch":
        return `/watch/${encodeURIComponent(route.ratingKey)}`;
      case "Room":
        return `/room/${encodeURIComponent(route.roomId)}`;
    }
  },

  /** The absolute link someone else can open, for example a room invite. */
  href: (route: Route, origin: string) => new URL(Route.format(route), origin).href,

  same: (a: Route, b: Route) => Route.format(a) === Route.format(b),

  /** In-app history depth of an entry; entries the app did not write (first load) are 0. */
  depth: (state: unknown) => {
    const decoded = decodeDepth(state);
    return Result.isSuccess(decoded) ? Math.max(0, decoded.success.mpxDepth) : 0;
  },

  state: (depth: number) => ({ mpxDepth: depth }),
} as const;
