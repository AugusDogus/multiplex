import { Effect, Fiber, Option, Queue, Result, Schema as S } from "effect";
import { Endpoints, type PlexContext } from "./config";
import {
  type ConnectionAttempt,
  HttpStatusError,
  NoServerFound,
  type ServerChoice,
  ServerUnreachable,
} from "./errors";
import { requestJson } from "./http";
import { Lenient } from "./lenient";

const Connection = S.Struct({
  protocol: S.optionalKey(S.String),
  address: S.optionalKey(S.String),
  port: S.optionalKey(S.Int),
  uri: S.String,
  local: S.optionalKey(S.Boolean),
  relay: S.optionalKey(S.Boolean),
});
type Connection = typeof Connection.Type;

export const Resource = S.Struct({
  name: S.String,
  product: S.optionalKey(S.String),
  provides: S.String,
  clientIdentifier: S.String,
  accessToken: S.optionalKey(S.NullOr(S.String)),
  owned: S.optionalKey(S.Boolean),
  presence: S.optionalKey(S.Boolean),
  httpsRequired: S.optionalKey(S.Boolean),
  connections: S.Array(Connection),
});
export type Resource = typeof Resource.Type;
const decodeResource = Lenient.decoder(Resource);

const Identity = S.Struct({ MediaContainer: S.Struct({ machineIdentifier: S.String }) });

/** A Plex Media Server whose `/identity` answered with the machine ID plex.tv advertised. */
export type VerifiedServer = {
  readonly name: string;
  readonly machineIdentifier: string;
  readonly uri: string;
  readonly accessToken: string;
  readonly local: boolean;
  readonly relay: boolean;
  /** Whether it is the account's own. Nobody knows of one that an older version saved. */
  readonly owned?: boolean;
};

/** What plex.tv alone says of a server. */
export type ListedServer = Pick<VerifiedServer, "machineIdentifier" | "accessToken">;

export type Candidate =
  | { readonly kind: "Try"; readonly connection: Connection }
  | { readonly kind: "Refused"; readonly uri: string; readonly outcome: string };

/** The scheme the URI really uses; the advertised `protocol` field is not trusted. */
function scheme(c: Connection) {
  return URL.canParse(c.uri) ? new URL(c.uri).protocol : undefined;
}

const rank = (c: Connection) => (scheme(c) === "https:" ? 0 : 3) + (c.relay ? 2 : c.local ? 0 : 1);
/** Ranks below this are direct HTTPS. */
const relayRank = 2;
/** Refused candidates are settled without a request, so nothing ever waits on them. */
const rankOf = (c: Candidate) => (c.kind === "Try" ? rank(c.connection) : Infinity);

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

const attempted = (attempts: readonly ConnectionAttempt[]) =>
  attempts.map(({ uri, outcome }) => `${uri}: ${outcome}`).join("\n");

type ProbeOutcome =
  | { readonly ok: true; readonly server: VerifiedServer }
  | { readonly ok: false; readonly attempt: ConnectionAttempt; readonly answered?: boolean };

/** How long an address may take to say who it is. */
const identityTimeoutMs = 2500;

/** How long a verified direct HTTPS connection waits for a better-ranked one still to answer. */
const graceMs = 300;

/**
 * Probe every candidate at once and stop when the winner is known, so an address that never
 * answers does not hold up one that did. The best verified candidate wins once nothing ranked
 * above it is pending, or after {@link graceMs} if it is direct HTTPS; a relay (slow) or plain
 * HTTP (insecure) one always waits. Leaving cancels the probes still running.
 */
