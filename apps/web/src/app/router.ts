import { Result, Schema as S } from "effect";
import { BrowseQuery, LibraryPivot } from "../client/browse";
import { type Collection, MediaKind } from "../client/library";

/**
 * Every address the web app answers, as one value. The address bar is the source of truth for
 * the page: Back/Forward and reloads restore it, and in-app navigation writes it.
 *
 * - `/` Home
 * - `/library` the Library, on the first kind the server has
 * - `/library/:kind` the Library on one kind (`movies`, `tv`, `music`, `live-tv`, `photos`)
 * - `/library?section=:key` the Library on one library section, by its Plex section key; `&pivot=`
 *   picks its tab, and `&sort=`, `&type=` and any filter narrow the Library tab
 * - `/hub?key=:key&title=:title` everything in one Home row
 * - `/collection/:ratingKey?title=:title` the items in one collection
 * - `/playlist/:ratingKey?title=:title` the items in one playlist
 * - `/person/:id?name=:name` what one member of a cast is in
 * - `/watchlist` the whole Plex watchlist
 * - `/rooms` Watch Together rooms
 * - `/search` Search, which phones have as a page and wide windows as a palette
 * - `/server` who watches on a server, for its owner; `?tab=history`, with `&person=` and
 *   `&section=`, is what was played, and `?tab=top`, with `&days=`, what was played most
 * - `/settings` or `/settings/appearance` Appearance; `/settings/playback` Playback;
 *   `/settings/account` the profile, the server and the Plex account
 * - `/item/:ratingKey` an item's details
 * - `/watch/:ratingKey` solo playback
 *
 * Section, row, collection, playlist, person, item and playback addresses name their server with `&server=`, its
 * machine identifier, because every server numbers its own things from 1. Without it they mean
 * Home's server, as do the pages that name none. A library by its kind names one when it is on
 * another. The format is shared with the other apps: see `spec/links.md`.
 *
 * - `/room/:roomId` a Watch Together room; `/r/:roomId` and `?roomId=` parse to the same route
 */
type CollectionAbout = Pick<Collection, "thumb" | "art" | "summary">;

export type Route =
  | { readonly kind: "Home" }
  | {
      readonly kind: "Library";
      readonly media: MediaKind | null;
      /** Home's server when absent. */
      readonly server?: string;
    }
  | {
      readonly kind: "Section";
      readonly sectionKey: string;
      readonly server?: string;
      /** Which of the library's tabs; Recommended when absent. */
      readonly pivot?: LibraryPivot;
      /** Filters and sort of the Library tab, when the viewer changed them. */
      readonly query?: BrowseQuery;
    }
  /** Everything in one Home row. `key` is the list the server gave for it. */
  | {
      readonly kind: "Hub";
      readonly key: string;
      readonly title: string;
      readonly server?: string;
    }
  /** The items in one collection. */
  | {
      readonly kind: "Collection";
      readonly ratingKey: string;
      readonly title: string;
      /** Its pictures and words, when it was opened from a list. An address does not have them. */
      readonly about?: CollectionAbout | undefined;
      readonly server?: string;
    }
  /** The items in one playlist. */
  | {
      readonly kind: "Playlist";
      readonly ratingKey: string;
      readonly title: string;
      readonly server?: string;
    }
  /** What one member of a cast is in. */
  | {
      readonly kind: "Person";
      readonly id: string;
      readonly name: string;
      /** Known when they were opened from a title. An address does not have it. */
      readonly picture?: string | undefined;
      readonly server?: string;
    }
  /** The whole Plex watchlist. */
  | { readonly kind: "Watchlist" }
  | { readonly kind: "Rooms" }
  | { readonly kind: "Search" }
  | { readonly kind: "Settings"; readonly page: SettingsPage }
  /** What goes on on a server, which only its owner gets to see. */
  | ({ readonly kind: "Server"; readonly server?: string } & ServerTab)
  | { readonly kind: "Item"; readonly ratingKey: string; readonly server?: string }
  | { readonly kind: "Watch"; readonly ratingKey: string; readonly server?: string }
  | { readonly kind: "Room"; readonly roomId: string };

/** The pages of Settings, in the order they are listed. */
export type SettingsPage = "appearance" | "playback" | "account";
export const settingsPages = [
  { page: "appearance", title: "Appearance" },
  { page: "playback", title: "Playback" },
  { page: "account", title: "Account" },
] as const satisfies readonly { readonly page: SettingsPage; readonly title: string }[];

/** A part of the page of a server, and what it is narrowed to. */
export type ServerTab =
  | { readonly tab: "Now" }
  | {
      readonly tab: "History";
      /** The number the server has for somebody; everybody when absent. */
      readonly person?: number;
      /** Every library when absent. */
      readonly sectionKey?: string;
    }
  | { readonly tab: "Top"; readonly days: TopDays };
/** How far back the most played titles go, the usual one second. */
export const topDays = [7, 30, 365] as const;
export type TopDays = (typeof topDays)[number];
export const usualDays: TopDays = 30;

/** The places the shell navigates to by name. */
export type Destination = "Home" | "Library" | "Rooms";

