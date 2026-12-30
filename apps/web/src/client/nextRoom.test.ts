import { afterEach, beforeEach, describe, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import { Auth, type Session } from "./auth";
import { ClientIdentity, Endpoints } from "./config";
import { HttpStatusError, NetworkError } from "./errors";
import { createWebClient, type WebClient } from "./index";
import type { MediaItem } from "./library";
import { NextRoom } from "./nextRoom";
import { type Room, Together } from "./together";

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(effect);
const times = { lookMs: 20, turnMs: 200, settleMs: 40, comeMs: 150, graceMs: 300, startMs: 150 };
const machineIdentifier = "multiplex-local-pms";
const server = { machineIdentifier };
const next: MediaItem = fromPartial({
  ratingKey: "204",
  key: "/library/metadata/204",
  type: "episode",
  title: "The second one",
});

let emulator: ReturnType<typeof startEmulator>;
beforeEach(() => {
  emulator = startEmulator(0);
});
afterEach(async () => {
  await emulator.stop();
});

async function person(name: string) {
  const endpoints = Endpoints.emulator(emulator.url.origin);
  const client = createWebClient({ endpoints, identity: ClientIdentity.make(name) });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const token = await run(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
  return { client, session: await run(client.signIn(token)) };
}
type Person = Awaited<ReturnType<typeof person>>;

/** Everybody seated in a room for the first episode, which the first one made. */
async function watching(...people: readonly [Person, ...Person[]]) {
  const [host, ...guests] = people;
  const room = await run(
    host.client.rooms.create(host.session, {
      title: "The first one",
      sourceUri: Together.sourceUri(machineIdentifier, "/library/metadata/203"),
      users: guests.map(({ session }) => session.user.id),
    }),
  );
  const seats = await Promise.all(
    people.map(async ({ client, session }) => ({
      client,
      session,
      from: { room, server, sync: await run(client.syncplay(session, room)) },
    })),
  );
  await Promise.all(
    seats.map(({ from }) =>
      run(from.sync.waitUntil("all seats", () => from.sync.seats().size === people.length)),
    ),
  );
  return seats;
}
type SeatOf = Awaited<ReturnType<typeof watching>>[number];
const open = ({ client, session, from }: SeatOf, why: "Asked" | "Due" = "Due") =>
  run(NextRoom.open(client, session, from, next, why, times));
const roomsForNext = async ({ client, session }: Person) =>
  (await run(client.rooms.list(session))).filter(
    (room) => room.sourceUri === Together.sourceUri(machineIdentifier, next.key),
  );

describe("two seats at the end of an episode", () => {
  test("make one room between them, and it starts once both can play", async () => {
    const seats = await watching(await person("ann"), await person("bob"));
    const opened = await Promise.all(seats.map((seat) => open(seat)));
    const [mine, theirs] = opened;
    expect(mine?.room.id).toBe(theirs?.room.id ?? "none");
    expect(opened.map(({ leftOut }) => leftOut)).toEqual([[], []]);
    const [host] = seats;
    if (!host || !mine) throw new Error("nobody is here");
    expect(await roomsForNext(host)).toHaveLength(1);
    expect(mine.room.createdBy).toBe(host.session.user.id);
    expect(mine.room.users.map(({ id }) => id).toSorted()).toEqual(
      seats.map(({ session }) => session.user.id).toSorted(),
    );

    const syncs = await Promise.all(
      seats.map(({ client, session }) => run(client.syncplay(session, mine.room))),
    );
    const [one, other] = syncs;
    if (!one || !other) throw new Error("nobody is here");
    const started = Promise.all([
      run(NextRoom.start(one, mine.room, [other.username()], { ...times, comeMs: 5_000 })),
      run(NextRoom.start(other, mine.room, [one.username()], { ...times, comeMs: 5_000 })),
    ]);
    await run(one.setReady(true));
    await Bun.sleep(80);
    expect(one.hasAuthoritativeState()).toBe(false);
    await run(other.setReady(true));
    await started;
    await run(other.waitUntil("the start", () => !other.state().paused));
    expect(one.state().paused).toBe(false);
    // Only one of them started it.
    expect(other.state().commandId).toBe(1);
    for (const { from } of seats) from.sync.close();
    for (const sync of syncs) sync.close();
  });

  test("asking at the same moment still end in one room", async () => {
    const seats = await watching(await person("ann"), await person("bob"));
    const opened = await Promise.all(seats.map((seat) => open(seat, "Asked")));
    expect(new Set(opened.map(({ room }) => room.id)).size).toBe(1);
    await Promise.all(seats.map(async (seat) => expect(await roomsForNext(seat)).toHaveLength(1)));
    for (const { from } of seats) from.sync.close();
  });

  test("the second makes the room when the first stays behind, and starts it alone", async () => {
    const seats = await watching(await person("ann"), await person("bob"));
    const [host, guest] = seats;
    if (!host || !guest) throw new Error("nobody is here");
    const { room } = await open(guest);
    expect(room.createdBy).toBe(guest.session.user.id);
    const sync = await run(guest.client.syncplay(guest.session, room));
    await run(sync.setReady(true));
    await run(NextRoom.start(sync, room, [host.from.sync.username()], times));
    expect(sync.state().paused).toBe(false);
    // Play Now, later: it joins the room that is there.
    expect((await open(host, "Asked")).room.id).toBe(room.id);
    sync.close();
    for (const { from } of seats) from.sync.close();
  });

  test("one who came but still loads is waited for longer than one who did not come", async () => {
    const [host, guest] = await watching(await person("ann"), await person("bob"));
    if (!host || !guest) throw new Error("nobody is here");
    const { room } = await open(host);
    const [one, other] = await Promise.all(
      [host, guest].map(({ client, session }) => run(client.syncplay(session, room))),
    );
    if (!one || !other) throw new Error("nobody is here");
    await run(one.waitUntil("the other seat", () => one.seats().size === 2));
    await run(one.setReady(true));
    const start = run(
      NextRoom.start(one, room, [other.username()], { ...times, comeMs: 60, graceMs: 2_000 }),
    );
    await Bun.sleep(200);
    expect(one.hasAuthoritativeState()).toBe(false);
    await run(other.setReady(true));
    await start;
    expect(one.state().paused).toBe(false);
    for (const { sync } of [host.from, guest.from, { sync: one }, { sync: other }]) sync.close();
  });

  test("leaving the old room takes out only who leaves", async () => {
    const [host, guest] = await watching(await person("ann"), await person("bob"));
    if (!host || !guest) throw new Error("nobody is here");
    await run(host.client.rooms.leave(host.session, host.from.room.id));
    expect(guest.from.sync.isOpen()).toBe(true);
    const left = await run(guest.client.rooms.get(guest.session, host.from.room.id));
    expect(left.users.map(({ id }) => id)).toEqual([guest.session.user.id]);
    for (const { from } of [host, guest]) from.sync.close();
  });
});

describe("when Plex does not do as asked", () => {
  const users = [
    { id: 1, title: "Ann" },
    { id: 2, title: "Bob" },
    { id: 3, title: "Cat" },
  ];
  const from = {
    room: { id: "now", title: "The first one", createdBy: 2, users } satisfies Room,
    server,
    sync: { username: () => "ann", seats: () => new Map() },
  };
  const session: Session = fromPartial({ user: { id: 1 } });
  type Rooms = WebClient["rooms"];
  const client = (create: Rooms["create"], friends: readonly number[] = []): WebClient =>
    fromPartial({
      friends: () => Effect.succeed(friends.map((id) => ({ id }))),
      rooms: {
        list: () => Effect.succeed([]),
        get: () => Effect.succeed(from.room),
        create,
      },
    });
  const made = (ids: readonly number[] = []): Room => ({
    id: "next",
    title: next.title,
    users: users.filter(({ id }) => id === 1 || ids.includes(id)),
  });
  const attempt = (withClient: WebClient) =>
    run(Effect.result(NextRoom.open(withClient, session, from, next, "Due", times)));

  test("friends of others who may not be invited are left out, and named", async () => {
    const refused = new HttpStatusError({
      operation: "Create",
      url: "",
      status: 403,
      message: "no",
      detail: "",
    });
    const only = client(
      (_session, input) =>
        input.users?.includes(3) ? Effect.fail(refused) : Effect.succeed(made(input.users)),
      [2],
    );
    const result = await attempt(only);
    expect(Result.isSuccess(result) ? result.success.leftOut : result).toEqual(["Cat"]);
  });

  test("somebody Plex leaves out without a word is named too", async () => {
    const result = await attempt(client(() => Effect.succeed(made([3]))));
    expect(Result.isSuccess(result) ? result.success.leftOut : result).toEqual(["Bob"]);
  });

  test("a lost connection is a failure, not a smaller room", async () => {
    let asked = 0;
    const offline = new NetworkError({ operation: "Create", url: "", message: "off", detail: "" });
    const result = await attempt(
      client(() => {
        asked += 1;
        return Effect.fail(offline);
      }, [2, 3]),
    );
    expect(Result.isFailure(result) ? result.failure : result).toBe(offline);
    expect(asked).toBe(1);
  });
});
