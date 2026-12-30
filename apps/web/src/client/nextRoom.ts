/** The room for the next episode: finding or making it, and starting it once the others are there. */
import { Effect, Result } from "effect";
import type { Session } from "./auth";
import { HttpStatusError, type RequestError } from "./errors";
import type { WebClient } from "./index";
import type { MediaItem } from "./library";
import type { SyncPlaySession } from "./syncplay/session";
import { Succession } from "./syncplay/succession";
import { hostId, type Room, Together } from "./together";

/** What a seat goes on from. */
type Seated = {
  readonly room: Room;
  readonly sync: Pick<SyncPlaySession, "seats" | "username">;
  readonly server: { readonly machineIdentifier: string };
};

export type NextRoom = {
  readonly room: Room;
  /** Who was in the room before, and could not be invited to this one. */
  readonly leftOut: readonly string[];
};

export const nextRoomTimes = {
  /** Between two looks at the list of rooms. */
  lookMs: 1_500,
  /** How long each seat gives the one before it to make the room, which takes Plex half a second. */
  turnMs: 2_500,
  /** How long a room that another seat makes at the same moment can take to be listed. */
  settleMs: 1_000,
  /** How long the first one ready waits for others to come, who may stay behind on purpose. */
  comeMs: 2_500,
  /** How long it then waits for those who came to load. */
  graceMs: 5_000,
  /** How long each seat gives the one before it to start the room. */
  startMs: 2_000,
} as const;
type Times = { readonly [K in keyof typeof nextRoomTimes]: number };

const uriOf = (from: Seated, next: MediaItem) =>
  Together.sourceUri(from.server.machineIdentifier, next.key);

/** Plex understood, and said no to what was asked, not to this sign-in or to so many requests. */
const isRefusal = (error: RequestError) =>
  error instanceof HttpStatusError &&
  error.status >= 400 &&
  error.status < 500 &&
  error.status !== 401 &&
  error.status !== 429;

export const NextRoom = {
  /** The room that somebody has made for `next`, if there is one. Leaves those made twice. */
  look: (client: WebClient, session: Session, from: Seated, next: MediaItem) =>
    client.rooms.list(session).pipe(
      Effect.map((rooms) => Succession.find(rooms, from.room, uriOf(from, next), session.user.id)),
      Effect.tap(({ twins }) =>
        // Plex ends a room nobody is in any more. Until then it only stays in a list.
        Effect.forEach(twins, (twin) => Effect.ignore(client.rooms.leave(session, twin.id))),
      ),
      Effect.map(({ first }) => first),
    ),

  /**
   * The room for `next`. Made here when it is this seat's turn, or at once when the viewer asked
   * for it; otherwise the seat before this one makes it.
   */
  open: (
    client: WebClient,
    session: Session,
    from: Seated,
    next: MediaItem,
    why: "Asked" | "Due",
    times: Times = nextRoomTimes,
  ): Effect.Effect<NextRoom, RequestError> =>
    Effect.gen(function* () {
      const look = NextRoom.look(client, session, from, next);
      const { room, sync } = from;
      const names = [...sync.seats().keys()];
      const others = Succession.others(names, sync.username()).length;
      const turn = why === "Asked" ? 0 : Succession.turn(names, sync.username(), hostId(room));

      /** Looks for as long as `turns` last. A look that fails is made up for by the next one. */
      const lookFor = Effect.fnUntraced(function* (turns: number) {
        for (let left = turns * times.turnMs; left > 0; left -= times.lookMs) {
          const found = yield* Effect.result(look);
          if (Result.isSuccess(found) && found.success) return found.success;
          yield* Effect.sleep(Math.min(left, times.lookMs));
        }
        return undefined;
      });
      /** `found`, or the one that another seat made at the same moment and everybody takes. */
      const settled = (found: Room) =>
        Effect.sleep(times.settleMs).pipe(
          Effect.andThen(look),
          Effect.map((first) => first ?? found),
          Effect.catch(() => Effect.succeed(found)),
        );

      // The last look also finds the room of an earlier try whose answer got lost.
      const found = (yield* lookFor(turn)) ?? (yield* look);
      if (found) return { room: others > 1 ? yield* settled(found) : found, leftOut: [] };

      // Friends may have been invited since this seat opened the room, and others have left it.
      const now = yield* Effect.result(client.rooms.get(session, room.id));
      const members = (Result.isSuccess(now) ? now.success : room).users.filter(
        (user) => user.id !== session.user.id,
      );
      const create = (users: readonly number[]) =>
        client.rooms
          .create(session, { title: next.title, sourceUri: uriOf(from, next), users })
          .pipe(Effect.flatMap((made) => (others > 0 ? settled(made) : Effect.succeed(made))));
      const missing = (made: Room) =>
        members
          .filter((user) => !made.users.some(({ id }) => id === user.id))
          .map((user) => user.title);

      const made = yield* Effect.result(create(members.map((user) => user.id)));
      if (Result.isSuccess(made)) return { room: made.success, leftOut: missing(made.success) };
      if (!isRefusal(made.failure)) return yield* Effect.fail(made.failure);
      // Not everybody here has to be a friend of this viewer's. Another seat may be allowed to.
      const theirs = yield* lookFor(others);
      if (theirs) return { room: theirs, leftOut: [] };
      const { failure } = made;
      const friends = yield* client.friends(session).pipe(Effect.mapError(() => failure));
      const allowed = members.filter((user) => friends.some((friend) => friend.id === user.id));
      const smaller = yield* create(allowed.map((user) => user.id));
      return { room: smaller, leftOut: missing(smaller) };
    }),

  /**
   * Starts the room once this player can play and those `awaited` can too, or have had their time.
   * One seat does it, and the next one if it did not.
   */
  start: (
    sync: SyncPlaySession,
    room: Room,
    awaited: readonly string[],
    times: Times = nextRoomTimes,
  ) =>
    Effect.gen(function* () {
      const own = sync.username();
      const seats = () => sync.seats();
      const isStarted = () => sync.hasAuthoritativeState();
      yield* until(sync, () => isStarted() || seats().get(own)?.isReady === true);
      const complete = (names: readonly string[]) =>
        until(sync, () => isStarted() || Succession.isComplete(seats().values(), own, names));
      yield* complete(awaited).pipe(Effect.timeoutOption(times.comeMs));
      yield* complete([]).pipe(Effect.timeoutOption(times.graceMs));
      const turn = Succession.turn(seats().keys(), own, hostId(room));
      if (turn > 0) yield* until(sync, isStarted).pipe(Effect.timeoutOption(turn * times.startMs));
      if (!isStarted()) yield* sync.setPaused(false, 0);
    }),
} as const;

/** Waits for as long as it takes. */
const until = (sync: Pick<SyncPlaySession, "subscribe">, holds: () => boolean) =>
  Effect.callback<void>((resume) => {
    if (holds()) return resume(Effect.void);
    const stop = sync.subscribe(() => {
      if (!holds()) return;
      stop();
      resume(Effect.void);
    });
    return Effect.sync(stop);
  });
