import { afterAll, beforeAll, describe, expect, test } from "bun:test";
import { startEmulator } from "@multiplex/emulate";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect, Result } from "effect";
import { Activity, type Play } from "./activity";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { HttpStatusError } from "./errors";
import { Format } from "./format";
import { createWebClient } from "./index";

const play = (id: number, fields: Partial<Play> = {}): Play => ({
  id: String(id),
  title: { ratingKey: "101", type: "movie", name: "First Light" },
  viewer: 1,
  at: 10_000 - id,
  ...fields,
});
const show = { ratingKey: "201", type: "show", name: "Orbital" };
const episode = (id: number, viewer: number) =>
  play(id, { title: { ratingKey: `${id}`, type: "episode", name: "Orbital" }, show, viewer });

describe("what was played most", () => {
  test("films count by themselves and episodes for their show, with whoever watched most first", () => {
    const top = Activity.ranked([
      play(1, { title: { type: "movie", name: "Night Ferry" } }),
      play(2),
      play(3, { viewer: 81 }),
      play(4, { viewer: 81 }),
      // Read twice, as when something is played while the pages come in.
      play(4, { viewer: 81 }),
      episode(5, 82),
      episode(6, 1),
      episode(7, 1),
      play(8, { title: { ratingKey: "403", type: "track", name: "Third Harmonic" } }),
    ]);
    expect(top.movies.map(({ title, plays, by }) => [title.name, plays, by])).toEqual([
      [
        "First Light",
        3,
        [
          { viewer: 81, plays: 2 },
          { viewer: 1, plays: 1 },
        ],
      ],
      ["Night Ferry", 1, [{ viewer: 1, plays: 1 }]],
    ]);
    expect(top.shows).toEqual([
      {
        title: show,
        plays: 3,
        by: [
          { viewer: 1, plays: 2 },
          { viewer: 82, plays: 1 },
        ],
      },
    ]);
  });
});

const pageOf = (...ids: readonly number[]) => ({ plays: ids.map((id) => play(id)), isLast: false });
const ids = ({ plays }: { readonly plays: readonly Play[] }) => plays.map(({ id }) => Number(id));

describe("the latest plays over those that were read before", () => {
  test("new ones come before, and nothing is lost or there twice", () => {
    expect(ids(Activity.joined(pageOf(1, 2, 3), pageOf(3, 4, 5, 6)))).toEqual([1, 2, 3, 4, 5, 6]);
    expect(ids(Activity.joined(pageOf(1, 2, 3), undefined))).toEqual([1, 2, 3]);
  });

  test("one that was deleted is gone, and a hole is not papered over", () => {
    expect(ids(Activity.joined(pageOf(1, 3, 4), pageOf(1, 2, 3, 4, 5)))).toEqual([1, 3, 4, 5]);
    expect(ids(Activity.joined(pageOf(1, 2, 3), pageOf(7, 8)))).toEqual([1, 2, 3]);
  });
});

test("how long ago something was is as rough as it needs to be", () => {
  const now = new Date(2027, 0, 2, 12).getTime();
  const ago = (minutes: number) => Format.ago(now / 1000 - minutes * 60, now);
  expect([0, 5, 59, 60, 1439, 1440, 6 * 1440].map(ago)).toEqual([
    "Just now",
    "5m ago",
    "59m ago",
    "1h ago",
    "23h ago",
    "1d ago",
    "6d ago",
  ]);
  expect(ago(30 * 1440)).toContain("2026");
});

