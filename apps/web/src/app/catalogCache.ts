import type { Session } from "../client/auth";
import type { Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Catalog, ServerCatalog } from "./Home";
import { type CatalogScope, type CatalogSnapshot, SessionFingerprint, Storage } from "./storage";

/** A signed-in browser, and what is known of the servers it has opened. */
export type Ready = {
  readonly client: WebClient;
  readonly session: Session;
  /** Every verified server, owned first. */
  readonly servers: readonly VerifiedServer[];
  /** Home's server. For a page, after `Ready.at`, the server that page is on. */
  readonly catalog: Catalog;
  /** The other servers that were opened in this tab, by their machine identifiers. */
  readonly visited: ReadonlyMap<string, Catalog>;
};

/** One title of one server. Another server uses the same number for something else. */
export const titleOn = (machineIdentifier: string, ratingKey: string) =>
  `${machineIdentifier}/${ratingKey}`;

/**
 * In place of the token of a server that plex.tv has not named yet, which is not kept. Not an empty
 * one: a server can do without, as the one on the front page does.
 */
export const awaitedToken = "awaited";

const sameServer = (a: VerifiedServer, b: VerifiedServer) =>
  a.uri === b.uri && a.accessToken === b.accessToken && a.name === b.name;

const idOf = ({ server }: Catalog) => server.machineIdentifier;

export const Ready = {
  /** What is known of a server, if it was opened. */
  catalogOf: (ready: Ready, machineIdentifier: string): Catalog | undefined =>
    idOf(ready.catalog) === machineIdentifier
      ? ready.catalog
      : ready.visited.get(machineIdentifier),

  /** As a page on that server sees it. A page that names none is on Home's. */
  at: (ready: Ready, machineIdentifier: string | undefined): Ready => {
    const catalog =
      machineIdentifier === undefined ? undefined : Ready.catalogOf(ready, machineIdentifier);
    return catalog === undefined || catalog === ready.catalog ? ready : { ...ready, catalog };
  },

  /** Changes what is known of one server, whether it is Home's or was only visited. */
  change: (
    ready: Ready,
    machineIdentifier: string,
    change: (catalog: Catalog) => Catalog,
  ): Ready => {
    const now = Ready.catalogOf(ready, machineIdentifier);
    if (now === undefined) return ready;
    return now === ready.catalog
      ? { ...ready, catalog: change(now) }
      : { ...ready, visited: new Map(ready.visited).set(machineIdentifier, change(now)) };
  },

  /** Changes what belongs to the account rather than to a server, such as its pins. */
  changeAll: (ready: Ready, change: (catalog: Catalog) => Catalog): Ready => ({
    ...ready,
    catalog: change(ready.catalog),
    visited: new Map([...ready.visited].map(([id, catalog]) => [id, change(catalog)])),
  }),

  /** Adds what was just read of a server. Home stays on its own. */
  visit: (ready: Ready, read: ServerCatalog): Ready => {
    const catalog = ofAccount(ready, read);
    return idOf(catalog) === idOf(ready.catalog)
      ? { ...ready, catalog }
      : { ...ready, visited: new Map(ready.visited).set(idOf(catalog), catalog) };
  },

  /**
   * What a server says now that it is back. The viewer may have taken titles out of Continue
   * Watching just before it went, which stay out. Pages hold on to a server that has not changed.
   */
  reopen: (ready: Ready, read: ServerCatalog, removed: ReadonlySet<string>): Ready => {
    const id = read.server.machineIdentifier;
    const before = Ready.catalogOf(ready, id)?.server;
    const server = before !== undefined && sameServer(before, read.server) ? before : read.server;
    return Ready.visit(
      { ...ready, servers: ready.servers.map((s) => (s.machineIdentifier === id ? server : s)) },
      {
        ...read,
        server,
        continueWatching: read.continueWatching.filter(
          (item) => !removed.has(titleOn(id, item.ratingKey)),
        ),
      },
    );
  },

  /** Moves Home to the server that was just read. The one it leaves counts as visited. */
  moveHome: (ready: Ready, read: ServerCatalog): Ready => {
    const visited = new Map(ready.visited).set(idOf(ready.catalog), ready.catalog);
    visited.delete(read.server.machineIdentifier);
    return { ...ready, catalog: ofAccount(ready, read), visited };
  },
} as const;

