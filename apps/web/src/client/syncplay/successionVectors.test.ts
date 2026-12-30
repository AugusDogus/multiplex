import { describe, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Fiber, Schema as S } from "effect";
import { TestClock } from "effect/testing";
import raw from "../../../../../spec/conformance/succession.vectors.json";
import { HttpStatusError } from "../errors";
import type { WebClient } from "../index";
import type { MediaItem } from "../library";
import { NextRoom, nextRoomTimes } from "../nextRoom";
import type { Room } from "../together";
import { SeatName } from "./seatName";
import type { Seat, SyncPlaySession } from "./session";
import { Succession } from "./succession";

const Listed = S.Struct({
  id: S.String,
  createdBy: S.optionalKey(S.Int),
  startsAt: S.optionalKey(S.Int),
  sourceUri: S.String,
  users: S.Array(S.Int),
});
const ReadySeat = S.Struct({ name: S.String, isReady: S.NullOr(S.Boolean) });
const Case = { id: S.String, rule: S.String };
const Vectors = S.Struct({
  times: S.Struct({
    lookMs: S.Int,
    turnMs: S.Int,
    settleMs: S.Int,
    comeMs: S.Int,
    graceMs: S.Int,
    startMs: S.Int,
  }),
  seatVectors: S.NonEmptyArray(
    S.Struct({ ...Case, seat: S.String, goesOn: S.Boolean, account: S.NullOr(S.Int) }),
  ),
  turnVectors: S.NonEmptyArray(
    S.Struct({
      ...Case,
      seats: S.Array(S.String),
      hostId: S.NullOr(S.Int),
      order: S.Array(S.String),
    }),
  ),
  nextRoomVectors: S.NonEmptyArray(
    S.Struct({
      ...Case,
      ownId: S.Int,
      current: Listed,
      sourceUri: S.String,
      rooms: S.Array(Listed),
      first: S.NullOr(S.String),
      twins: S.Array(S.String),
    }),
  ),
  completeVectors: S.NonEmptyArray(
    S.Struct({
      ...Case,
      own: S.String,
      seats: S.Array(ReadySeat),
      awaited: S.Array(S.String),
      isComplete: S.Boolean,
    }),
  ),
  openVectors: S.NonEmptyArray(
    S.Struct({
      ...Case,
      own: S.String,
      seats: S.Array(S.String),
      hostId: S.Int,
      members: S.Array(S.Int),
      friends: S.Array(S.Int),
      refusesOthers: S.Boolean,
      why: S.Literals(["Asked", "Due"]),
      listed: S.Array(S.Struct({ atMs: S.Int, room: Listed })),
      expect: S.Struct({
        looksAtMs: S.Array(S.Int),
        makes: S.Array(S.Struct({ atMs: S.Int, users: S.Array(S.Int) })),
        takes: S.String,
        leaves: S.Array(S.String),
        doneAtMs: S.Int,
      }),
    }),
  ),
  startVectors: S.NonEmptyArray(
    S.Struct({
      ...Case,
      own: S.String,
      hostId: S.Int,
      awaited: S.Array(S.String),
      events: S.Array(
        S.Struct({
          atMs: S.Int,
          seats: S.optionalKey(S.Array(ReadySeat)),
          hasStarted: S.optionalKey(S.Literal(true)),
        }),
      ),
      startsAtMs: S.NullOr(S.Int),
    }),
  ),
});
const spec = S.decodeUnknownSync(Vectors)(raw);

type Rooms = WebClient["rooms"];
const user = (id: number) => ({ id, title: `Viewer ${id}` });
const roomOf = ({ users, ...room }: typeof Listed.Type): Room => ({
  ...room,
  title: "An episode",
  users: users.map(user),
});
const seatsOf = (seats: readonly (typeof ReadySeat.Type)[]) =>
  new Map<string, Seat>(
    seats.map(({ name, isReady }) => [name, { username: name, isReady }] as const),
  );

test("the times are the shared ones", () => {
  expect(spec.times).toEqual(nextRoomTimes);
});

test.each(spec.seatVectors)("$id", ({ seat, goesOn, account }) => {
  expect(SeatName.goesOn(seat)).toBe(goesOn);
  expect(SeatName.account(seat) ?? null).toBe(account);
});

test.each(spec.turnVectors)("$id", ({ seats, hostId, order }) => {
  for (const names of [seats, seats.toReversed()])
    expect(order.map((own) => Succession.turn(names, own, hostId ?? undefined))).toEqual(
      order.map((_, turn) => turn),
    );
  // Nobody else has a turn.
  expect(seats.filter(SeatName.goesOn).toSorted()).toEqual(order.toSorted());
});

test.each(spec.nextRoomVectors)("$id", ({ rooms, current, sourceUri, ownId, first, twins }) => {
  const found = Succession.find(rooms.map(roomOf), roomOf(current), sourceUri, ownId);
  expect(found.first?.id ?? null).toBe(first);
  expect(found.twins.map(({ id }) => id)).toEqual([...twins]);
});

