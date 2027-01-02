import { Effect, Fiber, Option, Result } from "effect";
import type { Session } from "../client/auth";
import type { ListedServer, VerifiedServer } from "../client/discovery";
import {
  HttpStatusError,
  NetworkError,
  NoServerFound,
  type ServerChoice,
  ServerUnreachable,
} from "../client/errors";
import type { WebClient } from "../client/index";
import { Problem } from "../client/problem";
import type { Ready } from "./catalogCache";
import type { Catalog, ServerCatalog } from "./Home";
import { type Outcome, Reaching } from "./reconnect";
import { runCancellable, runResult } from "./run";
import { isUnanswered } from "./serverWatch";

/** Why the account could not be opened, though its sign-in is still good. */
export type Unreached = {
  readonly why:
    /** plex.tv does not answer, or only with an error. It says where the servers are. */
    | "Plex"
    | "PlexError"
    /** The server does not answer, or only with an error. */
    | "Server"
    | "ServerError"
    /** The server refuses the access token that plex.tv gives for it. */
    | "Refused"
    | "NoServers";
  /** The server that was wanted, once it is known. */
  readonly server?: Pick<ServerChoice, "machineIdentifier" | "name"> | undefined;
  /** Every server of the account; absent while plex.tv has not said. */
  readonly servers?: readonly ServerChoice[] | undefined;
};

export type Opened = {
  readonly ready: Ready;
  /** What is missing from it. */
  readonly notice: Problem | null;
  readonly everyServer: Promise<readonly VerifiedServer[]>;
};

/** Only plex.tv's 401 means that the sign-in is no good any more. */
type Failure =
  | { readonly kind: "Rejected" }
  | { readonly kind: "Unreached"; readonly failure: Unreached };

const unreached = (failure: Unreached): Failure => ({ kind: "Unreached", failure });
const rejected = (error: unknown): error is HttpStatusError =>
  error instanceof HttpStatusError && error.status === 401;

const refusedByServer = (result: Result.Result<unknown, Failure>) =>
  Result.isFailure(result) &&
  result.failure.kind === "Unreached" &&
  result.failure.failure.why === "Refused";

/** What a failed request to plex.tv means. */
function plexFailure(error: { readonly message: string }): Failure {
  if (rejected(error)) return { kind: "Rejected" };
  return unreached({ why: error instanceof NetworkError ? "Plex" : "PlexError" });
}

/** Why no server opened. */
function notOpened(error: Effect.Error<ReturnType<WebClient["openServer"]>>): Failure {
  if (error instanceof NoServerFound) return unreached({ why: "NoServers", servers: [] });
  if (!(error instanceof ServerUnreachable)) return plexFailure(error);
  return unreached({
    why: error.answered === true ? "ServerError" : "Server",
    server: { machineIdentifier: error.machineIdentifier, name: error.name },
    servers: error.servers,
  });
}

/** Why a server that said who it is could not be read, with all that the account has. */
const notRead = (
  error: unknown,
  { machineIdentifier, name }: VerifiedServer,
  servers: readonly ServerChoice[] | undefined,
): Failure =>
  unreached({
    why: rejected(error) ? "Refused" : error instanceof NetworkError ? "Server" : "ServerError",
    server: { machineIdentifier, name },
    servers: servers?.map((choice) =>
      choice.machineIdentifier === machineIdentifier ? { ...choice, reachable: false } : choice,
    ),
  });

/** How long Home, with everything else there, waits for the rooms that go above it. */
const roomsPatience = "1 second";

/**
 * What the account keeps on plex.tv, whichever server it browses, and Home shows: its pins and its
 * rooms. The watchlist has a page of its own, so nothing waits for it.
 */
type OfAccount = {
  readonly pins: Result.Result<Catalog["pinned"], { readonly message: string }>;
  readonly rooms: Catalog["rooms"];
};

/** What was read of a server, and the words for what is missing from it. */
export type Read<A = ServerCatalog> = { readonly catalog: A; readonly notice: Problem | null };

/**
 * What a server has. Its libraries are required; Live TV and Continue Watching are optional, so a
 * hiccup there never blocks browsing. `onHome` gets what Home shows as soon as that is there, which
 * is long before the guide and the newest titles of every library.
 */
