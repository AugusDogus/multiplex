import { Result, Schema as S } from "effect";
import type { ClientIdentity } from "../config";

const PlexSeat = S.Struct({
  userID: S.Union([S.String, S.Int]),
  deviceName: S.optionalKey(S.String),
});
const decode = S.decodeUnknownResult(S.fromJsonString(PlexSeat));

/**
 * The name a seat joined with: `{"userID":"81","deviceIdentifier":...}`, as in Plex's own apps,
 * which show nobody who joined under another kind of name. Older apps of ours joined with the
 * account's username.
 */
/** What such a name says. SyncPlay appends underscores to a name already taken. */
const read = (username: string) =>
  username.startsWith("{") ? Result.getOrUndefined(decode(username.replace(/_+$/, ""))) : undefined;

export const SeatName = {
  /** The name this browser joins with. */
  of: (userId: number, identity: ClientIdentity): string =>
    JSON.stringify({
      userID: String(userId),
      deviceIdentifier: identity.clientIdentifier,
      deviceName: `${identity.product} ${identity.device}`,
    }),

  /** The Plex account in such a name. */
  account: (username: string): number | undefined => {
    const id = Number(read(username)?.userID);
    return Number.isSafeInteger(id) && id > 0 ? id : undefined;
  },

  /**
   * Whether the seat goes on to the next episode by itself, as every app of ours does. They join as
   * "Multiplex Web", "Multiplex Android" and so on, and consoles as "Multiplex".
   */
  goesOn: (username: string): boolean => /^Multiplex( |$)/.test(read(username)?.deviceName ?? ""),

  /** Whether two names are one person's: a second device gets the first one's name and underscores. */
  same: (a: string, b: string): boolean => a.replace(/_+$/, "") === b.replace(/_+$/, ""),

  /** What to call the seat, given everyone the room lists. */
  shown: (
    username: string,
    people: readonly { readonly id: number; readonly title: string }[],
  ): string => {
    if (!username.startsWith("{")) return username;
    const id = SeatName.account(username);
    return people.find((person) => person.id === id)?.title ?? "Plex user";
  },
} as const;