test.each(spec.completeVectors)("$id", ({ own, seats, awaited, isComplete }) => {
  expect(Succession.isComplete(seatsOf(seats).values(), own, awaited)).toBe(isComplete);
});

/** Runs `effect` on a clock of its own, up to a minute after `begin` was called with that clock. */
const onTestClock = (effect: (now: () => number) => Effect.Effect<void>) =>
  Effect.runPromise(
    Effect.scoped(
      Effect.gen(function* () {
        const clock = yield* TestClock.testClockWith(Effect.succeed);
        yield* effect(() => clock.currentTimeMillisUnsafe());
      }).pipe(Effect.provide(TestClock.layer())),
    ),
  );

const next: MediaItem = fromPartial({ key: "/library/metadata/204", title: "The next one" });
const current: Room = {
  id: "now",
  title: "This one",
  startsAt: 900,
  users: [],
};

describe("who makes the room, and when", () => {
  test.each(spec.openVectors)("$id", (vector) =>
    onTestClock((now) =>
      Effect.gen(function* () {
        const ownId = SeatName.account(vector.own) ?? 0;
        const looksAtMs: number[] = [];
        const makes: { readonly atMs: number; readonly users: readonly number[] }[] = [];
        const leaves: string[] = [];
        let mine: Room | undefined;
        const refused = new HttpStatusError({
          operation: "Create",
          url: "",
          status: 403,
          message: "no",
          detail: "",
        });
        const create: Rooms["create"] = (_session, input) =>
          Effect.suspend(() => {
            const users = input.users ?? [];
            makes.push({ atMs: now(), users });
            if (vector.refusesOthers && users.some((id) => !vector.friends.includes(id)))
              return Effect.fail(refused);
            mine = {
              id: "mine",
              title: input.title,
              sourceUri: input.sourceUri,
              createdBy: ownId,
              startsAt: 1_000,
              users: [ownId, ...users].map(user),
            };
            return Effect.succeed(mine);
          });
        const leave: Rooms["leave"] = (_session, id) => Effect.sync(() => void leaves.push(id));
        const client: WebClient = fromPartial({
          friends: () => Effect.succeed(vector.friends.map((id) => ({ id }))),
          rooms: {
            list: () =>
              Effect.sync(() => {
                looksAtMs.push(now());
                const others = vector.listed.filter(({ atMs }) => atMs <= now());
                return [...others.map(({ room }) => roomOf(room)), ...(mine ? [mine] : [])];
              }),
            get: () => Effect.succeed({ ...current, users: vector.members.map(user) }),
            create,
            leave,
          },
        });
        const from = {
          room: { ...current, createdBy: vector.hostId, users: vector.members.map(user) },
          server: { machineIdentifier: "pms" },
          sync: {
            username: () => vector.own,
            seats: () => seatsOf(vector.seats.map((name) => ({ name, isReady: true }))),
          },
        };
        let doneAtMs: number | undefined;
        const opening = yield* Effect.forkChild(
          NextRoom.open(client, fromPartial({ user: { id: ownId } }), from, next, vector.why).pipe(
            Effect.tap(() => Effect.sync(() => (doneAtMs = now()))),
          ),
        );
        yield* TestClock.adjust(60_000);
        const { room } = yield* Effect.orDie(Fiber.join(opening));
        const seen: unknown = { looksAtMs, makes, takes: room.id, leaves, doneAtMs };
        expect(seen).toEqual(vector.expect);
      }),
    ),
  );
});

describe("who starts the room, and when", () => {
  test.each(spec.startVectors)("$id", (vector) =>
    onTestClock((now) =>
      Effect.gen(function* () {
        let seats: ReadonlyMap<string, Seat> = new Map();
        let hasStarted = false;
        const started: { atMs: number | null } = { atMs: null };
        const listeners = new Set<() => void>();
        const sync: SyncPlaySession = fromPartial({
          username: () => vector.own,
          seats: () => seats,
          hasAuthoritativeState: () => hasStarted,
          subscribe: (listener: () => void) => {
            listeners.add(listener);
            return () => listeners.delete(listener);
          },
          setPaused: () =>
            Effect.sync(() => {
              started.atMs = now();
            }),
        });
        const room = { ...current, createdBy: vector.hostId };
        const starting = yield* Effect.forkChild(NextRoom.start(sync, room, vector.awaited));
        for (const event of vector.events) {
          yield* TestClock.adjust(event.atMs - now());
          if (event.seats) seats = seatsOf(event.seats);
          hasStarted ||= event.hasStarted === true;
          for (const listener of listeners) listener();
        }
        yield* TestClock.adjust(60_000);
        yield* Effect.orDie(Fiber.join(starting));
        expect(started.atMs).toBe(vector.startsAtMs);
      }),
    ),
  );
});
