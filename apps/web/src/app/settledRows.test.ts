import { expect, test } from "bun:test";
import { settled } from "./settledRows";

const rows = (...ids: readonly string[]) => ids.map((id) => ({ id, of: "last time" }));
const fresh = (...ids: readonly string[]) => ids.map((id) => ({ id, of: "now" }));
const ids = (list: readonly { readonly id: string }[]) => list.map(({ id }) => id);

test("a row that comes late goes under what the viewer sees, not above it", () => {
  const shown = rows("begun", "movies", "shows", "more");
  const now = fresh("rooms", "begun", "movies", "shows", "more");
  expect(ids(settled(shown, now, 2, false))).toEqual(["begun", "movies", "rooms", "shows", "more"]);
  // What was there already has the news in it.
  expect(settled(shown, now, 2, false).every(({ of }) => of === "now")).toBe(true);
});

test("rows that the server orders anew change places only below the window", () => {
  const shown = rows("a", "b", "c", "d");
  expect(ids(settled(shown, fresh("d", "c", "b", "a"), 2, false))).toEqual(["a", "b", "d", "c"]);
  expect(ids(settled(shown, fresh("d", "c", "b", "a"), 0, false))).toEqual(["d", "c", "b", "a"]);
});

test("a row that is gone stays while it is seen, unless the viewer has taken it out", () => {
  const shown = rows("rooms", "begun", "movies");
  const now = fresh("begun", "movies");
  expect(ids(settled(shown, now, 3, false))).toEqual(["rooms", "begun", "movies"]);
  expect(ids(settled(shown, now, 3, true))).toEqual(["begun", "movies"]);
});
