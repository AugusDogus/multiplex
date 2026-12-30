import { describe, expect, test } from "bun:test";
import type { Room } from "../together";
import { SeatName } from "./seatName";
import { Succession } from "./succession";

const seat = (userID: number, device: string, deviceName = "Multiplex Web") =>
  JSON.stringify({ userID: String(userID), deviceIdentifier: device, deviceName });
const ann = seat(5, "a");
const bob = seat(2, "b");
const cat = seat(9, "c");
const plex = seat(3, "p", "Pixel 9");

const uri = (key: string) => `server://pms/com.plexapp.plugins.library/library/metadata/${key}`;
const at = (username: string, isReady: boolean | null) => ({ username, isReady });

describe("whose turn it is", () => {
  const seats = [cat, plex, ann, bob];

  test("every seat finds the same order, with the room's host first", () => {
    const order = [ann, bob, cat].map((own) => Succession.turn(seats, own, 9));
    expect(order).toEqual([2, 1, 0]);
    expect(Succession.turn(seats.toReversed(), ann, 9)).toBe(2);
  });

  test("without the host somebody else is first, and only one", () => {
    const order = [ann, bob].map((own) => Succession.turn([ann, bob, plex], own, 9));
    expect(order.toSorted()).toEqual([0, 1]);
  });

  test("two windows of one browser do not share a turn", () => {
    const again = `${ann}_`;
    const order = [ann, again].map((own) => Succession.turn([ann, again], own, 5));
    expect(order.toSorted()).toEqual([0, 1]);
  });

  test("a seat of another app, or of an older one with a plain name, has none", () => {
    expect(Succession.others([ann, bob, plex, "viewer36"], ann)).toEqual([bob]);
    expect(SeatName.goesOn("viewer36")).toBe(false);
  });

  test("every app of ours has one, whichever it is", () => {
    const [desktop, console] = [seat(2, "b", "Multiplex Desktop"), seat(9, "c", "Multiplex")];
    const order = [ann, desktop, console].map((own) =>
      Succession.turn([ann, desktop, console], own, 5),
    );
    expect(order).toEqual([0, 1, 2]);
  });
});

describe("which room the others go on in", () => {
  const room = (id: string, over: Partial<Room> = {}): Room => ({
    id,
    title: "S1 E2",
    sourceUri: uri("204"),
    createdBy: 5,
    startsAt: 1_000,
    users: [{ id: 5, title: "Ann" }],
    ...over,
  });
  const current = room("now", {
    sourceUri: uri("203"),
    startsAt: 900,
    users: [
      { id: 5, title: "Ann" },
      { id: 2, title: "Bob" },
    ],
  });
  const find = (...rooms: Room[]) => {
    const { first, twins } = Succession.find(rooms, current, uri("204"), 2);
    return [first, ...twins].flatMap((found) => found?.id ?? []);
  };

  test("it plays the next episode", () => {
    expect(find(room("next"), current)).toEqual(["next"]);
    expect(find(room("other", { sourceUri: uri("205") }))).toEqual([]);
    expect(find(room("other", { sourceUri: "server://attic/library/metadata/204" }))).toEqual([]);
  });

  test("somebody this seat has not met may have made it, but those it knows come first", () => {
    const late = room("a", { createdBy: 77 });
    expect(find(late)).toEqual(["a"]);
    // The room of another party is not this one's to leave.
    expect(find(late, room("b"))).toEqual(["b"]);
  });

  test("one left over from another evening does not count", () => {
    expect(find(room("old", { startsAt: 899 }))).toEqual([]);
    expect(find(room("same second", { startsAt: 900 }))).toEqual(["same second"]);
  });

  test("of two, all take the older, or the first by name within one second", () => {
    expect(find(room("b"), room("a", { startsAt: 1_001 }))).toEqual(["b", "a"]);
    expect(find(room("b"), room("a"))).toEqual(["a", "b"]);
    expect(find(room("a"), room("b"))).toEqual(["a", "b"]);
  });
});

test("the room is complete once all who come by themselves are here and can play", () => {
  const complete = (seats: ReturnType<typeof at>[], awaited = [bob]) =>
    Succession.isComplete([at(ann, true), ...seats], ann, awaited);
  expect(complete([])).toBe(false);
  expect(complete([at(bob, null)])).toBe(false);
  expect(complete([at(`${bob}_`, true)])).toBe(true);
  // Somebody in Plex's lobby is never ready before the room plays.
  expect(complete([at(bob, true), at(plex, false)])).toBe(true);
  expect(complete([at(bob, true), at(cat, false)])).toBe(false);
  expect(complete([], [])).toBe(true);
});
