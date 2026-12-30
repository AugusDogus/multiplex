/**
 * Going on to the next episode together. A room's item never changes, so the next episode needs a
 * room of its own: one seat makes it, inviting the same people, and the others find it among their
 * rooms. Every seat works out by itself, from what all of them see, who does what.
 */
import { hostId, type Room, Together } from "../together";
import { SeatName } from "./seatName";

/** The part of a seat that tells whether it can start. */
type Seat = { readonly username: string; readonly isReady: boolean | null };

const sameItem = (a: string | undefined, b: string) => {
  const [one, other] = [
    a === undefined ? undefined : Together.parseSourceUri(a),
    Together.parseSourceUri(b),
  ];
  return (
    one !== undefined && one.machineIdentifier === other?.machineIdentifier && one.key === other.key
  );
};

/** By age, which Plex gives in whole seconds, and then by name: the same for every seat that looks. */
const byAge = (a: Room, b: Room) => (a.startsAt ?? 0) - (b.startsAt ?? 0) || (a.id < b.id ? -1 : 1);

export const Succession = {
  /** The other seats that go on by themselves. Other apps stay, and come through their invitation. */
  others: (names: Iterable<string>, own: string): readonly string[] =>
    [...names].filter((name) => name !== own && SeatName.sameApp(name, own)),

  /**
   * When it is this seat's turn to act for all: 0 is first, and whoever comes later only steps in
   * for one that did not. The room's host goes first, since the people in it are their friends.
   */
  turn: (names: Iterable<string>, own: string, host: number | undefined): number => {
    const rank = (name: string) => (SeatName.account(name) === host ? 0 : 1);
    return [...Succession.others(names, own), own]
      .toSorted((a, b) => rank(a) - rank(b) || (a < b ? -1 : 1))
      .indexOf(own);
  },

  /**
   * The room in which the people of `current` go on with `sourceUri`. Plex lists only rooms this
   * viewer is invited to; one left over from another evening is older than the one they are in.
   * Two seats can make one at the same moment: everybody takes the `first`, and leaves the `twins`.
   */
  find: (
    rooms: readonly Room[],
    current: Room,
    sourceUri: string,
    own: number,
  ): { readonly first: Room | undefined; readonly twins: readonly Room[] } => {
    const isNewer = (room: Room) =>
      room.startsAt === undefined ||
      current.startsAt === undefined ||
      room.startsAt >= current.startsAt;
    const known = new Set([own, hostId(current), ...current.users.map((user) => user.id)]);
    const isTheirs = (room: Room) => known.has(hostId(room));
    const found = rooms
      .filter(
        (room) => room.id !== current.id && sameItem(room.sourceUri, sourceUri) && isNewer(room),
      )
      .toSorted(byAge);
    // Whoever was invited after this seat opened the room is not known here, but makes rooms too.
    const first = found.find(isTheirs) ?? found[0];
    return { first, twins: found.filter((room) => room !== first && isTheirs(room)) };
  },

  /** Whether everybody who was `awaited` sits here, and all who go on by themselves can play. */
  isComplete: (seats: Iterable<Seat>, own: string, awaited: readonly string[]): boolean => {
    const here = [...seats].filter(
      (seat) => seat.username !== own && SeatName.sameApp(seat.username, own),
    );
    return (
      here.every((seat) => seat.isReady === true) &&
      awaited.every((name) => here.some((seat) => SeatName.same(seat.username, name)))
    );
  },
} as const;
