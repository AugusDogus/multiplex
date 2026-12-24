import { expect, test } from "bun:test";
import { StreamRecovery } from "./streamRecovery";

test("a dropped stream reopens after every long pause, but not when it drops again at once", () => {
  let now = 0;
  const recovery = StreamRecovery.make(() => now);
  expect(recovery.reopens()).toBe(true);
  now = 5_000;
  expect(recovery.reopens()).toBe(false);
  now = 300_000;
  expect(recovery.reopens()).toBe(true);
});
