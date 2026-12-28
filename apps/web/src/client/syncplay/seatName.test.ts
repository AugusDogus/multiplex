import { expect, test } from "bun:test";
import { SeatName } from "./seatName";

const people = [{ id: 7, title: "Viewer 7" }];
const console = (id: string) =>
  `{"userID":"${id}","deviceIdentifier":"abc","deviceName":"Multiplex"}`;

test("a seat from a Plex app or a console shows its person, not its JSON", () => {
  expect(SeatName.shown(console("7"), people)).toBe("Viewer 7");
  // Joined twice: SyncPlay tells the names apart with underscores.
  expect(SeatName.shown(`${console("7")}__`, people)).toBe("Viewer 7");
  expect(SeatName.shown(console("8"), people)).toBe("Plex user");
  expect(SeatName.shown("{broken", people)).toBe("Plex user");
  expect(SeatName.shown("viewer7", people)).toBe("viewer7");
});

test("a second device's seat is the same person's", () => {
  expect(SeatName.same("alice_", "alice")).toBe(true);
  expect(SeatName.same("alice", "alice__")).toBe(true);
  expect(SeatName.same("alice", "al_ice")).toBe(false);
});
