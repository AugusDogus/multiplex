/** What App shows first: the saved sign-in, and the page it opens on. */
import type { Pin } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient, type WebClient } from "../client/index";
import type { Problem } from "../client/problem";
import type { Waiting } from "./Reach";
import { Reaching } from "./reconnect";
import { CatalogCache, type Ready } from "./catalogCache";
import { EmulatorSwitch } from "./emulatorSwitch";
import type { Unreached } from "./openAccount";
import { Route } from "./router";
import { type CatalogSnapshot, type SavedSession, Storage } from "./storage";
import { currentRoute } from "./addressBar";
import { PendingAuth } from "./pendingAuth";

export type Screen =
  | { readonly kind: "Connect"; readonly error: Problem | null }
  /** Back from Plex's sign-in page. */
  | { readonly kind: "Returning" }
  /** A PIN to approve by hand, on the emulator. */
  | {
      readonly kind: "Linking";
      readonly client: WebClient;
      readonly pin: Pin;
    }
  /** Signed in with nothing to show yet: a skeleton, then why the server cannot be reached. */
  | {
      readonly kind: "Reaching";
      readonly client: WebClient;
      readonly token: string;
      readonly state: Reaching<Unreached>;
    }
  /** `Cached` paints the last snapshot while the live catalog loads; `Live` is what Plex said. */
  | { readonly kind: "Ready"; readonly ready: Ready; readonly freshness: "Cached" | "Live" };

export function makeClient(endpoints: Endpoints) {
  return createWebClient({ endpoints, identity: ClientIdentity.make(Storage.clientIdentifier()) });
}

export const endpointsOf = (saved: SavedSession) =>
  saved.mode === "Live" ? Endpoints.live() : Endpoints.emulator(saved.origin);

/** The saved sign-in, unless it is for an emulator that this build does not talk to. */
export function savedSession(): SavedSession | undefined {
  const saved = Storage.session();
  const usable =
    saved?.mode !== "Emulator" ||
    (EmulatorSwitch.available && EmulatorSwitch.local(saved.origin) !== undefined);
  return usable ? saved : undefined;
}

export const rejectedSignIn: Problem = {
  title: "Plex signed you out",
  text: "Plex no longer accepts this browser's saved sign-in. Nothing on your server changed. Sign in again to continue.",
};

export function save(endpoints: Endpoints, token: string) {
  Storage.saveSession(
    endpoints.kind === "Live"
      ? { mode: "Live", token }
      : { mode: "Emulator", origin: endpoints.origin, token },
  );
}

/**
 * The first frame, decided synchronously from storage so a signed-in reload never paints the
 * Connect screen: the cached catalog when there is one, else what it connects to.
 */
export function boot(): Screen {
  const saved = savedSession();
  if (saved === undefined)
    return PendingAuth.saved() === undefined
      ? { kind: "Connect", error: null }
      : { kind: "Returning" };
  const client = makeClient(endpointsOf(saved));
  const snapshot = CatalogCache.last(client.ctx.endpoints, saved.token);
  // A link to another server must not show this one's things under the same numbers.
  // A server with a token of its own shows as soon as plex.tv has given that.
  if (snapshot?.access !== "Account" || !isWanted(snapshot))
    return { kind: "Reaching", client, token: saved.token, state: Reaching.first };
  const ready = CatalogCache.restore(client, saved.token, snapshot, saved.token);
  return { kind: "Ready", ready, freshness: "Cached" };
}

/** Whether the page to open is on the server of the snapshot. */
export function isWanted({ server }: CatalogSnapshot) {
  const linked = Route.server(currentRoute());
  return linked === undefined || linked === server.machineIdentifier;
}

/** Whom and what the first page waits for. A link's own server has no name yet. */
export function waitingFor(remembered: ReturnType<typeof Storage.remembered>): Waiting {
  const linked = Route.server(currentRoute());
  if (remembered === undefined) return {};
  return linked === undefined || linked === Storage.server()
    ? remembered
    : { user: remembered.user };
}
