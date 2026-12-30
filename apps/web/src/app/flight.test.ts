import { expect, test } from "bun:test";
import { makeFlight } from "./flight";

const pause = (ms: number) => new Promise((done) => setTimeout(done, ms));

test("a list that is flung flies, and what waits for it to land never runs once it is gone", async () => {
  const clock = { ms: 0 };
  const flight = makeFlight(() => clock.ms);
  const move = (top: number) => {
    clock.ms += 16;
    flight.moved(top, 900);
  };
  const ran: string[] = [];
  // Where a page opens is no movement, however far down that is.
  move(60_000);
  expect(flight.isFlying()).toBe(false);
  // About as fast as a wheel is turned to read along.
  move(60_030);
  flight.onceLanded(() => ran.push("read"));
  expect(ran).toEqual(["read"]);

  move(61_000);
  expect(flight.isFlying()).toBe(true);
  const gone = flight.onceLanded(() => ran.push("flew by"));
  flight.onceLanded(() => ran.push("still there"));
  gone?.();
  expect(ran).toEqual(["read"]);
  await pause(200);
  expect(flight.isFlying()).toBe(false);
  expect(ran).toEqual(["read", "still there"]);
});