export const loadServer = (
  client: WebClient,
  server: VerifiedServer,
  onHome: (catalog: ServerCatalog) => Effect.Effect<void> = () => Effect.void,
) =>
  Effect.gen(function* () {
    const shelves = yield* Effect.forkChild(
      Effect.all(
        [Effect.result(client.continueWatching(server)), Effect.result(client.homeHubs(server))],
        { concurrency: 2 },
      ),
    );
    // Without them a library shows every tab, so nothing waits long for them.
    const tabs = yield* Effect.forkChild(
      client.libraryPivots(server).pipe(Effect.timeoutOption("2 seconds"), Effect.result),
    );
    const asked = yield* Effect.forkChild(Effect.result(client.channels(server)));
    const sections = yield* client.sections(server);
    const filled = yield* Effect.forkChild(Effect.result(client.filled(server, sections)));
    const [resume, hubs] = yield* Fiber.join(shelves);
    const home = {
      server,
      continueWatching: Result.getOrElse(resume, () => []),
      // Without them Home falls back to what each library added last.
      hubs: Result.getOrElse(hubs, () => []),
    };
    if (home.hubs.length > 0 && Result.isSuccess(resume))
      yield* Effect.forkChild(
        onHome({
          ...home,
          partial: true,
          libraries: sections.map((section) => ({ ...section, items: [] })),
          channels: [],
        }),
      );
    const libraries = yield* Effect.fromResult(yield* Fiber.join(filled));
    const channels = yield* Fiber.join(asked);
    const named = yield* Fiber.join(tabs);
    const pivots = Result.isSuccess(named) ? Option.getOrUndefined(named.success) : undefined;
    // Say what is missing instead of failing the whole sign-in.
    const notices = [
      ...(Result.isFailure(channels)
        ? [Problem.of(channels.failure, { before: "Live TV is missing right now." })]
        : []),
      ...(Result.isFailure(resume)
        ? [Problem.of(resume.failure, { before: "Continue Watching is missing right now." })]
        : []),
    ];
    const read: Read = {
      catalog: {
        ...home,
        libraries,
        channels: Result.getOrElse(channels, () => []),
        ...(pivots === undefined ? {} : { pivots }),
      },
      notice: Problem.all(notices) ?? null,
    };
    return read;
  });

/** {@link loadServer} with what the account keeps, neither of which waits for the other. */
const loadCatalog = (
  client: WebClient,
  server: VerifiedServer,
  account: Effect.Effect<OfAccount>,
  onHome: (catalog: Catalog) => Effect.Effect<void>,
) =>
  Effect.all(
    [
      loadServer(client, server, (shelves) =>
        account.pipe(
          Effect.flatMap(({ pins, rooms }) =>
            onHome({ ...shelves, rooms, pinned: Result.getOrElse(pins, () => []) }),
          ),
        ),
      ),
      account,
    ],
    { concurrency: 2 },
  ).pipe(
    Effect.map(([read, { pins, rooms }]): Read<Catalog> => {
      const notices = [
        ...(read.notice === null ? [] : [read.notice]),
        ...(Result.isFailure(pins)
          ? [
              Problem.of(pins.failure, {
                before: "Your pinned libraries are missing right now.",
                after: "You can still open every library.",
              }),
            ]
          : []),
      ];
      return {
        catalog: {
          ...read.catalog,
          pinned: Result.getOrElse(pins, () => []),
          rooms,
        },
        notice: Problem.all(notices) ?? null,
      };
    }),
  );

/** One try at everything the first page needs. */
function load(
  client: WebClient,
  token: string,
  options: {
    readonly preferred: string | undefined;
    readonly otherwise: string | undefined;
    readonly identityTimeoutMs?: number;
    readonly onListed?: (servers: readonly ListedServer[]) => void;
    readonly onHome?: ((ready: Ready) => void) | undefined;
  },
) {
  const account = client.signIn(token).pipe(Effect.mapError(plexFailure));
  const library = (signedIn: Fiber.Fiber<Result.Result<Session, Failure>>) =>
    Effect.gen(function* () {
      const pins = yield* Effect.forkChild(Effect.result(client.getPinnedSources({ token })));
      const rooms = yield* Effect.forkChild(
        Fiber.join(signedIn).pipe(
          Effect.flatMap(Effect.fromResult),
          Effect.flatMap(client.rooms.list),
          Effect.option,
        ),
      );
      const ofAccount = Effect.gen(function* () {
        const found = yield* Fiber.join(rooms).pipe(Effect.timeoutOption(roomsPatience));
        return {
          pins: yield* Fiber.join(pins),
          rooms: Option.getOrUndefined(Option.flatten(found)),
        };
      });
      const { server, servers, choices } = yield* client
        .openServer({ token }, options)
        .pipe(Effect.mapError(notOpened));
      const everyServer = Effect.runPromise(servers);
      const showHome = (catalog: Catalog) =>
        Fiber.join(signedIn).pipe(
          Effect.map((session) => {
            if (Result.isFailure(session)) return;
            options.onHome?.({
              client,
              session: session.success,
              servers: [server],
              catalog,
              visited: new Map(),
            });
          }),
        );
      const { catalog, notice } = yield* loadCatalog(client, server, ofAccount, showHome).pipe(
        Effect.catch((error) =>
          choices.pipe(Effect.flatMap((all) => Effect.fail(notRead(error, server, all)))),
        ),
      );
      // Usually all have answered by now; an offline one is not worth waiting for.
      const answered = yield* Effect.promise(() => Promise.race([everyServer, [server]]));
      return { catalog, notice, answered, everyServer };
    });
  // Both only need the token, so neither waits for the other. A failed library is held back until
  // the account has answered, which says first whether the sign-in is dead.
  return Effect.gen(function* () {
    const signedIn = yield* Effect.forkChild(Effect.result(account));
    const reading = yield* Effect.forkChild(Effect.result(library(signedIn)));
    const session = yield* Effect.fromResult(yield* Fiber.join(signedIn));
    const opened = yield* Fiber.join(reading);
    // plex.tv may have a newer access token for a server that refuses this one.
    const { catalog, notice, answered, everyServer } = yield* refusedByServer(opened)
      ? library(signedIn)
      : Effect.fromResult(opened);
    const ready: Ready = { client, session, servers: answered, catalog, visited: new Map() };
    const result: Opened = { ready, notice, everyServer };
    return result;
  });
}

