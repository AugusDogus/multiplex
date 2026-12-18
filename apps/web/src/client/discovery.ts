import { Effect, Result, Schema as S } from "effect";
import { Endpoints, type PlexContext } from "./config";
import { type ConnectionAttempt, NoServerFound, ServerUnreachable } from "./errors";
import { requestJson } from "./http";

const Connection = S.Struct({
  protocol: S.String,
  address: S.String,
  port: S.Int,
  uri: S.String,
  local: S.Boolean,
  relay: S.Boolean,
});
type Connection = typeof Connection.Type;

export const Resource = S.Struct({
  name: S.String,
  product: S.String,
  provides: S.String,
  clientIdentifier: S.String,
  accessToken: S.optionalKey(S.NullOr(S.String)),
  presence: S.optionalKey(S.Boolean),
  httpsRequired: S.optionalKey(S.Boolean),
  connections: S.Array(Connection),
});
export type Resource = typeof Resource.Type;

const Identity = S.Struct({ MediaContainer: S.Struct({ machineIdentifier: S.String }) });

/** A Plex Media Server whose `/identity` answered with the machine ID plex.tv advertised. */
export type VerifiedServer = {
  readonly name: string;
  readonly machineIdentifier: string;
  readonly uri: string;
  readonly accessToken: string;
  readonly local: boolean;
  readonly relay: boolean;
};

export type Candidate =
  | { readonly kind: "Try"; readonly connection: Connection }
  | { readonly kind: "Refused"; readonly uri: string; readonly outcome: string };

/** The scheme the URI really uses; the advertised `protocol` field is not trusted. */
function scheme(c: Connection) {
  return URL.canParse(c.uri) ? new URL(c.uri).protocol : undefined;
}

const rank = (c: Connection) => (scheme(c) === "https:" ? 0 : 3) + (c.relay ? 2 : c.local ? 0 : 1);

/**
 * Order connections https-first (local, remote, relay) and refuse plain HTTP unless the
 * endpoints are the loopback emulator and the server does not require TLS. Never
 * rewrites an https URI to http.
 */
export function candidates(resource: Resource, endpoints: Endpoints): readonly Candidate[] {
  return [...resource.connections]
    .toSorted((a, b) => rank(a) - rank(b))
    .map((connection): Candidate => {
      const protocol = scheme(connection);
      if (protocol === "https:") return { kind: "Try", connection };
      if (protocol !== "http:")
        return {
          kind: "Refused",
          uri: connection.uri,
          outcome: "refused: connection URI is not an http(s) URL",
        };
      if (!Endpoints.allowsPlainHttpServers(endpoints))
        return {
          kind: "Refused",
          uri: connection.uri,
          outcome: "refused: plain HTTP is only allowed against the local emulator",
        };
      if (resource.httpsRequired)
        return {
          kind: "Refused",
          uri: connection.uri,
          outcome: "refused: server requires HTTPS",
        };
      return { kind: "Try", connection };
    });
}

function verify(ctx: PlexContext, resource: Resource, connection: Connection) {
  return requestJson(
    "Verify Plex Media Server identity",
    new URL("/identity", connection.uri),
    Identity,
    { identity: ctx.identity, timeoutMs: 4000 },
  ).pipe(
    Effect.map((identity) => identity.MediaContainer.machineIdentifier),
    Effect.result,
  );
}

export const Discovery = {
  /** `GET /api/v2/resources`, keeping only media servers. */
  resources: (ctx: PlexContext, token: string) => {
    const url = new URL("/api/v2/resources", ctx.endpoints.plexTv);
    url.searchParams.set("includeHttps", "1");
    url.searchParams.set("includeRelay", "1");
    return requestJson("List Plex resources", url, S.Array(Resource), {
      identity: ctx.identity,
      token,
    }).pipe(Effect.map((all) => all.filter((r) => r.provides.split(",").includes("server"))));
  },

  /** Try each candidate in order until one proves it is the advertised machine. */
  connect: (ctx: PlexContext, resource: Resource, token: string) =>
    Effect.gen(function* () {
      const attempts: ConnectionAttempt[] = [];
      for (const candidate of candidates(resource, ctx.endpoints)) {
        if (candidate.kind === "Refused") {
          attempts.push({ uri: candidate.uri, outcome: candidate.outcome });
          continue;
        }
        const { connection } = candidate;
        const result = yield* verify(ctx, resource, connection);
        if (Result.isFailure(result)) {
          attempts.push({ uri: connection.uri, outcome: `unreachable: ${result.failure.message}` });
          continue;
        }
        if (result.success !== resource.clientIdentifier) {
          attempts.push({
            uri: connection.uri,
            outcome: `machine ID mismatch: expected ${resource.clientIdentifier}, got ${result.success}`,
          });
          continue;
        }
        return {
          name: resource.name,
          machineIdentifier: resource.clientIdentifier,
          uri: new URL(connection.uri).origin,
          accessToken: resource.accessToken ?? token,
          local: connection.local,
          relay: connection.relay,
        } satisfies VerifiedServer;
      }
      return yield* new ServerUnreachable({
        name: resource.name,
        machineIdentifier: resource.clientIdentifier,
        attempts,
        message: `Could not verify "${resource.name}" on any of ${attempts.length} advertised connections. Your account and libraries are unchanged; check the server is online, then retry.`,
      });
    }),

  /** Discover the first media server that verifies, trying each advertised server in order. */
  firstServer: (ctx: PlexContext, token: string) =>
    Effect.gen(function* () {
      const servers = yield* Discovery.resources(ctx, token);
      const failures: ServerUnreachable[] = [];
      for (const server of servers) {
        const result = yield* Effect.result(Discovery.connect(ctx, server, token));
        if (Result.isSuccess(result)) return result.success;
        failures.push(result.failure);
      }
      const [first, ...rest] = failures;
      if (!first)
        return yield* new NoServerFound({
          message:
            "This Plex account has no media servers. Add or share a server at plex.tv, then sign in again.",
        });
      if (rest.length === 0) return yield* first;
      return yield* new ServerUnreachable({
        name: failures.map((f) => f.name).join(", "),
        machineIdentifier: first.machineIdentifier,
        attempts: failures.flatMap((f) => f.attempts),
        message: `None of your ${failures.length} media servers could be verified on any advertised connection. Your account and libraries are unchanged; check a server is online, then retry.`,
      });
    }),
} as const;