const probeUntilWon = (
  ordered: readonly Candidate[],
  probe: (candidate: Candidate) => Effect.Effect<ProbeOutcome>,
) =>
  Effect.gen(function* () {
    const answers = yield* Queue.unbounded<readonly [index: number, outcome: ProbeOutcome]>();
    yield* Effect.forEach(
      ordered,
      (candidate, index) =>
        probe(candidate).pipe(Effect.flatMap((outcome) => Queue.offer(answers, [index, outcome]))),
      { concurrency: "unbounded", discard: true },
    ).pipe(Effect.forkScoped);

    const outcomes = ordered.map((): ProbeOutcome | undefined => undefined);
    let graceEnds: number | undefined;
    while (outcomes.includes(undefined)) {
      const best = ordered.find((_, index) => outcomes[index]?.ok);
      const settled =
        best !== undefined &&
        !ordered.some((c, index) => outcomes[index] === undefined && rankOf(c) < rankOf(best));
      if (settled) break;
      if (best !== undefined && rankOf(best) < relayRank) graceEnds ??= Date.now() + graceMs;
      const next = Queue.take(answers).pipe(Effect.map(Option.some));
      const answer = yield* graceEnds === undefined
        ? next
        : next.pipe(
            Effect.timeoutOrElse({
              duration: Math.max(0, graceEnds - Date.now()),
              orElse: () => Effect.succeedNone,
            }),
          );
      if (Option.isNone(answer)) break;
      const [index, outcome] = answer.value;
      outcomes[index] = outcome;
    }
    return outcomes.filter((outcome) => outcome !== undefined);
  }).pipe(Effect.scoped);

