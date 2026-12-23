import { expect, test } from "bun:test";
import { Swipe } from "./playerSurface";

test("down follows the picture, which lies on its side on an upright phone", () => {
  expect(Swipe.down(5, 80, false)).toBe(80);
  expect(Swipe.down(-80, 5, true)).toBe(80);
  expect(Swipe.down(80, 5, true)).toBe(-80);
});

test("a long drag or a quick flick closes the player; a short slow one does not", () => {
  expect(Swipe.closes(170, 900)).toBe(true);
  expect(Swipe.closes(50, 60)).toBe(true);
  expect(Swipe.closes(50, 400)).toBe(false);
  expect(Swipe.closes(20, 10)).toBe(false);
  expect(Swipe.closes(-200, 100)).toBe(false);
});
