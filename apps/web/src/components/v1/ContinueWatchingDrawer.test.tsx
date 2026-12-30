import { expect, test } from "bun:test";
import { lastWatched } from "./ContinueWatchingDrawer";

const now = new Date(2026, 11, 29, 9, 0).getTime();
const watched = (...at: readonly [number, number, number, number]) =>
  lastWatched(
    {
      ratingKey: "1",
      key: "/library/metadata/1",
      type: "movie",
      title: "First Light",
      lastViewedAt: new Date(...at).getTime() / 1000,
    },
    now,
  );

test("the day a title was last watched goes by the calendar, not by hours", () => {
  expect(watched(2026, 11, 29, 1)).toBe("Watched today");
  // Ten hours ago, but the evening before.
  expect(watched(2026, 11, 28, 23)).toBe("Watched yesterday");
  expect(watched(2026, 11, 23, 9)).toBe("Watched 6 days ago");
  expect(watched(2026, 9, 5, 9)).toMatch(/^Watched .*5/);
  expect(watched(2026, 9, 5, 9)).not.toContain("2026");
  expect(watched(2025, 9, 5, 9)).toContain("2025");
});
