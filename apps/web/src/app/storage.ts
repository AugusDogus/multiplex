import { Result, Schema as S } from "effect";
import { LibraryPivots } from "../client/browse";
import { type Channel, MediaItem, MediaKind } from "../client/library";
import { PinnedSource } from "../client/pinnedSources";
import { CaptionSize } from "../components/ui/captionSize";
import { PlaybackPreferences, Preferences } from "../client/playbackPreferences";
import { Room } from "../client/together";
import { WatchlistEntry } from "../client/watchlist";
import { clientIdentifier } from "./clientId";
import { Route } from "./router";

/**
 * Per-browser conveniences only: a stable Plex client identifier, the last sign-in, the last
 * chosen server and a display snapshot of the last catalog.
 * Storage may be unavailable (private mode); every access degrades to "nothing saved".
 */
const Saved = S.Union([
  S.Struct({ mode: S.Literal("Live"), token: S.String }),
  S.Struct({ mode: S.Literal("Emulator"), origin: S.String, token: S.String }),
]);
export type SavedSession = typeof Saved.Type;

/** Which sign-in a catalog snapshot belongs to: the endpoints, never the token. */
const Scope = S.Union([
  S.Struct({ mode: S.Literal("Live") }),
  S.Struct({ mode: S.Literal("Emulator"), origin: S.String }),
]);
export type CatalogScope = typeof Scope.Type;

/**
 * Which account a catalog snapshot belongs to, without the token: a 64-bit FNV-1a digest of
 * it, so a snapshot is only ever restored under the sign-in that saved it.
 */
export type SessionFingerprint = string;

export const SessionFingerprint = {
  of: (token: string): SessionFingerprint => {
    const prime = 0x100000001b3n;
    const mask = 0xffffffffffffffffn;
    let hash = 0xcbf29ce484222325n;
    for (const byte of new TextEncoder().encode(token))
      hash = ((hash ^ BigInt(byte)) * prime) & mask;
    return hash.toString(16).padStart(16, "0");
  },
} as const;

const KeptServer = S.Struct({
  name: S.String,
  machineIdentifier: S.String,
  uri: S.String,
  local: S.Boolean,
  relay: S.Boolean,
  /** Absent in those saved before this was kept. */
  owned: S.optionalKey(S.Boolean),
});

const KeptChannel: S.Codec<Channel> = S.Struct({
  id: S.String,
  title: S.String,
  epgIdentifier: S.optionalKey(S.String),
  tuning: S.optionalKey(S.Struct({ dvrKey: S.String, channelIdentifier: S.String })),
  gridKey: S.optionalKey(S.String),
  callSign: S.optionalKey(S.String),
  vcn: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});

/**
 * What the Home screen needs to paint before Plex answers: who is signed in, which server was
 * verified and what was on its shelves. Display data only: no token appears in it. A server either
 * takes the token of the saved session, or has one that plex.tv gives again at each start (see
 * `access`). Version 1 snapshots carried no session fingerprint and version 2 none of that, and
 * neither is ever restored.
 */
