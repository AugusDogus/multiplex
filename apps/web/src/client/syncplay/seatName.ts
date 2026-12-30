import { Result, Schema as S } from "effect";
import type { ClientIdentity } from "../config";

const PlexSeat = S.Struct({ userID: S.Union([S.String, S.Int]) });
const decode = S.decodeUnknownResult(S.fromJsonString(PlexSeat));

/**
 * The name a seat joined with: `{"userID":"81","deviceIdentifier":...}`, as in Plex's own apps,
 * which show nobody who joined under another kind of name. Multiplex on phones and Apple TV still
 * joins with the account's username.
 */
export const SeatName = {
  /** The name this browser joins with. */
  of: (userId: number, identity: ClientIdentity): string =>
    JSON.stringify({
      userID: String(userId),
      deviceIdentifier: identity.clientIdentifier,
      deviceName: `${identity.product} ${identity.device}`,
    }),

  /** The Plex account in such a name. SyncPlay appends underscores to a name already taken. */
  account: (username: string): number | undefined => {
    if (!username.startsWith("{")) return undefined;
    const seat = decode(username.replace(/_+$/, ""));
    if (Result.isFailure(seat)) return undefined;
    const id = Number(seat.success.userID);
    return Number.isSafeInteger(id) && id > 0 ? id : undefined;
  },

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
