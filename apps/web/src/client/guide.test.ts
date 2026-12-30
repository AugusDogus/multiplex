import { expect, test } from "bun:test";
import { Effect } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { Guide } from "./guide";
import type { Channel } from "./library";

const hour = 3_600_000;
const start = Date.UTC(2026, 0, 1, 20, 0);
const window = Guide.window(start + 17 * 60_000);

test("the guide opens on the half hour under way and spans four hours", () => {
  expect(window).toEqual({ startMs: start, endMs: start + 4 * hour });
  expect(Guide.slots(window)).toEqual([0, 1, 2, 3].map((n) => start + n * hour));
});

const at = (from: number, to: number) =>
  Guide.place(window, { beginsAtMs: start + from * hour, endsAtMs: start + to * hour });

test("programs are clipped to the window, and ones outside it are dropped", () => {
  expect(at(-1, 1)).toEqual({ start: 0, width: 0.25 });
  expect(at(3, 9)).toEqual({ start: 0.75, width: 0.25 });
  expect(at(-2, 0)).toBeUndefined();
  expect(at(4, 5)).toBeUndefined();
});

const channel = (title: string, extra: Partial<Channel> = {}): Channel => ({
  id: title,
  title,
  epgIdentifier: "tv.plex.providers.epg.xmltv:73",
  ...extra,
});

/** Loads the guide of `channels` from a server that answers with `reply`. */
async function load(channels: readonly Channel[], reply: (url: URL) => Response) {
  const requests: URL[] = [];
  const pms = Bun.serve({
    port: 0,
    fetch: (request) => {
      const url = new URL(request.url);
      requests.push(url);
      return reply(url);
    },
  });
  const { origin } = pms.url;
  const server = {
    name: "Local",
    machineIdentifier: "local",
    uri: origin,
    accessToken: "token",
    local: true,
    relay: false,
  };
  const ctx = { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("guide") };
  const guides = await Effect.runPromise(Guide.load(ctx, server, channels, window));
  await pms.stop(true);
  return { guides, requests };
}
const listings = (...Metadata: readonly unknown[]) =>
  Response.json({ MediaContainer: { Metadata } });
const airs = (channelIdentifier: string, from: number, to: number) => ({
  channelIdentifier,
  beginsAt: start / 1000 + from * 60,
  endsAt: start / 1000 + to * 60,
});

test("one question by time covers every channel; a broken guide hides no other", async () => {
  const other = "tv.plex.providers.epg.cloud:9";
  const { guides, requests } = await load(
    [
      channel("One", { gridKey: "one" }),
      channel("Two", { gridKey: "two", vcn: "2" }),
      channel("Three", { epgIdentifier: other }),
      { id: "Four", title: "Four" },
    ],
    (url) =>
      url.pathname.includes(other)
        ? new Response("no", { status: 500 })
        : listings(
            {
              title: "Pilot",
              grandparentTitle: "The Show",
              parentIndex: 1,
              index: 2,
              Media: [airs("one", 0, 60), airs("one", 0, 60)],
            },
            { title: "Late", Media: [{ ...airs("0071", 30, 90), channelVcn: "2" }] },
            { title: "Nowhere", Media: [airs("nine", 0, 60)] },
          ),
  );
  // The guides are asked at once, so either may arrive first.
  expect(requests.map((url) => url.pathname).toSorted()).toEqual([
    `/${other}/grid`,
    "/tv.plex.providers.epg.xmltv:73/grid",
  ]);
  // A `date` is a day in UTC, so an evening in America would ask for a day already over.
  expect(Object.fromEntries(requests[0]?.searchParams ?? [])).toEqual({
    type: "1,4",
    "beginsAt<": String(window.endMs / 1000),
    "endsAt>": String(window.startMs / 1000),
  });
  expect(guides.map((g) => [g.channel.title, g.programs.map((p) => p.title)])).toEqual([
    ["One", ["The Show"]],
    ["Two", ["Late"]],
    ["Three", []],
    ["Four", []],
  ]);
  expect(guides[0]?.programs[0]).toMatchObject({ episode: "Pilot", code: "S1 · E2" });
});

const program = (title: string, from: number, to: number) => ({
  title,
  episode: undefined,
  code: undefined,
  summary: undefined,
  beginsAtMs: start + from * 60_000,
  endsAtMs: start + to * 60_000,
});

test("what is on ends on the dot, and a filler listing claims no time left", () => {
  const programs = [program("A", 0, 20), program("B", 20, 45)];
  expect(Guide.airing(programs, start + 20 * 60_000 - 1)?.title).toBe("A");
  expect(Guide.airing(programs, start + 20 * 60_000)?.title).toBe("B");
  expect(Guide.airing(programs, start + 45 * 60_000)).toBeUndefined();
  expect(Guide.progress(program("A", 0, 20), start + 5 * 60_000)).toEqual({
    fraction: 0.25,
    leftMs: 15 * 60_000,
  });
  // A channel without a guide can be one listing that lasts two years.
  expect(Guide.progress(program("Channel", 0, 1_000_000), start)).toBeUndefined();
});

test("a refresh keeps programs that just ended, and takes corrections", () => {
  const one = channel("One");
  const known = [
    {
      channel: one,
      programs: [program("Old", -60, 0), program("A", -5, 12), program("B", 12, 40)],
    },
  ];
  const fresh = [{ channel: one, programs: [program("B2", 12, 41)] }];
  const titles = (now: number, next: typeof fresh) =>
    Guide.refreshed(known, next, window, start + now * 60_000)[0]?.programs.map((p) => p.title);
  expect(titles(15, fresh)).toEqual(["A", "B2"]);
  expect(titles(15, [{ channel: one, programs: [program("A2", -5, 12)] }])).toEqual(["A2"]);
});

const on = (dvrKey: string) => ({ tuning: { dvrKey, channelIdentifier: "1" } });

test("an empty guide is refreshed on every recorder it comes from, once each", async () => {
  const asked: string[] = [];
  const pms = Bun.serve({
    port: 0,
    fetch: (request) => {
      asked.push(`${request.method} ${new URL(request.url).pathname}`);
      return new Response(null);
    },
  });
  const { origin } = pms.url;
  const server = {
    name: "Local",
    machineIdentifier: "local",
    uri: origin,
    accessToken: "token",
    local: true,
    relay: false,
  };
  const channels = [channel("One", on("71")), channel("Two", on("71")), channel("Three", on("9"))];
  const ctx = { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("guide") };
  await Effect.runPromise(Guide.reload(ctx, server, [...channels, channel("Four")]));
  await pms.stop(true);
  expect(asked).toEqual(["POST /livetv/dvrs/71/reloadGuide", "POST /livetv/dvrs/9/reloadGuide"]);
});

test("a guide is empty only when no channel has a program", () => {
  const none = { channel: channel("One"), programs: [] };
  const news = {
    title: "News",
    episode: undefined,
    code: undefined,
    summary: undefined,
    beginsAtMs: start,
    endsAtMs: start + hour,
  };
  expect(Guide.isEmpty([none, none])).toBe(true);
  expect(Guide.isEmpty([none, { ...none, programs: [news] }])).toBe(false);
  expect(Guide.isEmpty([])).toBe(false);
});
