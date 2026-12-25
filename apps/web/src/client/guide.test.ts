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

test("a channel's listings come from its own grid; one broken lineup hides no other", async () => {
  const requests: string[] = [];
  const pms = Bun.serve({
    port: 0,
    fetch: (request) => {
      const url = new URL(request.url);
      requests.push(`${url.pathname}?${url.searchParams}`);
      const key = url.searchParams.get("channelGridKey");
      if (key === "broken") return new Response("no", { status: 500 });
      const beginsAt = start / 1000;
      return Response.json({
        MediaContainer: {
          Metadata: [
            {
              title: "Pilot",
              grandparentTitle: "The Show",
              parentIndex: 1,
              index: 2,
              // Real servers name the channel differently here than in the lineup.
              Media: [{ beginsAt, endsAt: beginsAt + 3600, channelIdentifier: "0071" }],
            },
          ],
        },
      });
    },
  });
  const origin = pms.url.origin;
  const guides = await Effect.runPromise(
    Guide.load(
      { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("guide") },
      {
        name: "Local",
        machineIdentifier: "local",
        uri: origin,
        accessToken: "token",
        local: true,
        relay: false,
      },
      [channel("One", { gridKey: "one" }), channel("Two", { gridKey: "broken" })],
      window,
    ),
  );
  await pms.stop(true);
  expect(requests[0]).toStartWith("/tv.plex.providers.epg.xmltv:73/grid?");
  expect(guides.map((g) => [g.channel.title, g.programs.length])).toEqual([
    ["One", 1],
    ["Two", 0],
  ]);
  expect(guides[0]?.programs[0]).toMatchObject({
    title: "The Show",
    episode: "Pilot",
    code: "S1 · E2",
  });
});

test("a channel the lineup gives no key or number lists only its own programs", async () => {
  const beginsAt = start / 1000;
  const half = 1800;
  const mine = { beginsAt, endsAt: beginsAt + half, channelIdentifier: "One" };
  const theirs = { beginsAt: mine.endsAt, endsAt: mine.endsAt + half, channelIdentifier: "Two" };
  const pms = Bun.serve({
    port: 0,
    fetch: () =>
      Response.json({
        MediaContainer: {
          Metadata: [
            { title: "Mine", Media: [mine] },
            { title: "Theirs", Media: [theirs] },
          ],
        },
      }),
  });
  const { origin } = pms.url;
  const guides = await Effect.runPromise(
    Guide.load(
      { endpoints: Endpoints.emulator(origin), identity: ClientIdentity.make("guide") },
      {
        name: "Local",
        machineIdentifier: "local",
        uri: origin,
        accessToken: "token",
        local: true,
        relay: false,
      },
      [channel("One")],
      window,
    ),
  );
  await pms.stop(true);
  expect(guides[0]?.programs.map((program) => program.title)).toEqual(["Mine"]);
});