const CachedCatalog = S.Struct({
  version: S.Literal(3),
  scope: Scope,
  session: S.String,
  user: S.Struct({
    id: S.Int,
    uuid: S.String,
    username: S.String,
    title: S.String,
    thumb: S.optionalKey(S.String),
    restricted: S.optionalKey(S.NullOr(S.Boolean)),
  }),
  server: KeptServer,
  /** Whose token the server takes: the account's, or one of its own that is not kept here. */
  access: S.Literals(["Account", "Server"]),
  libraries: S.Array(
    S.Struct({
      kind: S.Literals(MediaKind.all),
      section: S.Struct({ key: S.String, type: S.String, title: S.String }),
      items: S.Array(MediaItem),
    }),
  ),
  continueWatching: S.Array(MediaItem),
  /** Absent in snapshots saved before Home showed the server's own rows. */
  hubs: S.optionalKey(
    S.Array(
      S.Struct({
        id: S.String,
        title: S.String,
        key: S.optionalKey(S.String),
        items: S.Array(MediaItem),
      }),
    ),
  ),
  /** Absent in snapshots saved before pins were synced. */
  pinned: S.optionalKey(S.Array(PinnedSource)),
  /** Absent when the server did not name them. */
  pivots: S.optionalKey(LibraryPivots),
  /** Absent in snapshots saved before watchlist caching. */
  watchlist: S.optionalKey(S.Array(WatchlistEntry)),
  /** Absent in snapshots saved before Home opened with them, as are the next two. */
  rooms: S.optionalKey(S.Array(Room)),
  channels: S.optionalKey(S.Array(KeptChannel)),
  /** Every server of the account, when there are others than Home's. */
  servers: S.optionalKey(S.Array(KeptServer)),
  /** What was begun on other servers. They get their tokens from plex.tv at each start. */
  begunElsewhere: S.optionalKey(
    S.Array(S.Struct({ server: KeptServer, items: S.Array(MediaItem) })),
  ),
});
type CachedCatalog = typeof CachedCatalog.Type;
export type CatalogSnapshot = Omit<CachedCatalog, "version" | "scope" | "session">;

const decodeSaved = S.decodeUnknownResult(S.fromJsonString(Saved));
const decodeCatalog = S.decodeUnknownResult(S.fromJsonString(CachedCatalog));
/** Whose sign-in is saved and where it opens, to name both before Plex answers. */
const Remembered = S.Struct({
  user: S.String,
  server: S.String,
  /** The profile, for what this browser keeps of it. */
  uuid: S.optionalKey(S.String),
});
export type Remembered = typeof Remembered.Type;
const decodeRemembered = S.decodeUnknownResult(S.fromJsonString(Remembered));
const decodePlayback = S.decodeUnknownResult(S.fromJsonString(PlaybackPreferences));
/** How loud the players are, and whether they are muted. */
const Sound = S.Struct({
  level: S.Finite.check(S.isBetween({ minimum: 0, maximum: 1 })),
  muted: S.Boolean,
});
type Sound = typeof Sound.Type;
const decodeSound = S.decodeUnknownResult(S.fromJsonString(Sound));

const decodeSearches = S.decodeUnknownResult(
  S.fromJsonString(S.Record(S.String, S.Array(S.String))),
);
/** What was searched for, by the profile that did. */
function searches(): Readonly<Record<string, readonly string[]>> {
  const raw = read(keys.recentSearches);
  const decoded = raw === null ? undefined : decodeSearches(raw);
  return decoded !== undefined && Result.isSuccess(decoded) ? decoded.success : {};
}

type SectionRoute = Extract<Route, { readonly kind: "Section" }>;

const keys = {
  session: "mpx.session",
  server: "mpx.server",
  remembered: "mpx.remembered",
  library: "mpx.library",
  catalog: "mpx.catalog",
  autoPlay: "mpx.autoPlay",
  playback: "mpx.playback",
  sound: "mpx.sound",
  speed: "mpx.speed",
  chosenTracks: "mpx.chosenTracks",
  captionSize: "mpx.captionSize",
  unsentPlaces: "mpx.unsentPlaces",
  recentSearches: "mpx.recentSearches",
} as const;

function read(key: string) {
  try {
    return localStorage.getItem(key);
  } catch {
    return null;
  }
}

function write(key: string, value: string | null) {
  try {
    if (value === null) localStorage.removeItem(key);
    else localStorage.setItem(key, value);
  } catch {
    // Storage blocked or full: the app still works, it just forgets on reload.
  }
}

/** Videos to remember picked tracks for, newest last. */
const chosenLimit = 500;
const chosenTracks = (): readonly string[] =>
  (read(keys.chosenTracks) ?? "").split("\n").filter((video) => video !== "");

