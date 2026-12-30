import { afterEach, beforeEach, describe, expect, test } from "bun:test";
import { startEmulator, Status } from "@multiplex/emulate";
import { Effect, Schema as S } from "effect";
import { Auth } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient } from "../client/index";
import { RoomLinks } from "./roomLinks";
import { roomOfLink } from "./Rooms";

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(effect);

let emulator: ReturnType<typeof startEmulator>;
beforeEach(() => {
  emulator = startEmulator(0);
});
afterEach(async () => {
  await emulator.stop();
});

async function signedIn(name: string) {
  const endpoints = Endpoints.emulator(emulator.url.origin);
  const client = createWebClient({ endpoints, identity: ClientIdentity.make(name) });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const token = await run(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }));
  return { client, session: await run(client.signIn(token)) };
}

/** A signed-in host who has started a room and sits in it. */
async function hosting() {
  const { client, session } = await signedIn("room-links");
  const join = async (title: string) => {
    const room = await run(
      client.rooms.create(session, { title, sourceUri: "server://pms/library/metadata/101" }),
    );
    return { room, sync: await run(client.syncplay(session, room)) };
  };
  const titles = async () => (await run(client.rooms.list(session))).map((room) => room.title);
  return { join, titles };
}

/** Sockets the emulator still counts as seated. */
async function seated() {
  const response = await fetch(new URL("/emulate/status", emulator.url));
  return S.decodeUnknownSync(Status)(await response.json()).clients;
}
async function untilSeated(count: number) {
  const deadline = Date.now() + 2000;
  // oxlint-disable-next-line no-await-in-loop
  while ((await seated()) !== count && Date.now() < deadline) await Bun.sleep(5);
  expect(await seated()).toBe(count);
}

describe("closing a Watch Together player", () => {
  test("keeps the seat and the room, and the same link reopens it", async () => {
    const { join, titles } = await hosting();
    const joined = await join("Movie Night");
    const links = RoomLinks.make<typeof joined>();

    expect(links.exit(joined)).toBe("Kept");
    expect(joined.sync.isOpen()).toBe(true);
    expect(await seated()).toBe(1);
    expect(await titles()).toEqual(["Movie Night"]);

    expect(links.resume("another-room")).toBeUndefined();
    expect(links.resume(joined.room.id)).toBe(joined);
    // It is on screen again, so nothing is kept to resume twice or to drop.
    expect(links.resume(joined.room.id)).toBeUndefined();
    links.drop();
    expect(joined.sync.isOpen()).toBe(true);
  });

  test("Leave Room gives the seat up, once and for that room only", async () => {
    const { join } = await hosting();
    const joined = await join("Movie Night");
    const links = RoomLinks.make<typeof joined>();
    links.leave(joined.room.id);
    expect(links.exit(joined)).toBe("Left");
    expect(joined.sync.isOpen()).toBe(false);
    expect(links.resume(joined.room.id)).toBeUndefined();
    await untilSeated(0);

    const next = await join("Encore");
    expect(links.exit(next)).toBe("Kept");
  });

  test("a second room replaces the kept link but does not end the first room", async () => {
    const { join, titles } = await hosting();
    const first = await join("First");
    const second = await join("Second");
    const links = RoomLinks.make<typeof first>();
    links.exit(first);
    links.exit(second);
    expect(first.sync.isOpen()).toBe(false);
    expect(links.resume(first.room.id)).toBeUndefined();
    await untilSeated(1);
    expect(await titles()).toEqual(["First", "Second"]);
  });

  test("a kept link that dropped meanwhile is not resumed, so opening the room reconnects", async () => {
    const { join } = await hosting();
    const joined = await join("Movie Night");
    const links = RoomLinks.make<typeof joined>();
    links.exit(joined);
    joined.sync.close();
    expect(links.resume(joined.room.id)).toBeUndefined();
  });
});

test("leaving a room takes out only whoever leaves, host or guest, and once is enough", async () => {
  const [host, guest] = [await signedIn("host"), await signedIn("guest")];
  const start = () =>
    run(
      host.client.rooms.create(host.session, {
        title: "Movie Night",
        sourceUri: "server://pms/library/metadata/101",
        users: [guest.session.user.id],
      }),
    );
  const leave = ({ client, session }: typeof host, id: string) =>
    run(client.rooms.leave(session, id));
  const listed = async ({ client, session }: typeof host) =>
    (await run(client.rooms.list(session))).map(({ id, users }) => ({ id, people: users.length }));

  const first = await start();
  await leave(guest, first.id);
  // Plex answers 404 to somebody who has left already.
  await leave(guest, first.id);
  expect(await listed(guest)).toEqual([]);
  expect(await listed(host)).toEqual([{ id: first.id, people: 1 }]);
  await leave(host, first.id);
  expect(await listed(host)).toEqual([]);

  const second = await start();
  await leave(host, second.id);
  expect(await listed(host)).toEqual([]);
  // Plex keeps it for the guest. With nobody to watch with, their list leaves it out.
  expect((await run(guest.client.rooms.get(guest.session, second.id))).users).toHaveLength(1);
  expect(await listed(guest)).toEqual([]);
});

test("a pasted room link opens its room, whichever way it was copied, and nothing else does", () => {
  for (const link of [
    "https://multiplex.gg/room/abc-1",
    " multiplex.gg/room/abc-1 ",
    "https://multiplex.gg/r/abc-1",
    "http://127.0.0.1:5173/room/abc-1",
  ])
    expect(roomOfLink(link)).toBe("abc-1");
  for (const text of ["", "abc-1", "https://multiplex.gg/item/101?server=haus", "Movie night"])
    expect(roomOfLink(text)).toBeUndefined();
});
