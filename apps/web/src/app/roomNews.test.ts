import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { Effect } from "effect";
import { Auth } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import { createWebClient } from "../client/index";
import { RoomNews } from "../client/syncplay/roomNews";
import { SeatName } from "../client/syncplay/seatName";
import { NewsLine, roomPerson } from "./RoomNewsLine";

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(effect);

let emulator: ReturnType<typeof startEmulator>;
beforeAll(() => {
  emulator = startEmulator(0);
});
afterAll(async () => {
  await emulator.stop();
});

async function signedIn(name: string) {
  const endpoints = Endpoints.emulator(emulator.url.origin);
  const client = createWebClient({ endpoints, identity: ClientIdentity.make(name) });
  const pin = await run(client.createPin());
  await run(Auth.approveOnEmulator(endpoints, client.ctx.identity, pin.id));
  const token = await run(client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2_000 }));
  return { client, session: await run(client.signIn(token)) };
}

async function until(what: string, done: () => boolean) {
  const deadline = Date.now() + 4_000;
  // oxlint-disable-next-line no-await-in-loop
  while (!done() && Date.now() < deadline) await Bun.sleep(5);
  if (!done()) throw new Error(`never came: ${what}`);
}

/** Two people in a room, and what the first is told about the second. */
async function together() {
  const me = await signedIn("me");
  const anna = await signedIn("anna");
  const room = await run(
    me.client.rooms.create(me.session, {
      title: "Movie Night",
      sourceUri: "server://pms/library/metadata/101",
      users: [anna.session.user.id],
    }),
  );
  const named = (id: number) => (id === me.session.user.id ? "Me" : "Anna");
  const members = room.users.map(({ id }) => ({ id, title: named(id) }));
  const mine = await run(me.client.syncplay(me.session, room));
  const hers = () => run(anna.client.syncplay(anna.session, room));
  const viewer = { isWatching: false, isMoving: false, atMs: 0 };
  const said: string[] = [];
  const hear = RoomNews.listener({
    sync: mine,
    person: (username) => roomPerson(username, members, me.session.user),
    isWatching: () => viewer.isWatching,
    isMoving: () => viewer.isMoving,
    now: () => viewer.atMs,
  });
  mine.subscribe((event) => {
    for (const news of hear(event)) said.push(`${news.who.name} ${NewsLine.words(news)}`);
  });
  return { mine, hers, viewer, said };
}

/** A round trip after which everything sent before has been heard. */
async function settled(from: { mine: Awaited<ReturnType<typeof together>>["mine"] }) {
  let ticks = 0;
  const stop = from.mine.subscribe((event) => {
    if (event.kind === "Playback") ticks += 1;
  });
  await until("two more ticks", () => ticks >= 2);
  stop();
}

describe("news of a room", () => {
  test.concurrent("says who paused, went on and jumped, and nothing about starting, ticks or oneself", async () => {
    const { mine, hers, viewer, said } = await together();
    const anna = await hers();
    await until("Anna's seat", () => mine.seats().size === 2);

    await run(anna.setPaused(false, 0));
    await until("the start", () => !mine.state().paused);
    viewer.isWatching = true;
    await settled({ mine });
    expect(said).toEqual([]);

    await run(anna.setPaused(true, 60_300));
    await until("Anna's pause", () => said.length === 1);
    await run(anna.seek(750_000));
    await until("Anna's jump", () => said.length === 2);
    await run(anna.setPaused(false, 750_000));
    await until("Anna goes on", () => said.length === 3);
    expect(said).toEqual(["Anna paused", "Anna jumped to 12:30", "Anna resumed"]);

    await run(mine.setPaused(true, 760_000));
    await run(mine.seek(10_000));
    await until("my own", () => anna.state().positionMs === 10_000);
    // Hardly a move at all.
    await run(anna.seek(10_400));
    await until("the correction", () => mine.state().positionMs === 10_400);
    await settled({ mine });
    expect(said).toHaveLength(3);
    anna.close();
    mine.close();
  });

  test.concurrent("says who comes to a room that plays and who goes, not who was there or buffers", async () => {
    const { mine, hers, viewer, said } = await together();
    const first = await hers();
    await until("Anna's seat", () => mine.seats().size === 2);
    await run(mine.setPaused(false, 0));
    viewer.isWatching = true;
    viewer.atMs = 60_000;
    await run(first.setReady(true));
    await run(first.setReady(false));
    await run(first.setReady(true));
    await settled({ mine });
    expect(said).toEqual([]);

    first.close();
    await until("Anna goes", () => said.length === 1);
    const again = await hers();
    await until("Anna's seat again", () => mine.seats().size === 2);
    // Her player still loads.
    expect(said).toEqual(["Anna left"]);
    await run(again.setReady(true));
    await until("Anna comes back", () => said.length === 2);
    expect(said).toEqual(["Anna left", "Anna joined"]);

    // A second device is the same Anna.
    const phone = await hers();
    await run(phone.setReady(true));
    await until("the third seat", () => mine.seats().size === 3);
    phone.close();
    await until("it goes", () => mine.seats().size === 2);
    expect(said).toHaveLength(2);
    again.close();
    mine.close();
  });

  test.concurrent("takes where a room is after a lost connection for nobody's doing", async () => {
    const { mine, hers, viewer, said } = await together();
    const anna = await hers();
    await run(mine.setPaused(false, 0));
    viewer.isWatching = true;
    await settled({ mine });
    mine.close();
    await run(anna.setPaused(true, 900_000));
    await until("Anna's pause", () => anna.state().authority.kind === "Confirmed");
    await run(mine.reconnect());
    await until("the room", () => mine.state().positionMs === 900_000);
    await settled({ mine });
    expect(said).toEqual([]);
    anna.close();
    mine.close();
  });
});