/** What a server says of itself, with what the account keeps on plex.tv for all of them. */
const ofAccount = ({ catalog }: Ready, read: ServerCatalog): Catalog => {
  const { pinned, watchlist, rooms, begunElsewhere } = catalog;
  return { ...read, pinned, watchlist, rooms, begunElsewhere };
};

const keptServer = ({ name, machineIdentifier, uri, local, relay }: VerifiedServer) => ({
  name,
  machineIdentifier,
  uri,
  local,
  relay,
});

/**
 * Stale-while-revalidate for the Home screen: the last verified catalog is painted on the first
 * frame of a reload, then replaced by the live one. No token is stored. A server that takes the
 * session's own (the viewer's) needs no other; a shared one waits for plex.tv to give its token
 * again, which it does whether the server itself answers or not.
 */
export const CatalogCache = {
  scope: (endpoints: Endpoints): CatalogScope =>
    endpoints.kind === "Live" ? { mode: "Live" } : { mode: "Emulator", origin: endpoints.origin },

  snapshot: (ready: Ready): CatalogSnapshot => {
    const { session, catalog } = ready;
    const { server } = catalog;
    const { id, uuid, username, title, thumb } = session.user;
    return {
      user: { id, uuid, username, title, ...(thumb === undefined ? {} : { thumb }) },
      server: keptServer(server),
      access: server.accessToken === session.token ? "Account" : "Server",
      libraries: catalog.libraries,
      continueWatching: catalog.continueWatching,
      hubs: catalog.hubs,
      pinned: catalog.pinned,
      ...(catalog.pivots === undefined ? {} : { pivots: catalog.pivots }),
      ...(catalog.watchlist === undefined ? {} : { watchlist: catalog.watchlist }),
      ...(catalog.rooms === undefined ? {} : { rooms: catalog.rooms }),
      ...(catalog.channels.length === 0 ? {} : { channels: catalog.channels }),
      ...(catalog.begunElsewhere === undefined
        ? {}
        : {
            begunElsewhere: catalog.begunElsewhere.map((begun) => ({
              server: keptServer(begun.server),
              items: begun.items,
            })),
          }),
    };
  },

  /**
   * Persist the live catalog. A tab whose account is
   * no longer the saved sign-in (another tab signed in or switched profile since) writes nothing,
   * so it never replaces the current account's snapshot.
   */
  save: (ready: Ready): "Saved" | "Refused" | "NotSignedIn" => {
    if (Storage.session()?.token !== ready.session.token) return "NotSignedIn";
    return Storage.saveCachedCatalog(
      CatalogCache.scope(ready.client.ctx.endpoints),
      SessionFingerprint.of(ready.session.token),
      CatalogCache.snapshot(ready),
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
    // Plex can be slow to say what is on the watchlist. The row does not go away meanwhile.
    watchlist: since.watchlistChanged ? shown.watchlist : (live.watchlist ?? shown.watchlist),
    rooms: live.rooms ?? shown.rooms,
    begunElsewhere: shown.begunElsewhere,
    pinned: since.pinsChanged ? shown.pinned : live.pinned,
    continueWatching: live.continueWatching.filter(
      (item) => !since.removed.has(titleOn(idOf(live), item.ratingKey)),
    ),
  }),

  /** The last snapshot of the sign-in, which no other one gets. */
  last: (endpoints: Endpoints, token: string) =>
    Storage.cachedCatalog(CatalogCache.scope(endpoints), SessionFingerprint.of(token)),

  /** The Ready a snapshot describes, for the session's token and the server's. */
  restore: (
    client: WebClient,
    token: string,
    snapshot: CatalogSnapshot,
    accessToken: string,
  ): Ready => {
    const server: VerifiedServer = { ...snapshot.server, accessToken };
    return {
      client,
      session: { user: snapshot.user, token },
      servers: [server],
      visited: new Map(),
      catalog: {
        server,
        libraries: snapshot.libraries,
        channels: snapshot.channels ?? [],
        continueWatching: snapshot.continueWatching,
        hubs: snapshot.hubs ?? [],
        pinned: snapshot.pinned ?? [],
        ...(snapshot.pivots === undefined ? {} : { pivots: snapshot.pivots }),
        watchlist: snapshot.watchlist,
        rooms: snapshot.rooms,
        begunElsewhere: snapshot.begunElsewhere?.map((begun) => ({
          server: { ...begun.server, accessToken: awaitedToken },
          items: begun.items,
        })),
      },
    };
  },
} as const;