const keyPattern = /^[A-Za-z0-9_-]{1,128}$/;
const keyedPath = /^\/(item|watch|room|r|collection|playlist|person)\/([^/]+)\/?$/;
const libraryPath = /^\/library(?:\/([^/]+))?\/?$/;
const watchlistPath = /^\/watchlist\/?$/;
const roomsPath = /^\/rooms\/?$/;
const searchPath = /^\/search\/?$/;
const serverPath = /^\/server\/?$/;
const hubPath = /^\/hub\/?$/;
/** Lists a server may hand out for a Home row; anything else is not a page. */
const hubKeyPattern = /^\/(?:library|hubs)\/[^\s\\#]{1,512}$/;
const settingsPath = /^\/settings(?:\/([a-z]+))?\/?$/;

const kindSlugs = {
  movies: "movies",
  tv: "tv",
  music: "music",
  liveTv: "live-tv",
  photos: "photos",
} as const satisfies Record<MediaKind, string>;

const kindOfSlug = (slug: string): MediaKind | undefined =>
  MediaKind.all.find((kind) => kindSlugs[kind] === slug);

const filterName = /^[A-Za-z][A-Za-z0-9.]{0,40}$/;
const own = new Set(["section", "pivot", "type", "sort", "server"]);

/** Tab, filters and sort from a library address; parts that make no sense are left out. */
function section(sectionKey: string, params: URLSearchParams): Route {
  const pivot = LibraryPivot.literals.find((p) => p === params.get("pivot"));
  if (pivot !== "library")
    return {
      kind: "Section",
      sectionKey,
      ...(pivot === undefined || pivot === "recommended" ? {} : { pivot }),
    };
  const type = params.get("type");
  const [sort, direction] = (params.get("sort") ?? "").split(":");
  const filters = Object.fromEntries(
    Array.from(params).filter(([name]) => !own.has(name) && filterName.test(name)),
  );
  const query: BrowseQuery = {
    ...(type !== null && /^\d{1,3}$/.test(type) ? { type } : {}),
    ...(sort !== undefined && filterName.test(sort)
      ? { sort: { key: sort, direction: direction === "desc" ? "desc" : "asc" } }
      : {}),
    filters,
  };
  return {
    kind: "Section",
    sectionKey,
    pivot,
    ...(BrowseQuery.same(query, BrowseQuery.empty) ? {} : { query }),
  };
}

function library(slug: string | undefined, params: URLSearchParams): Route | undefined {
  if (slug === undefined) {
    const key = params.get("section");
    return key !== null && isKey(key) ? section(key, params) : { kind: "Library", media: null };
  }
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

const titleParam = (params: URLSearchParams, fallback: string, name = "title") =>
  params.get(name)?.slice(0, 120) || fallback;

const isKey = (value: string | undefined): value is string =>
  value !== undefined && keyPattern.test(value);

function keyed(prefix: string, key: string, params: URLSearchParams): Route | undefined {
  switch (prefix) {
    case "collection":
      return { kind: "Collection", ratingKey: key, title: titleParam(params, "Collection") };
    case "playlist":
      return { kind: "Playlist", ratingKey: key, title: titleParam(params, "Playlist") };
    case "person":
      return { kind: "Person", id: key, name: titleParam(params, "Cast", "name") };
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

/** Which part of the page of a server; what makes no sense is left out. */
function serverTab(params: URLSearchParams): ServerTab {
  switch (params.get("tab")) {
    case "history": {
      const person = params.get("person") ?? "";
      const sectionKey = params.get("section") ?? undefined;
      return {
        tab: "History",
        ...(/^\d{1,15}$/.test(person) ? { person: Number(person) } : {}),
        ...(isKey(sectionKey) ? { sectionKey } : {}),
      };
    }
    case "top":
      return {
        tab: "Top",
        days: topDays.find((days) => String(days) === params.get("days")) ?? usualDays,
      };
    default:
      return { tab: "Now" };
  }
}

function serverTabParams(route: ServerTab): Record<string, string> {
  switch (route.tab) {
    case "Now":
      return {};
    case "History":
      return {
        tab: "history",
        ...(route.person === undefined ? {} : { person: String(route.person) }),
        ...(route.sectionKey === undefined ? {} : { section: route.sectionKey }),
      };
    case "Top":
      return { tab: "top", ...(route.days === usualDays ? {} : { days: String(route.days) }) };
  }
}

/** The page an address names, whichever server it is on. */
function page(url: URL): Route | undefined {
  const roomId = url.searchParams.get("roomId");
  if (roomId !== null && isKey(roomId)) return { kind: "Room", roomId };
  if (url.pathname === "/" || url.pathname === "") return home;
  if (roomsPath.test(url.pathname)) return { kind: "Rooms" };
  if (searchPath.test(url.pathname)) return { kind: "Search" };
  if (watchlistPath.test(url.pathname)) return { kind: "Watchlist" };
  if (serverPath.test(url.pathname)) return { kind: "Server", ...serverTab(url.searchParams) };
  const settings = settingsPath.exec(url.pathname);
  if (settings) {
    const { 1: name = "appearance" } = settings;
    const named = settingsPages.find((entry) => entry.page === name);
    return named && { kind: "Settings", page: named.page };
  }
  if (hubPath.test(url.pathname)) {
    const key = url.searchParams.get("key") ?? "";
    return hubKeyPattern.test(key)
      ? { kind: "Hub", key, title: titleParam(url.searchParams, "More") }
      : undefined;
  }
  const shelf = libraryPath.exec(url.pathname);
  if (shelf) return library(shelf[1], url.searchParams);
  const match = keyedPath.exec(url.pathname);
  const prefix = match?.[1];
  const key = match?.[2] === undefined ? undefined : decodeSegment(match[2]);
  return prefix !== undefined && isKey(key) ? keyed(prefix, key, url.searchParams) : undefined;
}

/** Something that is on one server, and means something else on another. */
type OnServer = Extract<Route, { readonly server?: string }>;

const isOnServer = (route: Route): route is OnServer => {
  switch (route.kind) {
    case "Library":
    case "Section":
    case "Hub":
    case "Collection":
    case "Playlist":
    case "Person":
    case "Item":
    case "Watch":
    case "Server":
      return true;
    default:
      return false;
  }
};

const serverParam = ({ server }: OnServer): Record<string, string> =>
  server === undefined ? {} : { server };
const serverQuery = (route: OnServer) =>
  route.server === undefined ? "" : `?${new URLSearchParams(serverParam(route))}`;

const Depth = S.Struct({ mpxDepth: S.Int });
const decodeDepth = S.decodeUnknownResult(Depth);
/** Which part of a room an entry of the history shows, once its player has been open. */
type RoomStep = "Lobby" | "Player";
const decodeRoomStep = S.decodeUnknownResult(
  S.Struct({ mpxRoom: S.Literals(["Lobby", "Player"]) }),
);
const home: Route = { kind: "Home" };

export const Route = {
  home,

  parse: (href: string): Route | undefined => {
    if (!URL.canParse(href)) return undefined;
    const url = new URL(href);
    const route = page(url);
    const server = url.searchParams.get("server");
    if (route === undefined || server === null || !isOnServer(route)) return route;
    // A cut-off server must not turn into a link to the same number on another one.
    return isKey(server) ? { ...route, server } : undefined;
  },

  /** `route` on this server; a page that need not name one, such as Home, stays as it is. */
  on: (route: Route, server: string): Route =>
    isOnServer(route) && route.kind !== "Library" ? { ...route, server } : route,

  /** The server an address names, if it names one. */
  server: (route: Route | undefined): string | undefined =>
    route !== undefined && isOnServer(route) ? route.server : undefined,

  format: (route: Route): string => {
    switch (route.kind) {
      case "Home":
        return "/";
      case "Library":
        return `${route.media === null ? "/library" : `/library/${kindSlugs[route.media]}`}${serverQuery(route)}`;
      case "Section":
        return `/library?${new URLSearchParams({
          section: route.sectionKey,
          ...(route.pivot === undefined || route.pivot === "recommended"
            ? {}
            : { pivot: route.pivot }),
          ...(route.query === undefined ? {} : BrowseQuery.params(route.query)),
          ...serverParam(route),
        })}`;
      case "Watchlist":
        return "/watchlist";
      case "Hub":
        return `/hub?${new URLSearchParams({ key: route.key, title: route.title, ...serverParam(route) })}`;
      case "Collection":
        return `/collection/${encodeURIComponent(route.ratingKey)}?${new URLSearchParams({ title: route.title, ...serverParam(route) })}`;
      case "Playlist":
        return `/playlist/${encodeURIComponent(route.ratingKey)}?${new URLSearchParams({ title: route.title, ...serverParam(route) })}`;
      case "Person":
        return `/person/${encodeURIComponent(route.id)}?${new URLSearchParams({ name: route.name, ...serverParam(route) })}`;
      case "Rooms":
        return "/rooms";
      case "Search":
        return "/search";
      case "Settings":
        return `/settings/${route.page}`;
      case "Server": {
        const params = new URLSearchParams({ ...serverTabParams(route), ...serverParam(route) });
        return params.size === 0 ? "/server" : `/server?${params}`;
      }
      case "Item":
        return `/item/${encodeURIComponent(route.ratingKey)}${serverQuery(route)}`;
      case "Watch":
        return `/watch/${encodeURIComponent(route.ratingKey)}${serverQuery(route)}`;
      case "Room":
        return `/room/${encodeURIComponent(route.roomId)}`;
    }
  },

  href: (route: Route, origin: string) => new URL(Route.format(route), origin).href,

  depth: (state: unknown) => {
    const decoded = decodeDepth(state);
    return Result.isSuccess(decoded) ? Math.max(0, decoded.success.mpxDepth) : 0;
  },

  roomStep: (state: unknown): RoomStep | undefined => {
    const decoded = decodeRoomStep(state);
    return Result.isSuccess(decoded) ? decoded.success.mpxRoom : undefined;
  },

  state: (depth: number, step?: RoomStep) => ({
    mpxDepth: depth,
    ...(step === undefined ? {} : { mpxRoom: step }),
  }),
} as const;
