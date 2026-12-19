import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { HttpStatusError, LiveTvUnavailable } from "./errors";
import { type Channel, Library, type MediaItem } from "./library";
import { Markers, nextEpisode, Streams } from "./streams";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("library-test") };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };

/** Answer each request from `respond` and record what was asked. */
function stubFetch(respond: (url: URL) => Response) {
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push({ url, init });
    return Promise.resolve(respond(url));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  return { calls, spy };
}

let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});

function stub(respond: (url: URL) => Response) {
  const stubbed = stubFetch(respond);
  restore = () => stubbed.spy.mockRestore();
  return stubbed.calls;
}

const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));
const headers = (call: Call | undefined) => new Headers(call?.init?.headers);

describe("watch progress", () => {
  test("timeline reports state, position and duration with token and client id, same origin", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    const result = await run(
      Library.timeline(ctx, server, {
        ratingKey: "9",
        key: "/library/metadata/9",
        state: "playing",
        timeMs: 12_345.6,
        durationMs: 6_000_000,
      }),
    );
    expect(Result.isSuccess(result)).toBe(true);
    const [call] = calls;
    expect(call?.url.origin).toBe(server.uri);
    expect(call?.url.pathname).toBe("/:/timeline");
    expect(Object.fromEntries(call?.url.searchParams ?? [])).toEqual({
      ratingKey: "9",
      key: "/library/metadata/9",
      state: "playing",
      time: "12346",
      duration: "6000000",
      identifier: "com.plexapp.plugins.library",
    });
    expect(headers(call).get("X-Plex-Token")).toBe("server-token");
    expect(headers(call).get("X-Plex-Client-Identifier")).toBe("library-test");
    expect(call?.init?.redirect).toBe("error");
  });

  test("scrobble and unscrobble target the library identifier and rating key", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    await run(Library.scrobble(ctx, server, "9"));
    await run(Library.unscrobble(ctx, server, "9"));
    expect(calls.map((c) => `${c.url.pathname}?${c.url.searchParams}`)).toEqual([
      "/:/scrobble?identifier=com.plexapp.plugins.library&key=9",
      "/:/unscrobble?identifier=com.plexapp.plugins.library&key=9",
    ]);
  });

  test("a failed scrobble is a typed failure, not a silent success", async () => {
    stub(() => new Response("nope", { status: 500 }));
    const result = await run(Library.scrobble(ctx, server, "9"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });

  test("stream selection is a PUT on the part", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    await run(Library.selectStreams(ctx, server, 77, { subtitleStreamID: 0 }));
    expect(calls[0]?.init?.method).toBe("PUT");
    expect(`${calls[0]?.url.pathname}?${calls[0]?.url.searchParams}`).toBe(
      "/library/parts/77?subtitleStreamID=0&allParts=1",
    );
  });
});

const movie = (ratingKey: string, extra: Partial<MediaItem> = {}) => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: `Movie ${ratingKey}`,
  ...extra,
});

describe("hubs", () => {
  test("continue watching reads hub metadata and skips entries it cannot decode", async () => {
    stub(() =>
      Response.json({
        MediaContainer: {
          Hub: [
            {
              hubIdentifier: "continueWatching",
              Metadata: [movie("1", { viewOffset: 60_000, duration: 120_000 }), { odd: true }],
            },
          ],
        },
      }),
    );
    const result = await run(Library.continueWatching(ctx, server));
    const items = Result.getOrThrow(result);
    expect(items.map((i) => i.ratingKey)).toEqual(["1"]);
    expect(Library.progress(items[0] ?? movie("x"))).toBe(0.5);
  });

  test("servers without the continue watching hub fall back to On Deck", async () => {
    const calls = stub((url) =>
      url.pathname === "/hubs/continueWatching"
        ? new Response("missing", { status: 404 })
        : Response.json({ MediaContainer: { Metadata: [movie("2")] } }),
    );
    const items = Result.getOrThrow(await run(Library.continueWatching(ctx, server)));
    expect(items.map((i) => i.ratingKey)).toEqual(["2"]);
    expect(calls.map((c) => c.url.pathname)).toEqual(["/hubs/continueWatching", "/library/onDeck"]);
  });

  test("search groups results into movies, shows, episodes, music and photos", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: {
          Hub: [
            { type: "movie", Metadata: [movie("1")] },
            {
              type: "episode",
              Metadata: [
                { ...movie("3"), type: "episode" },
                { ...movie("4"), type: "show" },
              ],
            },
            { type: "track", Metadata: [{ ...movie("5"), type: "track" }] },
            { type: "photo", Metadata: [{ ...movie("6"), type: "photo" }] },
            { type: "genre", Directory: [{ tag: "Drama" }] },
          ],
        },
      }),
    );
    const groups = Result.getOrThrow(await run(Library.search(ctx, server, "orbit & co")));
    expect(calls[0]?.url.searchParams.get("query")).toBe("orbit & co");
    expect(groups.map((g) => [g.label, g.items.map((i) => i.ratingKey)])).toEqual([
      ["Movies", ["1"]],
      ["TV Shows", ["4"]],
      ["Episodes", ["3"]],
      ["Music", ["5"]],
      ["Photos", ["6"]],
    ]);
  });
});

