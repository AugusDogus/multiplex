import { expect, test } from "bun:test";
import { GridWindow } from "./gridWindow";

const layout = { columns: 6, rowHeight: 300, gap: 20 };
const total = 2_040;

test("only the rows near the window are drawn, at the top, in the middle and at the end", () => {
  expect(GridWindow.near(-100, 900, total, layout)).toEqual({ from: 0, to: 36 });
  const middle = GridWindow.near(30_000, 900, total, layout);
  expect(middle).toEqual({ from: 97 * 6, to: 106 * 6 });
  expect(GridWindow.near(200_000, 900, total, layout)).toEqual({ from: 339 * 6, to: total });
});

/** How tall the parts are together, with the gaps between them. */
const heightOf = (parts: ReturnType<typeof GridWindow.parts>) =>
  parts.reduce(
    (sum, part) =>
      sum +
      layout.gap +
      (part.kind === "Room"
        ? part.height
        : Math.ceil((part.to - part.from) / 6) * layout.rowHeight - layout.gap),
    -layout.gap,
  );

test("the list is as tall whatever is drawn of it, also with a focused row far away", () => {
  const whole = GridWindow.height(total, layout);
  expect(whole).toBe(340 * 300 - 20);
  for (const above of [0, 1_234, 30_000, 101_000])
    for (const held of [undefined, 0, 700, 2_039])
      for (const count of [total, total - 1]) {
        const near = GridWindow.near(above, 900, count, layout);
        const parts = GridWindow.parts(near, held, count, layout);
        expect(heightOf(parts)).toBe(whole);
      }
});

test("the row that has the focus stays drawn, and only once", () => {
  const near = GridWindow.near(30_000, 900, total, layout);
  const drawn = (held: number) =>
    GridWindow.parts(near, held, total, layout).flatMap((part) =>
      part.kind === "Places" ? [[part.from, part.to]] : [],
    );
  expect(drawn(8)).toEqual([
    [6, 12],
    [near.from, near.to],
  ]);
  expect(drawn(2_030)).toEqual([
    [near.from, near.to],
    [2_028, 2_034],
  ]);
  expect(drawn(600)).toEqual([[near.from, near.to]]);
});

const step = (place: number, key: string) => GridWindow.step(place, key, 6, 20);

test("arrows lead to the next title and to the one below, and stop at the ends", () => {
  expect(step(5, "ArrowRight")).toBe(6);
  expect(step(6, "ArrowLeft")).toBe(5);
  expect(step(2, "ArrowDown")).toBe(8);
  expect(step(2, "ArrowUp")).toBeUndefined();
  // Nothing is straight below 17, but there is another row.
  expect(step(17, "ArrowDown")).toBe(19);
  expect(step(19, "ArrowDown")).toBeUndefined();
  expect(step(19, "ArrowRight")).toBeUndefined();
  expect(step(3, "Enter")).toBeUndefined();
});