/** The last Home of each profile that was here before the one that is signed in. */
const otherCatalog = (profile: string) => `${keys.catalog}.${profile}`;
function otherCatalogs(): readonly string[] {
  try {
    return Array.from(
      { length: localStorage.length },
      (_, at) => localStorage.key(at) ?? "",
    ).filter((key) => key.startsWith(otherCatalog("")));
  } catch {
    return [];
  }
}

const sameScope = (a: CatalogScope, b: CatalogScope) =>
  a.mode === "Live" ? b.mode === "Live" : b.mode === "Emulator" && a.origin === b.origin;

export const Storage = {
  clientIdentifier,
  session: (): SavedSession | undefined => {
    const raw = read(keys.session);
    if (raw === null) return undefined;
    const decoded = decodeSaved(raw);
    return Result.isSuccess(decoded) ? decoded.success : undefined;
  },
  saveSession: (session: SavedSession | null) =>
    write(keys.session, session === null ? null : JSON.stringify(session)),
  /** Whether the next episode plays on its own when one ends. */
  autoPlay: () => read(keys.autoPlay) !== "off",
  saveAutoPlay: (on: boolean) => write(keys.autoPlay, on ? null : "off"),
  /** What titles start with in this browser, from the Playback page in Settings. */
  playback: (): PlaybackPreferences => {
    const raw = read(keys.playback);
    const decoded = raw === null ? undefined : decodePlayback(raw);
    return decoded !== undefined && Result.isSuccess(decoded)
      ? decoded.success
      : Preferences.standard;
  },
  savePlayback: (preferences: PlaybackPreferences) =>
    write(keys.playback, JSON.stringify(preferences)),
  /** How loud the last player was. */
  sound: (): Sound => {
    const raw = read(keys.sound);
    const decoded = raw === null ? undefined : decodeSound(raw);
    return decoded !== undefined && Result.isSuccess(decoded)
      ? decoded.success
      : { level: 1, muted: false };
  },
  saveSound: ({ level, muted }: Sound) => write(keys.sound, JSON.stringify({ level, muted })),
  /** The speed last picked for a film or an episode, if one was. */
  speed: () => {
    const raw = read(keys.speed);
    return raw === null ? undefined : Number(raw);
  },
  saveSpeed: (rate: number) => write(keys.speed, rate === 1 ? null : String(rate)),
  /**
   * Whether the viewer picked tracks for this video in the player. Plex has them then, and the
   * Playback settings leave the video alone.
   */
  hasChosenTracks: (machineIdentifier: string, partId: number) =>
    chosenTracks().includes(`${machineIdentifier}/${partId}`),
  rememberChosenTracks: (machineIdentifier: string, partId: number) => {
    const video = `${machineIdentifier}/${partId}`;
    const others = chosenTracks().filter((chosen) => chosen !== video);
    write(keys.chosenTracks, [...others, video].slice(-chosenLimit).join("\n"));
  },
  captionSize: (): CaptionSize => CaptionSize.parse(read(keys.captionSize)) ?? CaptionSize.standard,
  saveCaptionSize: (size: CaptionSize) => write(keys.captionSize, size),
  /** What `UnsentPlaces` keeps, as it wrote it. */
  unsentPlaces: () => read(keys.unsentPlaces),
  saveUnsentPlaces: (places: string | null) => write(keys.unsentPlaces, places),
  /** What this profile searched for in this browser, the latest first. */
  recentSearches: (profile: string): readonly string[] => searches()[profile] ?? [],
  saveRecentSearches: (profile: string, recent: readonly string[]) =>
    write(keys.recentSearches, JSON.stringify({ ...searches(), [profile]: recent })),
  /** Machine identifier of the server last browsed, which the next start opens. */
  server: () => read(keys.server) ?? undefined,
  saveServer: (machineIdentifier: string | null) => write(keys.server, machineIdentifier),
  remembered: (): Remembered | undefined => {
    const raw = read(keys.remembered);
    if (raw === null) return undefined;
    const decoded = decodeRemembered(raw);
    return Result.isSuccess(decoded) ? decoded.success : undefined;
  },
  saveRemembered: (remembered: Remembered | null) =>
    write(keys.remembered, remembered === null ? null : JSON.stringify(remembered)),
  /** The library last open, with its server, tab, filters and sort. */
  library: (): (SectionRoute & { readonly server: string }) | undefined => {
    const route = Route.parse(`https://library${read(keys.library) ?? ""}`);
    return route?.kind === "Section" && route.server !== undefined
      ? { ...route, server: route.server }
      : undefined;
  },
  saveLibrary: (machineIdentifier: string, route: SectionRoute) =>
    write(keys.library, Route.format({ ...route, server: machineIdentifier })),

  /**
   * The last verified catalog for this sign-in, as a hint to paint Home on the first frame.
   * Anything malformed, from an older version, another endpoint or another account (a
   * different `session` fingerprint) reads as absent; the live probe always wins once it lands.
   */
  cachedCatalog: (
    scope: CatalogScope,
    session: SessionFingerprint,
  ): CatalogSnapshot | undefined => {
    const raw = read(keys.catalog);
    if (raw === null) return undefined;
    const decoded = decodeCatalog(raw);
    if (Result.isFailure(decoded)) {
      write(keys.catalog, null);
      return undefined;
    }
    const { version: _, scope: saved, session: owner, ...snapshot } = decoded.success;
    return sameScope(saved, scope) && owner === session ? snapshot : undefined;
  },
  /**
   * Saves a snapshot unless it would persist a secret: any of `secrets` (the session and server
   * tokens) or a Plex token parameter anywhere in the payload means nothing is written.
   */
  saveCachedCatalog: (
    scope: CatalogScope,
    session: SessionFingerprint,
    snapshot: CatalogSnapshot,
    secrets: readonly string[],
  ): "Saved" | "Refused" => {
    const entry: CachedCatalog = { version: 3, scope, session, ...snapshot };
    const json = JSON.stringify(entry);
    const leaks =
      json.includes("X-Plex-Token") || secrets.some((s) => s.length > 0 && json.includes(s));
    if (leaks) {
      write(keys.catalog, null);
      return "Refused";
    }
    write(keys.catalog, json);
    // Without room for it, those of the others give way.
    if (read(keys.catalog) !== json) {
      for (const key of otherCatalogs()) write(key, null);
      write(keys.catalog, json);
    }
    return "Saved";
  },
  /**
   * Another profile of the same Plex Home signs in with `session`. The last Home of the one that
   * leaves is put away for when it is back, and that of `profile` is taken out again.
   */
  switchCatalog: (profile: string | undefined, session: SessionFingerprint) => {
    const raw = read(keys.catalog);
    const leaving = raw === null ? undefined : decodeCatalog(raw);
    const back = profile === undefined ? null : read(otherCatalog(profile));
    const returning = back === null ? undefined : decodeCatalog(back);
    write(keys.catalog, null);
    if (profile !== undefined) write(otherCatalog(profile), null);
    if (leaving !== undefined && Result.isSuccess(leaving))
      write(otherCatalog(leaving.success.user.uuid), JSON.stringify(leaving.success));
    if (returning !== undefined && Result.isSuccess(returning))
      write(keys.catalog, JSON.stringify({ ...returning.success, session }));
  },
  /** Sign-out: the sign-in and everything that was kept for it go together. */
  forget: () => {
    write(keys.session, null);
    write(keys.server, null);
    write(keys.library, null);
    write(keys.remembered, null);
    write(keys.catalog, null);
    for (const key of otherCatalogs()) write(key, null);
    write(keys.unsentPlaces, null);
    write(keys.recentSearches, null);
  },
} as const;
