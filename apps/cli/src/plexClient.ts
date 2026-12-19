import { Array as Arr, Config, Effect, Redacted, Result, Schema as S } from "effect";

export class PlexError extends S.TaggedError<PlexError>()("PlexError", {
  reason: S.Literals([
    "MissingToken",
    "Unavailable",
    "Rejected",
    "InvalidResponse",
    "NoVerifiedServer",
  ]),
  message: S.String,
}) {}

export const emulatorOrigin = S.optionalKey(
  S.String.check(
    S.isPattern(/^https?:\/\/(?:127\.0\.0\.1|localhost|\[::1\])(?::\d+)?\/?$/),
    S.makeFilter((value) => URL.canParse(value) || "Expected a loopback origin with a valid port."),
  ),
);

type Endpoint = { origin: string; token?: Redacted.Redacted<string> };

const request = Effect.fn("Plex.request")(function* (
  endpoint: Endpoint,
  path: string,
  method: "GET" | "POST",
  accept = "application/json",
) {
  const response = yield* Effect.tryPromise({
    try: (signal) =>
      fetch(new URL(path, endpoint.origin), {
        method,
        redirect: "error",
        signal: AbortSignal.any([signal, AbortSignal.timeout(5000)]),
        headers: {
          Accept: accept,
          "X-Plex-Client-Identifier": "multiplex-cli",
          "X-Plex-Product": "Multiplex",
          "X-Plex-Version": "2.0.0",
          "X-Plex-Platform": "Bun",
          ...(endpoint.token ? { "X-Plex-Token": Redacted.value(endpoint.token) } : {}),
        },
      }),
    catch: () =>
      new PlexError({
        reason: "Unavailable",
        message: "Could not reach Plex. Check the connection and server availability.",
      }),
  });
  if (!response.ok)
    return yield* new PlexError({
      reason: "Rejected",
      message: `Plex returned HTTP ${response.status}. Check the request and account access.`,
    });
  return yield* Effect.tryPromise({
    try: () => response.text(),
    catch: () =>
      new PlexError({ reason: "InvalidResponse", message: "Could not read the Plex response." }),
  });
});

export const read = Effect.fn("Plex.read")(function* <A>(
  endpoint: Endpoint,
  path: string,
  schema: S.Decoder<A>,
  method: "GET" | "POST" = "GET",
) {
  const text = yield* request(endpoint, path, method);
  return yield* S.decodeUnknownEffect(S.fromJsonString(schema))(text).pipe(
    Effect.mapError(
      () =>
        new PlexError({
          reason: "InvalidResponse",
          message: `Invalid Plex response for ${path.split("?")[0]}.`,
        }),
    ),
  );
});

export const readFriends = Effect.fn("Plex.readFriends")(function* (endpoint: Endpoint) {
  const text = yield* request(endpoint, "/api/users", "GET", "application/xml");
  const invalid = new PlexError({
    reason: "InvalidResponse",
    message: "Expected a Plex friends XML MediaContainer from /api/users.",
  });
  const root = yield* Effect.try({
    try: () => Bun.XML.parse(text, { compact: false }),
    catch: () => invalid,
  });
  if (root.name !== "MediaContainer") return yield* invalid;
  return root.children.flatMap((child) =>
    typeof child === "object" && "name" in child && child.name === "User" ? [child.attributes] : [],
  );
});

export const account = Effect.fn("Plex.account")(function* (emulator?: string) {
  if (emulator) {
    const origin = new URL(emulator).origin;
    const pin = yield* read({ origin }, "/api/v2/pins", S.Struct({ id: S.Int }), "POST");
    const approved = yield* read(
      { origin },
      `/emulate/pins/${pin.id}/approve`,
      S.Struct({ authToken: S.NonEmptyString }),
      "POST",
    );
    return { origin, token: Redacted.make(approved.authToken) };
  }
  const missing = new PlexError({
    reason: "MissingToken",
    message: "Set MPX_PLEX_TOKEN for live Plex or supply a loopback emulatorOrigin.",
  });
  const token = yield* Config.Redacted("MPX_PLEX_TOKEN").pipe(Effect.mapError(() => missing));
  if (!Redacted.value(token).trim()) return yield* missing;
  return { origin: "https://plex.tv", token };
});

const Resource = S.Struct({
  provides: S.String,
  name: S.String,
  clientIdentifier: S.NonEmptyString,
  accessToken: S.optionalKey(S.NullOr(S.String)),
  owned: S.Boolean,
  connections: S.Array(S.Struct({ uri: S.String })),
});
const Identity = S.Struct({ MediaContainer: S.Struct({ machineIdentifier: S.String }) });

type Target = { emulatorOrigin?: string; machineIdentifier?: string };

export const discover = Effect.fn("Plex.discover")(function* (input: Target) {
  const session = yield* account(input.emulatorOrigin);
  const resources = yield* read(
    session,
    "/api/v2/resources?includeHttps=1&includeRelay=1",
    S.Array(Resource),
  );
  const candidates = resources.filter(
    (r) =>
      r.provides.split(",").includes("server") &&
      (input.machineIdentifier === undefined || r.clientIdentifier === input.machineIdentifier),
  );
  const verified = yield* Effect.forEach(
    candidates,
    (resource) =>
      Effect.gen(function* () {
        for (const { uri } of resource.connections) {
          if (!URL.canParse(uri)) continue;
          const url = new URL(uri);
          if (input.emulatorOrigin ? url.origin !== session.origin : url.protocol !== "https:")
            continue;
          // Identity is public. Never send a credential until the machine ID matches.
          const identity = yield* Effect.result(
            read({ origin: url.origin }, "/identity", Identity),
          );
          if (
            Result.isFailure(identity) ||
            identity.success.MediaContainer.machineIdentifier !== resource.clientIdentifier
          )
            continue;
          return [
            {
              info: {
                name: resource.name,
                machineIdentifier: resource.clientIdentifier,
                owned: resource.owned,
                uri: url.origin,
              },
              origin: url.origin,
              token: resource.accessToken ? Redacted.make(resource.accessToken) : session.token,
            },
          ];
        }
        return [];
      }),
    { concurrency: 4 },
  );
  const servers = verified.flat();
  if (!Arr.isArrayNonEmpty(servers))
    return yield* new PlexError({
      reason: "NoVerifiedServer",
      message:
        "No Plex server matched a verified identity. Check the machine identifier and server availability.",
    });
  return servers;
});

export const server = Effect.fn("Plex.server")(function* (input: Target) {
  const servers = yield* discover(input);
  return servers[0];
});

export const report = Effect.fn("Plex.report")(function* (endpoint: Endpoint, path: string) {
  yield* request(endpoint, path, "GET");
});