describe("news while a room goes on to the next episode", () => {
  test.concurrent("who stays behind is not told that the others leave, but still of a pause", async () => {
    const { mine, hers, viewer, said } = await together();
    const anna = await hers();
    await until("Anna's seat", () => mine.seats().size === 2);
    await run(anna.setReady(true));
    await run(anna.setPaused(false, 0));
    viewer.isWatching = true;
    viewer.isMoving = true;
    await settled({ mine });
    await run(anna.setPaused(true, 118_000));
    await until("Anna's pause", () => said.length === 1);
    anna.close();
    await until("Anna goes", () => mine.seats().size === 1);
    expect(said).toEqual(["Anna paused"]);
    mine.close();
  });

  test.concurrent("who comes along late is no news, nor is the start", async () => {
    const { mine, hers, viewer, said } = await together();
    viewer.isWatching = true;
    viewer.isMoving = true;
    viewer.atMs = 9_000;
    const anna = await hers();
    await until("Anna's seat", () => mine.seats().size === 2);
    await run(anna.setPaused(false, 0));
    await until("the start", () => !mine.state().paused);
    viewer.isMoving = false;
    viewer.atMs = 20_000;
    // Her player gets there after everybody else's.
    await run(anna.setReady(true));
    await settled({ mine });
    expect(said).toEqual([]);
    // From here on it is as in any room.
    anna.close();
    await until("Anna goes", () => said.length === 1);
    expect(said).toEqual(["Anna left"]);
    mine.close();
  });
});

const seat = (id: number, device: string) => SeatName.of(id, ClientIdentity.make(device));

describe("whom a seat belongs to", () => {
  const me = { id: 1, username: "viewer1" };
  const members = [
    { id: 1, title: "Me" },
    { id: 36, title: "Viewer 36" },
  ];
  test("is the name the room lists, for every kind of seat name and every device", () => {
    for (const name of [seat(36, "a"), `${seat(36, "b")}_`, "viewer36", "viewer36_"])
      expect(roomPerson(name, members, me)).toEqual({ key: "36", name: "Viewer 36", you: false });
    for (const name of [seat(1, "a"), `${seat(1, "b")}__`, "viewer1_"])
      expect(roomPerson(name, members, me).you).toBe(true);
  });

  test("never shows the JSON of somebody unknown", () => {
    for (const name of [seat(99, "a"), '{"broken"', null])
      expect(roomPerson(name, members, me)).toMatchObject({ name: "Someone", you: false });
    expect(roomPerson("cleo_", members, me).name).toBe("cleo");
  });
});

test("one line shows at a time, and who comes lets a pause be read first", () => {
  const who = { key: "36", name: "Anna", you: false };
  const paused: RoomNews = { kind: "Paused", who };
  const jumped: RoomNews = { kind: "Jumped", who, toMs: 3_725_000 };
  const came: RoomNews = { kind: "Joined", who };
  const left: RoomNews = { kind: "Left", who };
  const line = [came, paused, left, came].reduce(NewsLine.add, NewsLine.empty);
  expect(line).toEqual({ shown: paused, waiting: came });
  expect(NewsLine.add(line, jumped)).toEqual({ shown: jumped, waiting: came });
  expect(NewsLine.next(line)).toEqual({ shown: came, waiting: undefined });
  expect(NewsLine.words(jumped)).toBe("jumped to 1:02:05");
});
