import type { ServerAccess } from "./access";

/**
 * Where a client talks to. Live and Emulator share every code path; only base URLs
 * and the plain-HTTP policy differ. Plain HTTP to a media server is only ever
 * allowed against the loopback emulator, never silently against live Plex.
 */
export type Endpoints =
  | {
      readonly kind: "Live";
      readonly plexTv: string;
      readonly together: string;
      readonly syncplay: string;
      /** Plex Discover (watchlist). */
      readonly discover: string;
      /** plex.tv Community GraphQL (friends). */
      readonly community: string;
      readonly linkUrl: string;
    }
  | {
      readonly kind: "Emulator";
      readonly plexTv: string;
      readonly together: string;
      readonly syncplay: string;
      readonly discover: string;
      readonly community: string;
      readonly origin: string;
    };

export type EmulatorEndpoints = Extract<Endpoints, { kind: "Emulator" }>;

export const Endpoints = {
  live: (): Endpoints => ({
    kind: "Live",
    plexTv: "https://plex.tv",
    together: "https://together.plex.tv",
    syncplay: "wss://syncplay.plex.tv/ws",
    discover: "https://discover.provider.plex.tv",
    community: "https://community.plex.tv/api",
    linkUrl: "https://plex.tv/link",
  }),
  /**
   * One local `@multiplex/emulate` origin serves plex.tv, PMS, Watch Together, SyncPlay, Discover
   * and the Community API.
   */
  emulator: (origin: string): EmulatorEndpoints => {
    const base = new URL(origin);
    const ws = new URL("/ws", base);
    ws.protocol = base.protocol === "https:" ? "wss:" : "ws:";
    return {
      kind: "Emulator",
      plexTv: base.origin,
      together: base.origin,
      syncplay: ws.href,
      discover: base.origin,
      community: new URL("/community/api", base).href,
      origin: base.origin,
    };
  },
  /** clients.plex.tv for live plex.tv; any other origin (the emulator) serves both itself. */
  clients: (endpoints: Endpoints) =>
    new URL(endpoints.plexTv).origin === "https://plex.tv"
      ? "https://clients.plex.tv"
      : endpoints.plexTv,
  allowsPlainHttpServers: (endpoints: Endpoints) => endpoints.kind === "Emulator",
} as const;

export type ClientIdentity = {
  readonly clientIdentifier: string;
  readonly product: string;
  readonly version: string;
  readonly platform: string;
  readonly device: string;
};

export const ClientIdentity = {
  make: (clientIdentifier: string, device = "Web"): ClientIdentity => ({
    clientIdentifier,
    product: "Multiplex",
    version: "2.0.0",
    platform: "Web",
    device,
  }),
  headers: (identity: ClientIdentity): Record<string, string> => ({
    "X-Plex-Client-Identifier": identity.clientIdentifier,
    "X-Plex-Product": identity.product,
    "X-Plex-Version": identity.version,
    "X-Plex-Platform": identity.platform,
    "X-Plex-Device": identity.device,
    "X-Plex-Device-Name": `${identity.product} ${identity.device}`,
  }),
} as const;

/** Everything a client call needs: who we are and where we talk to. */
export type PlexContext = {
  readonly endpoints: Endpoints;
  readonly identity: ClientIdentity;
  /** The tokens of servers that are shown before plex.tv has named them. */
  readonly access?: ServerAccess | undefined;
};
