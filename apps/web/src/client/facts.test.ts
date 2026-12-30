import { expect, test } from "bun:test";
import { Facts } from "./facts";
import type { MediaItem } from "./library";

type File = NonNullable<MediaItem["Media"]>[number];
const film = (file: Omit<File, "Part">): MediaItem => ({
  ratingKey: "1",
  key: "/library/metadata/1",
  type: "movie",
  title: "Sintel",
  Media: [{ ...file, Part: [] }],
});

test("the original quality says what the file is, as far as the server knows", () => {
  const wide = { bitrate: 10_231, height: 800, videoResolution: "1080" };
  expect(Facts.originalQuality(film(wide))).toBe("Original (10.2 Mbps, 1080p HD)");
  expect(Facts.originalQuality(film({ bitrate: 800, height: 480 }))).toBe(
    "Original (800 kbps, 480p)",
  );
  expect(Facts.originalQuality(film({ videoResolution: "4k" }))).toBe("Original (4K)");
  expect(Facts.originalQuality(film({}))).toBe("Original");
});