/** Opens the account on its preferred server, or says why that cannot be done now. */
export async function openAccount(
  client: WebClient,
  token: string,
  options: {
    readonly preferred: string | undefined;
    /** The server to prefer if the account does not have that one. */
    readonly otherwise?: string | undefined;
    /** How many tries failed before this one: a slow server gets longer each time. */
    readonly tries?: number;
    readonly signal?: AbortSignal;
    /** Hears of the account's servers as soon as plex.tv has answered. */
    readonly onListed?: (servers: readonly ListedServer[]) => void;
    /** Hears what Home shows, before all of the server has been read. */
    readonly onHome?: (ready: Ready) => void;
  },
): Promise<Outcome<Opened, Unreached>> {
  const { preferred, otherwise, tries = 0, signal = new AbortController().signal } = options;
  const { onListed, onHome } = options;
  const result = await runCancellable(
    load(client, token, {
      preferred,
      otherwise,
      identityTimeoutMs: Reaching.identityTimeoutMs(tries),
      onHome,
      ...(onListed === undefined ? {} : { onListed }),
    }),
    signal,
  );
  // Nobody listens to a try that was given up on.
  if (result === undefined) return { kind: "Failed", failure: { why: "Plex" } };
  if (Result.isSuccess(result)) return { kind: "Opened", value: result.success };
  return result.failure.kind === "Rejected"
    ? result.failure
    : { kind: "Failed", failure: result.failure.failure };
}

/** One light request, which says whether a server is there. That it refuses means that it is. */
const look = (client: WebClient, server: VerifiedServer, timeoutMs: number) =>
  client.sections(server).pipe(
    Effect.timeoutOrElse({
      duration: timeoutMs,
      orElse: () =>
        Effect.fail(
          new NetworkError({
            operation: "Look whether the server answers",
            url: server.uri,
            message: "The Plex server did not answer.",
            detail: `No answer from ${server.uri} within ${timeoutMs} ms.`,
          }),
        ),
    }),
  );

export const serverAnswers = async (client: WebClient, server: VerifiedServer) => {
  const answer = await runResult(look(client, server, Reaching.identityTimeoutMs(0)));
  return Result.isSuccess(answer) || !isUnanswered(answer.failure);
};

/**
 * Gets back to a server that had gone, where it was or wherever plex.tv says it is now. Its own
 * address is enough: plex.tv may be what does not answer.
 */
export async function reopenServer(
  client: WebClient,
  token: string,
  server: VerifiedServer,
  options: { readonly tries: number; readonly signal: AbortSignal },
): Promise<Outcome<Read, Unreached>> {
  const { machineIdentifier, name } = server;
  const timeoutMs = Reaching.identityTimeoutMs(options.tries);
  const attempt = Effect.gen(function* () {
    const elsewhere = yield* Effect.forkChild(
      client
        .openServer({ token }, { preferred: machineIdentifier, identityTimeoutMs: timeoutMs })
        .pipe(Effect.result),
    );
    const there = yield* Effect.result(look(client, server, timeoutMs));
    if (Result.isSuccess(there) || !isUnanswered(there.failure)) {
      yield* Fiber.interrupt(elsewhere);
      return yield* loadServer(client, server).pipe(
        Effect.mapError((error) => notRead(error, server, undefined)),
      );
    }
    const gone: Unreached = {
      why: there.failure instanceof NetworkError ? "Server" : "ServerError",
      server: { machineIdentifier, name },
    };
    const opened = yield* Fiber.join(elsewhere);
    if (Result.isFailure(opened)) {
      const failure = notOpened(opened.failure);
      // Whatever plex.tv has to say, it is the server that the page is missing.
      const known = failure.kind === "Unreached" && failure.failure.server !== undefined;
      if (known || failure.kind === "Rejected") return yield* Effect.fail(failure);
      return yield* Effect.fail(unreached({ ...gone, servers: failure.failure.servers }));
    }
    const { server: found, choices } = opened.success;
    if (found.machineIdentifier !== machineIdentifier)
      return yield* Effect.fail(unreached({ ...gone, servers: yield* choices }));
    return yield* loadServer(client, found).pipe(
      Effect.catch((error) =>
        choices.pipe(Effect.flatMap((all) => Effect.fail(notRead(error, found, all)))),
      ),
    );
  });
  const result = await runCancellable(attempt, options.signal);
  // Nobody listens to a try that was given up on.
  if (result === undefined) return { kind: "Failed", failure: { why: "Server" } };
  if (Result.isSuccess(result)) return { kind: "Opened", value: result.success };
  return result.failure.kind === "Rejected"
    ? result.failure
    : { kind: "Failed", failure: result.failure.failure };
}
