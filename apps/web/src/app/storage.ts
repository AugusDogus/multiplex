import { Result, Schema as S } from "effect";
import { LibraryPivots } from "../client/browse";
import { MediaItem, MediaKind } from "../client/library";
import { PinnedSource } from "../client/pinnedSources";
import { CaptionSize } from "../components/ui/captionSize";
import { PlaybackPreferences, Preferences } from "../client/playbackPreferences";
import { WatchlistEntry } from "../client/watchlist";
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

/**
 * What the Home screen needs to paint before Plex answers: who is signed in, which server was
 * verified and what was on its shelves. Display data only: no token appears in it, and the
 * server's access token is restored from the saved session (see `cachedCatalog`). Version 1
 * snapshots carried no session fingerprint and are never restored.
 */
const CachedCatalog = S.Struct({
  version: S.Literal(2),
  scope: Scope,
  session: S.String,
  user: S.Struct({
    id: S.Int,
    uuid: S.String,
    username: S.String,
    title: S.String,
    thumb: S.optionalKey(S.String),
  }),
  server: S.Struct({
    name: S.String,
    machineIdentifier: S.String,
    uri: S.String,
    local: S.Boolean,
    relay: S.Boolean,
  }),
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
});
type CachedCatalog = typeof CachedCatalog.Type;
export type CatalogSnapshot = Omit<CachedCatalog, "version" | "scope" | "session">;

const decodeSaved = S.decodeUnknownResult(S.fromJsonString(Saved));
const decodeCatalog = S.decodeUnknownResult(S.fromJsonString(CachedCatalog));
const PendingAuth = S.Struct({ id: S.Int, code: S.String });
export type PendingAuth = typeof PendingAuth.Type;
/** Whose sign-in is saved and where it opens, to name both before Plex answers. */
const Remembered = S.Struct({ user: S.String, server: S.String });
type Remembered = typeof Remembered.Type;
const decodeRemembered = S.decodeUnknownResult(S.fromJsonString(Remembered));
const decodePlayback = S.decodeUnknownResult(S.fromJsonString(PlaybackPreferences));
/** How loud the players are, and whether they are muted. */
const Sound = S.Struct({
  level: S.Finite.check(S.isBetween({ minimum: 0, maximum: 1 })),
  muted: S.Boolean,
});
type Sound = typeof Sound.Type;
const decodeSound = S.decodeUnknownResult(S.fromJsonString(Sound));
const decodePendingAuth = S.decodeUnknownResult(S.fromJsonString(PendingAuth));

type SectionRoute = Extract<Route, { readonly kind: "Section" }>;

const keys = {
  clientId: "mpx.clientId",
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
  pendingAuth: "mpx.pendingAuth",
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

const sameScope = (a: CatalogScope, b: CatalogScope) =>
  a.mode === "Live" ? b.mode === "Live" : b.mode === "Emulator" && a.origin === b.origin;

export const CatalogScope = {
  of: (session: SavedSession): CatalogScope =>
    session.mode === "Live" ? { mode: "Live" } : { mode: "Emulator", origin: session.origin },
} as const;

export const Storage = {
  clientIdentifier: () => {
    const existing = read(keys.clientId);
    if (existing) return existing;
    const created = crypto.randomUUID();
    write(keys.clientId, created);
    return created;
  },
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
    const entry: CachedCatalog = { version: 2, scope, session, ...snapshot };
    const json = JSON.stringify(entry);
    const leaks =
      json.includes("X-Plex-Token") || secrets.some((s) => s.length > 0 && json.includes(s));
    if (leaks) {
      write(keys.catalog, null);
      return "Refused";
    }
    write(keys.catalog, json);
    return "Saved";
  },
  /** Sign-out, a rejected token or a profile switch: the snapshot no longer describes the truth. */
  clearCachedCatalog: () => write(keys.catalog, null),
  /** Sign-out: the sign-in, its server choice and its catalog snapshot all go together. */
  pendingAuth: (): PendingAuth | undefined => {
    try {
      const raw = sessionStorage.getItem(keys.pendingAuth);
      if (!raw) return undefined;
      const decoded = decodePendingAuth(raw);
      return Result.isSuccess(decoded) ? decoded.success : undefined;
    } catch {
      return undefined;
    }
  },
  /** Whether it was kept. */
  savePendingAuth: (pending: PendingAuth | null): boolean => {
    try {
      if (pending === null) sessionStorage.removeItem(keys.pendingAuth);
      else sessionStorage.setItem(keys.pendingAuth, JSON.stringify(pending));
      return true;
    } catch {
      return false;
    }
  },
  forget: () => {
    write(keys.session, null);
    write(keys.server, null);
    write(keys.remembered, null);
    write(keys.catalog, null);
  },
} as const;
