import { afterEach, beforeEach, expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import type { VerifiedServer } from "../client/discovery";
import { ItemNotFound, NetworkError } from "../client/errors";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { testPage } from "./testPage";
import { type UnsentPlace, UnsentPlaces } from "./unsentPlaces";

const browser = testPage();
beforeEach(() => {
  Object.defineProperty(globalThis, "localStorage", {
    value: browser.localStorage,
    configurable: true,
  });
  browser.localStorage.clear();
  UnsentPlaces.of("anna");
});
afterEach(() => Reflect.deleteProperty(globalThis, "localStorage"));

const haus = fromPartial<VerifiedServer>({ machineIdentifier: "haus" });
const film = (progress: Partial<MediaItem> = {}): MediaItem => ({
  ratingKey: "101",
  key: "/library/metadata/101",
  type: "movie",
  title: "Afterglow",
  duration: 100_000,
  ...progress,
});
const watchedAt = 1_800_000_000_000;
const at = (timeMs: number, reported?: number) =>
  UnsentPlaces.keep(haus, film({ viewOffset: 30_000, lastViewedAt: 1_700_000_000 }), {
    timeMs,
    durationMs: 100_000,
    watchedAtMs: watchedAt,
    reportedMs: reported,
  });
const kept = () => UnsentPlaces.onto(haus, film()).viewOffset;

/** A server that has `progress` of the film, and what it is told. */
function answering(progress: Partial<MediaItem>, takes = true) {
  const told: string[] = [];
  const tell = (what: string) =>
    Effect.sync(() => void told.push(what)).pipe(
      Effect.andThen(
        takes
          ? Effect.void
          : Effect.fail(new NetworkError({ operation: "", url: "", message: "", detail: "" })),
      ),
    );
  const client = fromPartial<WebClient>({
    details: () => Effect.succeed(film(progress)),
    timeline: (_: unknown, { state, timeMs }: { state: string; timeMs: number }) =>
      tell(`${state} ${timeMs}`),
    scrobble: () => tell("watched"),
  });
  return { client, told };
}
const before = { viewOffset: 30_000, lastViewedAt: 1_700_000_000 };

test("a place that could not be sent is sent when the server has nothing newer, and then forgotten", async () => {
  at(60_000);
  expect(kept()).toBe(60_000);
  const { client, told } = answering(before);
  expect(await UnsentPlaces.settle(client, haus)).toBe(true);
  expect(told).toEqual(["stopped 60000"]);
  expect(UnsentPlaces.has(haus)).toBe(false);
});

test("one that has arrived after all is not sent again", async () => {
  at(60_000);
  const { client, told } = answering({ viewOffset: 60_000, lastViewedAt: 1_800_000_001 });
  expect(await UnsentPlaces.settle(client, haus)).toBe(false);
  expect(told).toEqual([]);
  expect(UnsentPlaces.has(haus)).toBe(false);
});

test("a later view on another device wins, whether it went further or not", async () => {
  for (const progress of [
    { viewOffset: 80_000, lastViewedAt: 1_800_000_600 },
    { viewOffset: 40_000, lastViewedAt: 1_800_000_600 },
    // Watched to the end there.
    { viewCount: 1, lastViewedAt: 1_800_000_600 },
    // The two clocks are not the same to the second.
    { viewOffset: 80_000, lastViewedAt: 1_799_999_980 },
    // Marked as unwatched, which leaves no time.
    {},
  ]) {
    at(60_000);
    const { client, told } = answering(progress);
    // oxlint-disable-next-line no-await-in-loop
    await UnsentPlaces.settle(client, haus);
    expect(told).toEqual([]);
    expect(UnsentPlaces.has(haus)).toBe(false);
  }
});

test("an earlier view on another device does not", async () => {
  at(60_000);
  const { client, told } = answering({ viewOffset: 45_000, lastViewedAt: 1_799_999_000 });
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual(["stopped 60000"]);
});

test("the last report that the server took is this viewer's own, however its clock runs", async () => {
  at(60_000, 50_000);
  const { client, told } = answering({ viewOffset: 50_000, lastViewedAt: 1_800_000_600 });
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual(["stopped 60000"]);
});

test("a film that was watched to its end counts as one view", async () => {
  at(99_000);
  expect(UnsentPlaces.onto(haus, film(before))).toMatchObject({ viewCount: 1 });
  expect(kept()).toBeUndefined();
  const { client, told } = answering(before);
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual(["watched"]);
  at(99_000);
  const counted = answering({ viewCount: 1, lastViewedAt: 1_700_000_001 });
  await UnsentPlaces.settle(counted.client, haus);
  expect(counted.told).toEqual([]);
});

test("it stays until the server has it, and goes with the film", async () => {
  at(60_000);
  const { client } = answering(before, false);
  expect(await UnsentPlaces.settle(client, haus)).toBe(false);
  expect(kept()).toBe(60_000);
  const gone = fromPartial<WebClient>({
    details: () => Effect.fail(new ItemNotFound({ key: "", message: "" })),
  });
  await UnsentPlaces.settle(gone, haus);
  expect(UnsentPlaces.has(haus)).toBe(false);
});

test("a second place of the same film replaces the first, and what the server had is remembered", async () => {
  at(60_000);
  // The film goes on from the place that was kept, which the server does not have.
  UnsentPlaces.keep(haus, UnsentPlaces.onto(haus, film(before)), {
    timeMs: 70_000,
    durationMs: 100_000,
    watchedAtMs: watchedAt + 60_000,
    reportedMs: undefined,
  });
  const { client, told } = answering(before);
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual(["stopped 70000"]);
});

test("a report from earlier that fails or arrives late changes nothing", () => {
  at(60_000);
  const earlier = { durationMs: 100_000, watchedAtMs: watchedAt - 1, reportedMs: undefined };
  UnsentPlaces.keep(haus, film(before), { ...earlier, timeMs: 50_000 });
  UnsentPlaces.arrived(haus, "101", watchedAt - 1);
  expect(kept()).toBe(60_000);
  UnsentPlaces.arrived(haus, "101", watchedAt);
  expect(kept()).toBeUndefined();
});

test("nobody else gets it, and another server's film with the same number neither", () => {
  at(60_000);
  const cabin = fromPartial<VerifiedServer>({ machineIdentifier: "cabin" });
  expect(UnsentPlaces.onto(cabin, film()).viewOffset).toBeUndefined();
  UnsentPlaces.of("ben");
  expect(kept()).toBeUndefined();
  expect(UnsentPlaces.has(haus)).toBe(false);
  UnsentPlaces.of("anna");
  expect(kept()).toBe(60_000);
});

test("nothing is said to have stopped while something plays: the server would end that too", async () => {
  at(60_000);
  const { client, told } = answering(before);
  const ended = UnsentPlaces.playing();
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual([]);
  ended();
  await UnsentPlaces.settle(client, haus);
  expect(told).toEqual(["stopped 60000"]);
});

test("what is saved in another form is as good as nothing", () => {
  browser.localStorage.setItem("mpx.unsentPlaces", '[{"viewer":"anna"}]');
  expect(UnsentPlaces.has(haus)).toBe(false);
  at(60_000);
  expect(kept()).toBe(60_000);
  const saved: readonly UnsentPlace[] = JSON.parse(
    browser.localStorage.getItem("mpx.unsentPlaces") ?? "[]",
  );
  expect(saved).toHaveLength(1);
  expect(Result.succeed(saved[0]?.ratingKey)).toEqual(Result.succeed("101"));
});
