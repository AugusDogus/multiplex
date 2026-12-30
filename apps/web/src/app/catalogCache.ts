import type { Session } from "../client/auth";
import type { Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Catalog } from "./Home";
import {
  type CatalogScope,
  type CatalogSnapshot,
  type SavedSession,
  SessionFingerprint,
  Storage,
} from "./storage";

/** A signed-in browser with a verified server to browse. */
export type Ready = {
  readonly client: WebClient;
  readonly session: Session;
  /** Every verified server, owned first; `catalog.server` is the one being browsed. */
  readonly servers: readonly VerifiedServer[];
  readonly catalog: Catalog;
};

/**
 * Stale-while-revalidate for the Home screen: the last verified catalog is painted on the first
 * frame of a reload, then replaced by the live one. Only servers that accept the session token
 * itself (owned servers) are snapshotted, so restoring needs no stored server token; any other
 * server boots through the neutral skeleton instead.
 */
export const CatalogCache = {
  scope: (endpoints: Endpoints): CatalogScope =>
    endpoints.kind === "Live" ? { mode: "Live" } : { mode: "Emulator", origin: endpoints.origin },

  snapshot: (ready: Ready): CatalogSnapshot | undefined => {
    const { session, catalog } = ready;
    const { server } = catalog;
    if (server.accessToken !== session.token) return undefined;
    const { id, uuid, username, title, thumb } = session.user;
    return {
      user: { id, uuid, username, title, ...(thumb === undefined ? {} : { thumb }) },
      server: {
        name: server.name,
        machineIdentifier: server.machineIdentifier,
        uri: server.uri,
        local: server.local,
        relay: server.relay,
      },
      libraries: catalog.libraries,
      continueWatching: catalog.continueWatching,
      hubs: catalog.hubs,
      pinned: catalog.pinned,
      ...(catalog.pivots === undefined ? {} : { pivots: catalog.pivots }),
      ...(catalog.watchlist === undefined ? {} : { watchlist: catalog.watchlist }),
    };
  },

  /**
   * Persist the live catalog, or drop a snapshot that no longer applies. A tab whose account is
   * no longer the saved sign-in (another tab signed in or switched profile since) writes nothing,
   * so it never replaces the current account's snapshot.
   */
  save: (ready: Ready): "Saved" | "Refused" | "Cleared" | "NotSignedIn" => {
    if (Storage.session()?.token !== ready.session.token) return "NotSignedIn";
    const snapshot = CatalogCache.snapshot(ready);
    if (snapshot === undefined) {
      Storage.clearCachedCatalog();
      return "Cleared";
    }
    return Storage.saveCachedCatalog(
      CatalogCache.scope(ready.client.ctx.endpoints),
      SessionFingerprint.of(ready.session.token),
      snapshot,
      [ready.session.token, ready.catalog.server.accessToken],
    );
  },

  /**
   * The live catalog that replaces the cached one on screen. Plex may have answered before it
   * heard of a pin, watchlist or Continue Watching change made meanwhile, so those stay as shown.
   */
  refreshed: (
    shown: Catalog,
    live: Catalog,
    since: {
      readonly pinsChanged: boolean;
      readonly watchlistChanged: boolean;
      readonly removed: ReadonlySet<string>;
    },
  ): Catalog => ({
    ...live,
    ...(since.watchlistChanged ? { watchlist: shown.watchlist } : {}),
    pinned: since.pinsChanged ? shown.pinned : live.pinned,
    continueWatching: live.continueWatching.filter((i) => !since.removed.has(i.ratingKey)),
  }),

  /** The Ready a snapshot describes, signed with the saved session's token. */
  restore: (client: WebClient, saved: SavedSession, snapshot: CatalogSnapshot): Ready => {
    const server: VerifiedServer = { ...snapshot.server, accessToken: saved.token };
    return {
      client,
      session: { user: snapshot.user, token: saved.token },
      servers: [server],
      catalog: {
        server,
        libraries: snapshot.libraries,
        channels: [],
        continueWatching: snapshot.continueWatching,
        hubs: snapshot.hubs ?? [],
        pinned: snapshot.pinned ?? [],
        ...(snapshot.pivots === undefined ? {} : { pivots: snapshot.pivots }),
        ...(snapshot.watchlist === undefined ? {} : { watchlist: snapshot.watchlist }),
      },
    };
  },
} as const;
