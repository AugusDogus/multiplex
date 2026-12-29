import { expect, test } from "bun:test";
import { Farewells } from "./farewells";

test("a file waits for the server to hear that the last title stopped, and only then", async () => {
  expect(Farewells.settled()).toBeUndefined();
  const { promise, resolve } = Promise.withResolvers<void>();
  Farewells.add(promise);
  Farewells.add(Promise.reject(new Error("the server is gone")));
  let isOpen = false;
  const opened = Farewells.settled()?.then(() => {
    isOpen = true;
  });
  await Bun.sleep(5);
  expect(isOpen).toBe(false);
  resolve();
  await opened;
  expect(isOpen).toBe(true);
  expect(Farewells.settled()).toBeUndefined();
});

test("a server that never answers holds nothing up for long", async () => {
  const { promise, resolve } = Promise.withResolvers<void>();
  Farewells.add(promise);
  const from = performance.now();
  await Farewells.settled();
  expect(performance.now() - from).toBeLessThan(2_000);
  resolve();
});
