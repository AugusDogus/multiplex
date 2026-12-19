import { Result, Schema as S } from "effect";

/**
 * Per-browser conveniences only: a stable Plex client identifier, the last sign-in and the
 * last chosen server.
 * Storage may be unavailable (private mode); every access degrades to "nothing saved".
 */
const Saved = S.Union([
  S.Struct({ mode: S.Literal("Live"), token: S.String }),
  S.Struct({ mode: S.Literal("Emulator"), origin: S.String, token: S.String }),
]);
export type SavedSession = typeof Saved.Type;

const decodeSaved = S.decodeUnknownResult(S.fromJsonString(Saved));
const keys = {
  clientId: "mpx.clientId",
  session: "mpx.session",
  server: "mpx.server",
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
    // Storage blocked: the app still works, it just forgets on reload.
  }
}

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
  /** Machine identifier of the server last chosen in the switcher. */
  server: () => read(keys.server) ?? undefined,
  saveServer: (machineIdentifier: string | null) => write(keys.server, machineIdentifier),
} as const;
