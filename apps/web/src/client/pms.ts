import { Effect, type Schema as S } from "effect";
import { withAccess } from "./access";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { UnsafeServerPath } from "./errors";
import { requestJson, requestVoid } from "./http";
import { ServerPath } from "./serverPath";

type Method = "GET" | "POST" | "PUT" | "DELETE";

/** A server-relative path on the verified server; anything else is refused before any token is sent. */
export function resolve(server: VerifiedServer, op: string, path: string) {
  return Effect.fromResult(ServerPath.resolve(server.uri, path)).pipe(
    Effect.mapError(
      (why) =>
        new UnsafeServerPath({
          key: path,
          message:
            "The Plex server named an address that Multiplex does not trust, so nothing was sent there. Pick something else.",
          detail: `${op}: ${why}, so the server token was not sent.`,
        }),
    ),
  );
}

/** One same-origin PMS JSON call with the server token, decoded at the boundary. */
export function pms<A>(
  ctx: PlexContext,
  server: VerifiedServer,
  op: string,
  path: string,
  schema: S.Decoder<A>,
  method: Method = "GET",
) {
  return Effect.gen(function* () {
    const url = yield* resolve(server, op, path);
    const { accessToken: token } = yield* withAccess(ctx, server);
    return yield* requestJson(op, url, schema, { identity: ctx.identity, token, method });
  });
}

/** A same-origin PMS call whose response body is irrelevant (timeline, scrobble, stream choice). */
export function pmsVoid(
  ctx: PlexContext,
  server: VerifiedServer,
  op: string,
  path: string,
  method: Method = "GET",
) {
  return Effect.gen(function* () {
    const url = yield* resolve(server, op, path);
    const { accessToken: token } = yield* withAccess(ctx, server);
    return yield* requestVoid(op, url, { identity: ctx.identity, token, method });
  });
}

export const query = (params: Record<string, string | number>) =>
  new URLSearchParams(
    Object.entries(params).map(([name, value]): [string, string] => [name, String(value)]),
  ).toString();
