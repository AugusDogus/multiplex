import { expect, test } from "bun:test";
import { tracksLine } from "./MediaInfoDialog";

const track = (id: number, language?: string) => ({
  id,
  streamType: 3,
  ...(language === undefined ? {} : { language }),
});

test("dozens of tracks are one line that says how many languages there are", () => {
  expect(tracksLine([track(1, "English"), track(2, "English"), track(3, "French")])).toBe(
    "2 languages",
  );
  expect(tracksLine([track(1, "English"), track(2, "English")])).toBe("2 tracks");
  expect(tracksLine([track(1), track(2), track(3)])).toBe("3 tracks");
});