describe("paged browse", () => {
  test("pages carry Plex paging parameters and totals", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: { offset: 60, totalSize: 500, Metadata: [movie("61"), movie("62")] },
      }),
    );
    const page = Result.getOrThrow(
      await run(Library.page(ctx, server, "1", { start: 60, size: 60, sort: "titleSort" })),
    );
    expect(page).toMatchObject({ offset: 60, totalSize: 500 });
    expect(Object.fromEntries(calls[0]?.url.searchParams ?? [])).toEqual({
      sort: "titleSort",
      "X-Plex-Container-Start": "60",
      "X-Plex-Container-Size": "60",
    });
  });

  test("servers that ignore paging report what they returned as the total", async () => {
    stub(() => Response.json({ MediaContainer: { Metadata: [movie("1"), movie("2")] } }));
    const page = Result.getOrThrow(
      await run(Library.page(ctx, server, "1", { start: 0, size: 60, sort: "addedAt:desc" })),
    );
    expect(page).toMatchObject({ offset: 0, totalSize: 2 });
  });
});

const ep = (ratingKey: string, index: number): MediaItem => ({
  ...movie(ratingKey),
  type: "episode",
  index,
});

describe("streams and markers", () => {
  const full = {
    ...movie("9"),
    Media: [
      {
        Part: [
          {
            id: 77,
            key: "/library/parts/77/file.mkv",
            Stream: [
              { id: 1, streamType: 1, codec: "h264" },
              { id: 2, streamType: 2, displayTitle: "English (AAC Stereo)", default: true },
              {
                id: 3,
                streamType: 2,
                extendedDisplayTitle: "Commentary (AAC Stereo)",
                selected: true,
              },
              { id: 4, streamType: 3, language: "English", key: "/library/streams/4" },
            ],
          },
        ],
      },
    ],
    Marker: [
      { type: "intro", startTimeOffset: 10_000, endTimeOffset: 70_000 },
      { type: "commercial", startTimeOffset: 100_000, endTimeOffset: 110_000 },
      { type: "credits", startTimeOffset: 5_000_000, endTimeOffset: 6_000_000 },
    ],
  };

  test("details asks for markers and parses audio, subtitles and skip markers", async () => {
    const calls = stub(() => Response.json({ MediaContainer: { Metadata: [full] } }));
    const item = Result.getOrThrow(await run(Library.details(ctx, server, "9")));
    expect(calls[0]?.url.pathname).toBe("/library/metadata/9");
    expect(calls[0]?.url.searchParams.get("includeMarkers")).toBe("1");
    expect(Streams.partId(item)).toBe(77);
    expect(Streams.audio(item).map(Streams.label)).toEqual([
      "English (AAC Stereo)",
      "Commentary (AAC Stereo)",
    ]);
    expect(Streams.current(Streams.audio(item))?.id).toBe(3);
    expect(Streams.subtitles(item).map((s) => [Streams.label(s), s.key])).toEqual([
      ["English", "/library/streams/4"],
    ]);
    const markers = Markers.of(item);
    expect(markers).toEqual([
      { kind: "intro", startMs: 10_000, endMs: 70_000 },
      { kind: "credits", startMs: 5_000_000, endMs: 6_000_000 },
    ]);
    expect(Markers.at(markers, 9_999)).toBeUndefined();
    expect(Markers.at(markers, 10_000)?.kind).toBe("intro");
    expect(Markers.at(markers, 70_000)).toBeUndefined();
    expect(Markers.at(markers, 5_500_000)?.kind).toBe("credits");
  });

  test("up next is the following episode of the season by index", () => {
    const season = [ep("c", 3), ep("a", 1), ep("b", 2)];
    expect(nextEpisode(season, ep("a", 1))?.ratingKey).toBe("b");
    expect(nextEpisode(season, ep("c", 3))).toBeUndefined();
  });

  test("watched state for leaves and containers", () => {
    expect(Library.isWatched({ ...movie("1"), viewCount: 1 })).toBe(true);
    expect(Library.isWatched({ ...movie("1"), viewCount: 1, viewOffset: 5 })).toBe(false);
    expect(Library.isWatched(movie("1"))).toBe(false);
    const show = { ...movie("2"), type: "show" };
    expect(Library.isWatched({ ...show, leafCount: 4, viewedLeafCount: 4 })).toBe(true);
    expect(Library.isWatched({ ...show, leafCount: 4, viewedLeafCount: 3 })).toBe(false);
    expect(Library.episodeCode({ ...movie("3"), type: "episode", parentIndex: 1, index: 2 })).toBe(
      "S01E02",
    );
  });
});

const channel: Channel = {
  id: "301",
  title: "Multiplex TV",
  epgIdentifier: "tv.plex.providers.epg.xmltv:71",
  gridKey: "301",
  vcn: "1",
};
const grid = (media: Record<string, unknown>) =>
  Response.json({
    MediaContainer: {
      Metadata: [
        { title: "On Air", Media: [{ Part: [{ key: "/livetv/301/live.m3u8" }], ...media }] },
      ],
    },
  });

describe("live TV", () => {
  test("tunes to what the guide says is on air for the channel", async () => {
    const calls = stub(() => grid({ channelIdentifier: "301", onAir: true }));
    const item = Result.getOrThrow(await run(Library.liveStream(ctx, server, channel)));
    expect(calls[0]?.url.pathname).toBe("/tv.plex.providers.epg.xmltv:71/grid");
    expect(calls[0]?.url.searchParams.get("channelGridKey")).toBe("301");
    expect(item).toMatchObject({
      type: "channel",
      title: "Multiplex TV · On Air",
      Media: [{ container: "m3u8", Part: [{ key: "/livetv/301/live.m3u8" }] }],
    });
    expect(Library.isPlayable(item)).toBe(true);
  });

  test("no on-air stream is an actionable LiveTvUnavailable", async () => {
    stub(() => grid({ channelIdentifier: "999", onAir: true }));
    const result = await run(Library.liveStream(ctx, server, channel));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(LiveTvUnavailable);
    expect(Result.isFailure(result) && result.failure.message).toContain("tuner");
  });
});
