/**
 * The tokens of servers that the app shows from last time. They are not kept in the browser: plex.tv
 * names them again at each start, and whatever is asked of such a server waits for that.
 */
import { Effect } from "effect";
import type { PlexContext } from "./config";
import type { ListedServer, VerifiedServer } from "./discovery";

/**
 * In place of a token that plex.tv has not given yet. It is never sent. Not an empty one: a server
 * can do without, as the one on the front page does.
 */
export const awaitedToken = "(awaited)";

export const isAwaited = ({ accessToken }: Pick<VerifiedServer, "accessToken">) =>
  accessToken === awaitedToken;

export function makeServerAccess() {
  let tokens = new Map<string, string>();
  let waiting = new Map<string, Set<(token: string) => void>>();
  return {
    /** plex.tv has named the servers of the account. */
    tell: (servers: readonly ListedServer[]) => {
      for (const { machineIdentifier: id, accessToken } of servers) {
        tokens.set(id, accessToken);
        for (const give of waiting.get(id) ?? []) give(accessToken);
        waiting.delete(id);
      }
    },
    /** Another account or profile signs in, for which the same servers have other tokens. */
    forget: () => {
      tokens = new Map();
      waiting = new Map();
    },
    known: (id: string) => tokens.get(id),
    /** The token of a server, once it is known. */
    of: (id: string): Promise<string> => {
      const known = tokens.get(id);
      if (known !== undefined) return Promise.resolve(known);
      return new Promise((resolve) => {
        waiting.set(id, (waiting.get(id) ?? new Set()).add(resolve));
      });
    },
  };
}
export type ServerAccess = ReturnType<typeof makeServerAccess>;

/** `server` with its token, for which this waits if it has to. */
export const withAccess = (
  { access }: Pick<PlexContext, "access">,
  server: VerifiedServer,
): Effect.Effect<VerifiedServer> =>
  access === undefined || !isAwaited(server)
    ? Effect.succeed(server)
    : Effect.promise(() => access.of(server.machineIdentifier)).pipe(
        Effect.map((accessToken) => ({ ...server, accessToken })),
      );

/** The same for what cannot wait, such as the last word of a page that closes. */
export const withAccessNow = (
  { access }: Pick<PlexContext, "access">,
  server: VerifiedServer,
): VerifiedServer => {
  const accessToken = isAwaited(server) ? access?.known(server.machineIdentifier) : undefined;
  return accessToken === undefined ? server : { ...server, accessToken };
};