function verify(
  ctx: PlexContext,
  resource: Resource,
  connection: Connection,
  token: string,
  timeoutMs: number,
) {
  // Plex Media Server varies Access-Control-Allow-Origin on X-Plex-Token: unauthenticated
  // /identity returns "https://app.plex.tv" for non-localhost origins, while an authenticated
  // /identity reflects the calling origin (for example https://multiplex.gg).
  const accessToken = resource.accessToken ?? token;
  return requestJson(
    "Verify Plex Media Server identity",
    new URL("/identity", connection.uri),
    Identity,
    { identity: ctx.identity, token: accessToken, timeoutMs },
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
    return requestJson("List Plex resources", url, S.Array(S.Unknown), {
      identity: ctx.identity,
      token,
    }).pipe(
      Effect.map((all) =>
        Lenient.each(decodeResource, all).filter((r) => r.provides.split(",").includes("server")),
      ),
    );
  },

  /** Probe candidates concurrently and pick the winner, as {@link probeUntilWon} decides. */
  connect: (
    ctx: PlexContext,
    resource: Resource,
    token: string,
    timeoutMs: number = identityTimeoutMs,
  ) =>
    Effect.gen(function* () {
      const ordered = candidates(resource, ctx.endpoints);
      const probed = yield* probeUntilWon(ordered, (candidate): Effect.Effect<ProbeOutcome> => {
        if (candidate.kind === "Refused")
          return Effect.succeed({
            ok: false,
            attempt: { uri: candidate.uri, outcome: candidate.outcome },
          });
        const { connection } = candidate;
        return verify(ctx, resource, connection, token, timeoutMs).pipe(
          Effect.map((result): ProbeOutcome => {
            if (Result.isFailure(result))
              return {
                ok: false,
                attempt: {
                  uri: connection.uri,
                  outcome: `unreachable: ${result.failure.detail}`,
                },
                answered: result.failure instanceof HttpStatusError,
              };
            if (result.success !== resource.clientIdentifier)
              return {
                ok: false,
                attempt: {
                  uri: connection.uri,
                  outcome: `machine ID mismatch: expected ${resource.clientIdentifier}, got ${result.success}`,
                },
              };
            return {
              ok: true,
              server: {
                name: resource.name,
                machineIdentifier: resource.clientIdentifier,
                uri: new URL(connection.uri).origin,
                accessToken: resource.accessToken ?? token,
                local: connection.local === true,
                relay: connection.relay === true,
                owned: resource.owned === true,
              },
            };
          }),
        );
      });
      const winner = probed.find((entry) => entry.ok);
      if (winner) return winner.server;
      const attempts: ConnectionAttempt[] = probed.flatMap((entry) =>
        entry.ok ? [] : [entry.attempt],
      );
      return yield* new ServerUnreachable({
        name: resource.name,
        machineIdentifier: resource.clientIdentifier,
        attempts,
        answered: probed.some((entry) => !entry.ok && entry.answered === true),
        message: `${resource.name} did not answer. Your account and libraries are unchanged. Check that the server is on, then try again.`,
        detail: attempted(attempts),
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
      return yield* noneVerified(failures);
    }),

  /**
   * Probe every media server at once and open `preferred` (a machine identifier). If that one does
   * not answer this fails, and says which others do: moving to one is the viewer's choice. If the
   * account does not have it, `otherwise` counts as preferred. Without either on the account it
   * opens the first that verifies: owned ones, then shared ones,
   * each group in plex.tv order. `servers` is all that verify, owned first, once each has answered or
   * timed out; one that is offline only holds up that list. `choices` is all there are.
   */
  open: (
    ctx: PlexContext,
    token: string,
    options: {
      readonly preferred?: string | undefined;
      readonly otherwise?: string | undefined;
      readonly identityTimeoutMs?: number;
      /** Hears which servers there are and the token of each, before any of them has answered. */
      readonly onListed?: (servers: readonly ListedServer[]) => void;
    } = {},
  ) =>
    Effect.gen(function* () {
      const resources = yield* Discovery.resources(ctx, token);
      const ordered = resources.toSorted(
        (a, b) => Number(b.owned === true) - Number(a.owned === true),
      );
      options.onListed?.(
        ordered.map(({ clientIdentifier, accessToken }) => ({
          machineIdentifier: clientIdentifier,
          accessToken: accessToken ?? token,
        })),
      );
      const probes = yield* Effect.forEach(ordered, (resource) =>
        Discovery.connect(ctx, resource, token, options.identityTimeoutMs).pipe(
          Effect.result,
          // Outlives this effect; each probe ends by its own timeout.
          Effect.forkDetach,
          Effect.map((fiber) => ({ resource, result: Fiber.join(fiber) })),
        ),
      );
      const results = Effect.all(probes.map((probe) => probe.result));
      const servers = results.pipe(
        Effect.map((all) => all.flatMap((r) => (Result.isSuccess(r) ? [r.success] : []))),
      );
      const choices = results.pipe(
        Effect.map((all) =>
          ordered.map(({ clientIdentifier, name }, index): ServerChoice => {
            const result = all[index];
            const reachable = result !== undefined && Result.isSuccess(result);
            return { machineIdentifier: clientIdentifier, name, reachable };
          }),
        ),
      );
      const named = (id: string | undefined) =>
        probes.find((p) => p.resource.clientIdentifier === id);
      const preferred = named(options.preferred) ?? named(options.otherwise);
      const failures: ServerUnreachable[] = [];
      for (const probe of preferred === undefined ? probes : [preferred]) {
        const result = yield* probe.result;
        if (Result.isSuccess(result)) return { server: result.success, servers, choices };
        failures.push(result.failure);
      }
      const [first] = failures;
      if (first === undefined) return yield* noneVerified(failures);
      const { name, machineIdentifier, attempts, answered = false, message, detail } = first;
      return yield* new ServerUnreachable({
        name,
        machineIdentifier,
        attempts,
        answered,
        message,
        ...(detail === undefined ? {} : { detail }),
        servers: yield* choices,
      });
    }),
} as const;

function noneVerified(
  failures: readonly ServerUnreachable[],
): Effect.Effect<never, NoServerFound | ServerUnreachable> {
  const [first, ...rest] = failures;
  if (!first)
    return Effect.fail(
      new NoServerFound({
        message:
          "This Plex account has no media servers. Add or share a server at plex.tv, then sign in again.",
      }),
    );
  if (rest.length === 0) return Effect.fail(first);
  return Effect.fail(
    new ServerUnreachable({
      name: failures.map((f) => f.name).join(", "),
      machineIdentifier: first.machineIdentifier,
      attempts: failures.flatMap((f) => f.attempts),
      message: `None of your ${failures.length} servers answered. Your account and libraries are unchanged. Check that one is on, then try again.`,
      detail: attempted(failures.flatMap((f) => f.attempts)),
    }),
  );
}
