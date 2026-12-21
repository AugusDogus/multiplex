import { Result, Schema as S } from "effect";
import { MediaItem, MediaKind } from "../client/library";
import { PinnedSource } from "../client/pinnedSources";
import { Theme } from "./theme";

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
 * What the Home screen needs to paint before Plex answers: who is signed in, which server was
 * verified and what was on its shelves. Display data only: no token appears in it, and the
 * server's access token is restored from the saved session (see `cachedCatalog`).
 */
const CachedCatalog = S.Struct({
  version: S.Literal(1),
  scope: Scope,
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
  /** Absent in snapshots saved before pins were synced. */
  pinned: S.optionalKey(S.Array(PinnedSource)),
});
type CachedCatalog = typeof CachedCatalog.Type;
export type CatalogSnapshot = Omit<CachedCatalog, "version" | "scope">;

const decodeSaved = S.decodeUnknownResult(S.fromJsonString(Saved));
const decodeTheme = S.decodeUnknownResult(S.Literals(Theme.all));
const decodeCatalog = S.decodeUnknownResult(S.fromJsonString(CachedCatalog));
const keys = {
  clientId: "mpx.clientId",
  session: "mpx.session",
  server: "mpx.server",
  catalog: "mpx.catalog",
  theme: "mpx.theme",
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
  /** The appearance last picked in Settings; anything unknown reads as following the system. */
  theme: (): Theme => {
    const decoded = decodeTheme(read(keys.theme));
    return Result.isSuccess(decoded) ? decoded.success : "system";
  },
  saveTheme: (theme: Theme) => write(keys.theme, theme === "system" ? null : theme),
  /** Machine identifier of the server last chosen in the switcher. */
  server: () => read(keys.server) ?? undefined,
  saveServer: (machineIdentifier: string | null) => write(keys.server, machineIdentifier),

  /**
   * The last verified catalog for this sign-in, as a hint to paint Home on the first frame.
   * Anything malformed, from an older version or from another sign-in reads as absent; the live
   * probe always wins once it lands.
   */
  cachedCatalog: (scope: CatalogScope): CatalogSnapshot | undefined => {
    const raw = read(keys.catalog);
    if (raw === null) return undefined;
    const decoded = decodeCatalog(raw);
    if (Result.isFailure(decoded)) {
      write(keys.catalog, null);
      return undefined;
    }
    const { scope: saved, user, server, libraries, continueWatching, pinned } = decoded.success;
    return sameScope(saved, scope)
      ? { user, server, libraries, continueWatching, ...(pinned === undefined ? {} : { pinned }) }
      : undefined;
  },
  /**
   * Saves a snapshot unless it would persist a secret: any of `secrets` (the session and server
   * tokens) or a Plex token parameter anywhere in the payload means nothing is written.
   */
  saveCachedCatalog: (
    scope: CatalogScope,
    snapshot: CatalogSnapshot,
    secrets: readonly string[],
  ): "Saved" | "Refused" => {
    const entry: CachedCatalog = { version: 1, scope, ...snapshot };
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
  forget: () => {
    write(keys.session, null);
    write(keys.server, null);
    write(keys.catalog, null);
  },
} as const;