describe("over the wire", () => {
  let emulator: ReturnType<typeof startEmulator>;
  let client: ReturnType<typeof createWebClient>;
  let server: VerifiedServer;
  beforeAll(async () => {
    emulator = startEmulator(0);
    client = createWebClient({
      endpoints: Endpoints.emulator(emulator.url.origin),
      identity: ClientIdentity.make("activity-test"),
    });
    const pin = await Effect.runPromise(client.createPin());
    await fetch(new URL(`/emulate/pins/${pin.id}/approve`, emulator.url), { method: "POST" });
    const token = await Effect.runPromise(
      client.waitForToken(pin.id, { intervalMs: 10, timeoutMs: 2000 }),
    );
    server = await Effect.runPromise(client.discover(fromPartial({ token })));
  });
  afterAll(() => emulator.stop());
  const watching = (viewers: unknown) =>
    fetch(new URL("/emulate/watching", emulator.url), {
      method: "POST",
      body: JSON.stringify(viewers),
    });
  const page = (options: Partial<Parameters<typeof client.activity.history>[1]> = {}) =>
    Effect.runPromise(client.activity.history(server, { start: 0, size: 60, ...options }));

  test("the history comes in pages and narrows by person and library", async () => {
    const first = await page();
    const second = await page({ start: 60 });
    const last = await page({ start: 120 });
    expect([first.isLast, second.isLast, last.isLast]).toEqual([false, false, true]);
    const all = [first, second, last].flatMap(({ plays }) => plays);
    expect(new Set(all.map(({ id }) => id)).size).toBe(all.length);
    // An episode goes by its show, and a deleted title opens nothing.
    expect(all.find(({ show: of }) => of?.ratingKey === "201")?.title).toMatchObject({
      name: "Orbital",
      line: expect.stringMatching(/^S\d · E\d · Orbit \d$/),
    });
    const deleted = all.find(({ title }) => title.name === "Night Ferry");
    expect(deleted?.title).toEqual({ type: "movie", name: "Night Ferry" });

    const theirs = await page({ size: 200, viewer: 81, sectionKey: "2" });
    expect(theirs.plays).toEqual(
      all.filter(({ viewer, title }) => viewer === 81 && title.type === "episode"),
    );
    expect(theirs.plays.length).toBeGreaterThan(0);
  });

  test("the top of a time counts every play in it once", async () => {
    const everything = await page({ size: 500 });
    const since = Date.now() / 1000 - 30 * 86_400;
    const top = await Effect.runPromise(client.activity.top(server, 30));
    expect(top).toEqual(Activity.ranked(everything.plays.filter(({ at }) => at >= since)));
    expect(top.movies.length).toBeGreaterThan(0);
    expect(top.shows.length).toBeGreaterThan(0);
  });

  test("whoever plays is told apart by what the server does for them", async () => {
    expect(await Effect.runPromise(client.activity.playing(server))).toEqual([]);
    await watching([
      { account: 1, ratingKey: "101", offset: 30_000, state: "paused", kbps: 9000 },
      { account: 82, ratingKey: "203", converts: ["video", "audio"], device: "Pixel", kbps: 900 },
    ]);
    const now = await Effect.runPromise(client.activity.playing(server));
    expect(now).toMatchObject([
      {
        title: { ratingKey: "101", name: "First Light" },
        viewer: { id: 1 },
        isPaused: true,
        offset: 30_000,
        duration: 120_000,
        converts: [],
        kbps: 9000,
      },
      {
        title: { name: "Orbital", line: "S1 · E1 · Orbit 1" },
        viewer: { id: 82, name: "Alex" },
        device: ["Pixel", "Plex for Apple TV"],
        isPaused: false,
        converts: ["video", "audio"],
      },
    ]);
  });

  test("everybody with a name is listed, and a refusal is a value", async () => {
    const viewers = await Effect.runPromise(client.activity.viewers(server));
    expect(viewers.map(({ name }) => name)).toEqual([
      "Alex",
      "Jordan",
      "Robin",
      "Sam & Jo",
      "viewer",
    ]);
    const refused = await Effect.runPromise(
      Effect.result(client.activity.playing({ ...server, accessToken: "nobody" })),
    );
    expect(Result.isFailure(refused) && refused.failure instanceof HttpStatusError).toBe(true);
  });
});
