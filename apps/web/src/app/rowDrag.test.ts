import { expect, test } from "bun:test";
import { rowPlace } from "./rowDrag";

test("a dragged row takes the place of the one that it covers by half", () => {
  // Four rows of ten pixels.
  const rows = [0, 10, 20, 30].map((top) => ({ top, height: 10 }));
  const places = (from: number, ...moved: readonly number[]) =>
    moved.map((by) => rowPlace(rows, from, by));
  expect(places(0, 0, 4, 6, 14, 16, 30)).toEqual([0, 0, 1, 1, 2, 3]);
  expect(places(3, 0, -4, -6, -14, -16, -30)).toEqual([3, 3, 2, 2, 1, 0]);
  expect(places(1, -6, 6, 20)).toEqual([0, 2, 3]);
});

test("a list of rows of different heights goes by the middle of each", () => {
  const rows = [
    { top: 0, height: 10 },
    { top: 10, height: 40 },
    { top: 50, height: 10 },
  ];
  expect([19, 21, 41, 46].map((by) => rowPlace(rows, 0, by))).toEqual([0, 1, 1, 2]);
});
