import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { testPage } from "./testPage";
import { prepare } from "./Watch";

testPage();

/** Where the server is asked to begin the stream of a title that Plex says was left at 10 minutes. */
async function begins(options?: Parameters<typeof prepare>[3], full: Partial<MediaItem> = {}) {
  const item: MediaItem = fromPartial({
    ratingKey: "1",
    key: "/library/metadata/1",
    type: "movie",
    title: "Afterglow",
    duration: 5_400_000,
  });
  const asked: number[] = [];
  const client: WebClient = fromPartial({
    details: () => Effect.succeed({ ...item, viewOffset: 600_000, ...full }),
    plan: (...[, , , { offsetSeconds }]: Parameters<WebClient["plan"]>) => {
      asked.push(offsetSeconds);
      return Effect.succeed({ kind: "Direct", media: "video", url: "", mimeType: "video/mp4" });
    },
  });
  await Effect.runPromise(
    prepare(client, fromPartial({ machineIdentifier: "haus" }), item, options),
  );
  return asked;
}

test("a title left halfway is prepared from there, not from the start", async () => {
  expect(await begins()).toEqual([600]);
  expect(await begins({}, { viewOffset: 0 })).toEqual([0]);
});

test("in a room it is prepared from where the room is, not from the viewer's own place", async () => {
  expect(await begins({ atSeconds: () => 42.5 })).toEqual([42.5]);
  expect(await begins({ atSeconds: () => 0 })).toEqual([0]);
});
