import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { Browse, BrowseQuery } from "./browse";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { HttpStatusError, LiveTvUnavailable, UnsafeServerPath } from "./errors";
import { type Channel, Library, type MediaItem } from "./library";
import { Markers, nextEpisode, resolveUpNext, Streams } from "./streams";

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

  test("search groups results into movies, shows, episodes, music, collections and photos", async () => {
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
            // Plex can send a collection's count as a string.
            {
              type: "collection",
              Metadata: [{ ...movie("7"), type: "collection", childCount: "3" }],
            },
            { type: "genre", Directory: [{ tag: "Drama" }] },
          ],
        },
      }),
    );
    const { groups, people } = Result.getOrThrow(
      await run(Library.search(ctx, server, "orbit & co")),
    );
    expect(people).toEqual([]);
    expect(calls[0]?.url.searchParams.get("query")).toBe("orbit & co");
    expect(calls[0]?.url.searchParams.get("includeCollections")).toBe("1");
    expect(groups.map((g) => [g.label, g.items.map((i) => i.ratingKey)])).toEqual([
      ["Movies", ["1"]],
      ["TV Shows", ["4"]],
      ["Episodes", ["3"]],
      ["Music", ["5"]],
      ["Collections", ["7"]],
      ["Photos", ["6"]],
    ]);
    expect(groups.find((g) => g.kind === "collections")?.items[0]?.childCount).toBe(3);
  });
});

test("search finds people, each once with the libraries that know them", async () => {
  const ana = "Ana Reyes";
  stub(() =>
    Response.json({
      MediaContainer: {
        Hub: [
          {
            type: "actor",
            Directory: [
              { tag: ana, key: "/library/sections/1/all?actor=5", librarySectionTitle: "Movies" },
              {
                tag: ana,
                key: "/library/sections/2/all?actor=5",
                librarySectionTitle: "TV Shows",
                thumb: "https://people.invalid/5.jpg",
              },
              // Somebody else by the same name, and an entry that leads nowhere.
              { tag: ana, key: "/library/sections/2/all?actor=6", librarySectionTitle: "TV Shows" },
              { tag: "No Page" },
            ],
          },
          {
            type: "director",
            Directory: [
              {
                tag: ana,
                key: "/library/sections/1/all?director=5",
                librarySectionTitle: "Movies",
              },
            ],
          },
          {
            type: "genre",
            Directory: [{ tag: "Anarchy", key: "/library/sections/1/all?genre=9" }],
          },
        ],
      },
    }),
  );
  const { groups, people } = Result.getOrThrow(await run(Library.search(ctx, server, "ana")));
  expect(groups).toEqual([]);
  expect(people).toEqual([
    {
      name: ana,
      id: "5",
      path: "/library/sections/1/all?actor=5",
      picture: "https://people.invalid/5.jpg",
      libraries: ["Movies", "TV Shows"],
    },
    {
      name: ana,
      id: "6",
      path: "/library/sections/2/all?actor=6",
      picture: undefined,
      libraries: ["TV Shows"],
    },
    {
      name: ana,
      id: undefined,
      path: "/library/sections/1/all?director=5",
      picture: undefined,
      libraries: ["Movies"],
    },
  ]);
});

describe("paged browse", () => {
  test("pages carry Plex paging parameters and totals", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: { offset: 60, totalSize: 500, Metadata: [movie("61"), movie("62")] },
      }),
    );
    const page = Result.getOrThrow(
      await run(Browse.page(ctx, server, "1", { start: 60, size: 60, query: BrowseQuery.empty })),
    );
    expect(page.rows.map((row) => row.kind)).toEqual(["Title", "Title"]);
    expect(page.totalSize).toBe(500);
    expect(Object.fromEntries(calls[0]?.url.searchParams ?? [])).toEqual({
      sort: "titleSort",
      "X-Plex-Container-Start": "60",
      "X-Plex-Container-Size": "60",
    });
  });

  test("servers that ignore paging report what they returned as the total", async () => {
    stub(() => Response.json({ MediaContainer: { Metadata: [movie("1"), movie("2")] } }));
    const page = Result.getOrThrow(
      await run(Browse.page(ctx, server, "1", { start: 0, size: 60, query: BrowseQuery.empty })),
    );
    expect(page.rows).toHaveLength(2);
    expect(page.totalSize).toBe(2);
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
    expect(Streams.currentAudio(item)?.id).toBe(3);
    expect(Streams.subtitles(item).map((s) => [Streams.label(s), s.key])).toEqual([
      ["English", "/library/streams/4"],
    ]);
    expect(Markers.of(item)).toEqual([
      { kind: "intro", startMs: 10_000, endMs: 70_000 },
      { kind: "commercial", startMs: 100_000, endMs: 110_000 },
      { kind: "credits", startMs: 5_000_000, endMs: 6_000_000 },
    ]);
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
    expect(Library.hasWatchProgress(movie("1"))).toBe(false);
    expect(Library.hasWatchProgress({ ...movie("1"), viewOffset: 5 })).toBe(true);
    // A song starts over, so the place it was left at says nothing about it. A book goes on.
    const minute = 60_000;
    const song = { ...movie("1"), type: "track", duration: 4 * minute, viewOffset: minute };
    const book = { ...song, duration: 90 * minute };
    expect(Library.hasWatchProgress(song)).toBe(false);
    expect(Library.hasWatchProgress(book)).toBe(true);
    expect(Library.isWatched({ ...song, viewCount: 1 })).toBe(true);
    expect(Library.isWatched({ ...book, viewCount: 1 })).toBe(false);
    expect(Library.hasWatchProgress({ ...movie("1"), viewCount: 1 })).toBe(true);
    const show = { ...movie("2"), type: "show" };
    // A menu offers one mark, not both.
    expect(Library.markOffered({ ...movie("1"), viewOffset: 5 })).toBe("Watched");
    expect(Library.markOffered({ ...movie("1"), viewCount: 1 })).toBe("Unwatched");
    expect(Library.markOffered({ ...show, leafCount: 4, viewedLeafCount: 3 })).toBe("Watched");
    expect(Library.markOffered({ ...movie("1"), type: "photo" })).toBeUndefined();
    expect(Library.isWatched({ ...show, leafCount: 4, viewedLeafCount: 4 })).toBe(true);
    expect(Library.isWatched({ ...show, leafCount: 4, viewedLeafCount: 3 })).toBe(false);
    expect(Library.hasWatchProgress({ ...show, leafCount: 4, viewedLeafCount: 0 })).toBe(false);
    expect(Library.hasWatchProgress({ ...show, leafCount: 4, viewedLeafCount: 3 })).toBe(true);
    expect(Library.episodeCode({ ...movie("3"), type: "episode", parentIndex: 1, index: 2 })).toBe(
      "S1 · E2",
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
  test("a lineup's own key looks up its guide, as real servers name it", async () => {
    stub((url) =>
      Response.json({
        MediaContainer: url.pathname.endsWith("/dvrs")
          ? { Dvr: [{ key: "73", epgIdentifier: "tv.plex.providers.epg.xmltv:73", lineup: "l" }] }
          : { Channel: [{ identifier: "1", key: "C1.tunarr", channelVcn: "1", title: "Sitcoms" }] },
      }),
    );
    expect(Result.getOrThrow(await run(Library.channels(ctx, server)))).toMatchObject([
      {
        id: "C1.tunarr",
        gridKey: "C1.tunarr",
        tuning: { channelIdentifier: "C1.tunarr" },
        vcn: "1",
      },
    ]);
  });

  test("tunes to what the guide says is on air for the channel", async () => {
    const calls = stub(() => grid({ channelIdentifier: "301", onAir: true }));
    const { item } = Result.getOrThrow(await run(Library.liveStream(ctx, server, channel)));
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

const stream = (id: number, fields: Record<string, unknown>) => ({
  id,
  streamType: 3,
  ...fields,
});

const audio = (id: number, fields: Record<string, unknown>) =>
  stream(id, { streamType: 2, ...fields });

/** A movie whose only part carries `streams`. */
const withStreams = (streams: readonly Record<string, unknown>[]): MediaItem => ({
  ratingKey: "9",
  key: "/library/metadata/9",
  type: "movie",
  title: "Film",
  Media: [
    {
      Part: [
        {
          id: 77,
          key: "/library/parts/77/file.mkv",
          Stream: streams.map((fields) => ({ id: 0, streamType: 2, ...fields })),
        },
      ],
    },
  ],
});

describe("current tracks", () => {
  test("a selected audio track beats the default and the first", () => {
    const item = withStreams([{ id: 5 }, { id: 6, default: true }, { id: 7, selected: true }]);
    expect(Streams.currentAudio(item)?.id).toBe(7);
  });

  test("a default audio track beats the first", () => {
    const item = withStreams([{ id: 5 }, { id: 6, default: true }, { id: 7 }]);
    expect(Streams.currentAudio(item)?.id).toBe(6);
  });

  test("unflagged audio falls back to the first track", () => {
    expect(Streams.currentAudio(withStreams([{ id: 5 }, { id: 7 }]))?.id).toBe(5);
  });

  test("audio ignores subtitle flags, and a part without audio has none", () => {
    const item = withStreams([
      { id: 8, streamType: 3, selected: true },
      { id: 5 },
      { id: 7, default: true },
    ]);
    expect(Streams.currentAudio(item)?.id).toBe(7);
    expect(Streams.currentAudio(withStreams([{ id: 8, streamType: 3 }]))).toBeUndefined();
  });

  test("unflagged subtitles stay Off; only a selected subtitle is current", () => {
    const unflagged = withStreams([{ id: 5 }, { id: 8, streamType: 3 }, { id: 9, streamType: 3 }]);
    expect(Streams.selectedSubtitle(unflagged)).toBeUndefined();
    const selected = withStreams([
      { id: 5 },
      { id: 8, streamType: 3 },
      { id: 9, streamType: 3, selected: true },
    ]);
    expect(Streams.selectedSubtitle(selected)?.id).toBe(9);
  });
});

describe("track labels", () => {
  test("labels prefer extendedDisplayTitle, then displayTitle, then language", () => {
    expect(
      Streams.label(
        stream(1, { extendedDisplayTitle: "English (SRT External)", displayTitle: "E" }),
      ),
    ).toBe("English (SRT External)");
    expect(Streams.label(stream(2, { extendedDisplayTitle: "", displayTitle: "Español" }))).toBe(
      "Español",
    );
    expect(Streams.label(stream(3, { language: "Deutsch", title: "Sign" }))).toBe("Deutsch");
    expect(Streams.label(stream(4, {}))).toBe("Track 4");
  });

  test("duplicate Chinese and Spanish tracks are told apart by title, flags, source and codec", () => {
    const labels = Streams.choices([
      stream(1, { displayTitle: "Chinese (SRT)", title: "Simplified", codec: "srt" }),
      stream(2, { displayTitle: "Chinese (SRT)", title: "Traditional", codec: "srt" }),
      stream(3, { displayTitle: "Spanish (PGS)", codec: "pgs", forced: true }),
      stream(4, { displayTitle: "Spanish (PGS)", codec: "pgs", hearingImpaired: true }),
      stream(5, { displayTitle: "English (SRT)", codec: "srt" }),
      stream(6, { displayTitle: "Korean", codec: "ass", key: "/library/streams/6" }),
      stream(7, { displayTitle: "Korean", codec: "ass", key: "/library/streams/7" }),
    ]).map((c) => c.label);
    expect(labels).toEqual([
      "Chinese (SRT) · Simplified",
      "Chinese (SRT) · Traditional",
      "Spanish (PGS) · Forced",
      "Spanish (PGS) · SDH",
      "English (SRT)",
      "Korean · External · ASS #1",
      "Korean · External · ASS #2",
    ]);
    expect(new Set(labels).size).toBe(labels.length);
  });

  test("raw codec tokens like MOV_TEXT never reach the picker", () => {
    const labels = Streams.choices([
      stream(1, { displayTitle: "English (MOV_TEXT)", codec: "mov_text" }),
      stream(2, { displayTitle: "Spanish (MOV_TEXT)", codec: "mov_text", forced: true }),
      stream(3, { displayTitle: "Spanish (MOV_TEXT)", codec: "mov_text", hearingImpaired: true }),
      stream(4, { displayTitle: "French (TX3G)", codec: "tx3g" }),
      stream(5, { displayTitle: "French", codec: "hdmv_pgs_subtitle" }),
      stream(6, { displayTitle: "German (SUBRIP)", codec: "subrip" }),
      stream(7, { displayTitle: "German (DVD_SUBTITLE)", codec: "dvd_subtitle" }),
      stream(8, { displayTitle: "Italian (SSA External)", codec: "ssa", key: "/s/8" }),
      stream(9, { displayTitle: "Chinese (MOV_TEXT)", title: "Simplified", codec: "mov_text" }),
      stream(10, { displayTitle: "Chinese (MOV_TEXT)", title: "Traditional", codec: "mov_text" }),
      stream(11, { displayTitle: "Dutch (MOV_TEXT)", codec: "mov_text" }),
      stream(12, { displayTitle: "Dutch (MOV_TEXT)", codec: "mov_text" }),
      stream(13, { displayTitle: "Japanese (HDMV_PGS_SUBTITLE)", codec: "hdmv_pgs_subtitle" }),
    ]).map((c) => c.label);
    expect(labels).toEqual([
      "English",
      "Spanish · Forced",
      "Spanish · SDH",
      "French · Text",
      "French · PGS",
      "German (SRT)",
      "German (VobSub)",
      "Italian (ASS External)",
      "Chinese · Simplified",
      "Chinese · Traditional",
      "Dutch #1",
      "Dutch #2",
      "Japanese (PGS)",
    ]);
    expect(labels.join(" ")).not.toMatch(/MOV_TEXT|TX3G|HDMV|SUBRIP|DVD_SUBTITLE/i);
    expect(
      Streams.label(stream(14, { extendedDisplayTitle: "(MOV_TEXT)", language: "Polski" })),
    ).toBe("Polski");
  });

  test("same-language audio is told apart by codec and channel layout before any position", () => {
    const labels = Streams.choices([
      audio(1, { displayTitle: "English", codec: "eac3", channels: 6 }),
      audio(2, { displayTitle: "English", codec: "aac", channels: 2 }),
      audio(3, { displayTitle: "French (AAC)", codec: "aac", channels: 6 }),
      audio(4, { displayTitle: "French (AAC)", codec: "aac", channels: 2 }),
      audio(5, { displayTitle: "German (AC3 5.1)", codec: "ac3", channels: 6 }),
      audio(6, {
        displayTitle: "German (AC3 5.1)",
        codec: "ac3",
        channels: 6,
        title: "Commentary",
      }),
      audio(7, { displayTitle: "Italian", codec: "opus", channels: 8 }),
      audio(8, { displayTitle: "Italian", codec: "opus", channels: 3 }),
      audio(9, { displayTitle: "Dutch", codec: "aac", channels: 10 }),
      audio(10, { displayTitle: "Dutch", codec: "aac", channels: 1 }),
    ]).map((c) => c.label);
    expect(labels).toEqual([
      "English · EAC3 · 5.1",
      "English · AAC · Stereo",
      "French (AAC) · 5.1",
      "French (AAC) · Stereo",
      "German (AC3 5.1)",
      "German (AC3 5.1) · Commentary",
      "Italian · Opus · 7.1",
      "Italian · Opus · 2.1",
      "Dutch · AAC · 10 ch",
      "Dutch · AAC · Mono",
    ]);
    expect(labels.join(" ")).not.toMatch(/#\d/);
  });

  test("a layout shared by every twin, or on a subtitle, is never added", () => {
    const labels = Streams.choices([
      stream(1, { streamType: 2, displayTitle: "English", channels: 2, forced: true }),
      stream(2, { streamType: 2, displayTitle: "English", channels: 2 }),
      stream(3, { displayTitle: "English (SRT)", channels: 2, hearingImpaired: true }),
      stream(4, { displayTitle: "English (SRT)", channels: 6 }),
    ]).map((c) => c.label);
    expect(labels).toEqual(["English · Forced", "English", "English (SRT) · SDH", "English (SRT)"]);
  });

  test("otherwise-identical twins prefer Plex's default flag over a position", () => {
    const labels = Streams.choices([
      stream(1, { displayTitle: "English (SRT)", codec: "srt" }),
      stream(2, { displayTitle: "English (SRT)", codec: "srt", default: true }),
      stream(3, { displayTitle: "Spanish (SRT)", codec: "srt", default: true }),
      stream(4, { displayTitle: "Spanish (SRT)", codec: "srt", default: true }),
    ]).map((c) => c.label);
    expect(labels).toEqual([
      "English (SRT)",
      "English (SRT) · Default",
      "Spanish (SRT) #1",
      "Spanish (SRT) #2",
    ]);
  });
});

const episode = (ratingKey: string, season: number, index: number): MediaItem => ({
  ...movie(ratingKey),
  type: "episode",
  index,
  parentIndex: season,
  parentRatingKey: `season-${season}`,
  grandparentRatingKey: "show",
});

const season = (index: number): MediaItem => ({
  ...movie(`season-${index}`),
  type: "season",
  index,
});

describe("cross-season Up Next", () => {
  const library: Record<string, readonly MediaItem[]> = {
    show: [season(2), season(0), season(1)],
    "season-1": [episode("s1e2", 1, 2), episode("s1e1", 1, 1)],
    "season-2": [episode("s2e2", 2, 2), episode("s2e1", 2, 1)],
  };
  const asked: string[] = [];
  const children = (key: string) => {
    asked.push(key);
    return Effect.succeed(library[key] ?? []);
  };

  test("within a season it is the next episode, without loading the show", async () => {
    asked.length = 0;
    const next = await Effect.runPromise(resolveUpNext(episode("s1e1", 1, 1), children));
    expect(next?.ratingKey).toBe("s1e2");
    expect(asked).toEqual(["season-1"]);
  });

  test("after a season finale it is episode 1 of the next season", async () => {
    asked.length = 0;
    const next = await Effect.runPromise(resolveUpNext(episode("s1e2", 1, 2), children));
    expect(next?.ratingKey).toBe("s2e1");
    expect(asked).toEqual(["season-1", "show", "season-2"]);
  });

  test("after the series finale, or for non-episodes, there is nothing next", async () => {
    expect(await Effect.runPromise(resolveUpNext(episode("s2e2", 2, 2), children))).toBeUndefined();
    expect(await Effect.runPromise(resolveUpNext(movie("1"), children))).toBeUndefined();
  });
});

describe("page exit and downloads", () => {
  test("the exit report is a keepalive GET sent synchronously, with auth in the query", () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    const sent = Library.timelineOnExit(ctx, server, {
      ratingKey: "9",
      key: "/library/metadata/9",
      state: "stopped",
      timeMs: 61_000,
      durationMs: 6_000_000,
    });
    expect(Result.isSuccess(sent)).toBe(true);
    // Synchronous: the request exists before any await, as an unloading page requires.
    expect(calls).toHaveLength(1);
    const call = calls[0];
    expect(call?.init?.keepalive).toBe(true);
    expect(call?.init?.headers).toBeUndefined();
    expect(call?.url.origin).toBe(server.uri);
    expect(call?.url.pathname).toBe("/:/timeline");
    expect(Object.fromEntries(call?.url.searchParams ?? [])).toMatchObject({
      ratingKey: "9",
      state: "stopped",
      time: "61000",
      "X-Plex-Token": "server-token",
      "X-Plex-Client-Identifier": "library-test",
    });
  });

  test("downloads are the original part with download=1 on the verified server", () => {
    const item: MediaItem = {
      ...movie("9"),
      Media: [{ Part: [{ key: "/library/parts/9/1/file.mkv" }] }],
    };
    const url = new URL(Result.getOrThrow(Library.downloadUrl(server, item)));
    expect(url.origin).toBe(server.uri);
    expect(url.pathname).toBe("/library/parts/9/1/file.mkv");
    expect(url.searchParams.get("download")).toBe("1");
    // The token travels as a header (see `download`), never in a link or the browser history.
    expect(url.searchParams.has("X-Plex-Token")).toBe(false);
    expect(Library.canDownload({ ...movie("1"), type: "show" })).toBe(false);
    const hostile: MediaItem = { ...movie("9"), Media: [{ Part: [{ key: "//evil.example/x" }] }] };
    expect(Result.isFailure(Library.downloadUrl(server, hostile))).toBe(true);
  });

  test("a download fetches the file with the token in a header and names it after the part", async () => {
    const calls = stub(() => new Response("bytes", { status: 200 }));
    const item: MediaItem = {
      ...movie("9"),
      Media: [{ Part: [{ key: "/library/parts/9/1/My%20File.mkv" }] }],
    };
    const result = await run(Library.download(ctx, server, item));
    expect(Result.isSuccess(result) && result.success.filename).toBe("My File.mkv");
    // Real part keys all end in `file.mkv`, whatever the file is called on the server.
    const real: MediaItem = {
      ...item,
      Media: [
        { Part: [{ key: "/library/parts/9/1/file.mkv", file: "/tv/Show/S1E1 - Pilot.mkv" }] },
      ],
    };
    const named = await run(Library.download(ctx, server, real));
    expect(Result.isSuccess(named) && named.success.filename).toBe("S1E1 - Pilot.mkv");
    expect(Result.isSuccess(result) && (await result.success.blob.text())).toBe("bytes");
    expect(calls[0]?.url.searchParams.has("X-Plex-Token")).toBe(false);
    expect(headers(calls[0]).get("X-Plex-Token")).toBe("server-token");
    const missing = await run(Library.download(ctx, server, { ...movie("9"), type: "show" }));
    expect(Result.isFailure(missing) && missing.failure).toBeInstanceOf(UnsafeServerPath);
  });

  test("artwork URLs hold no token; loading one sends it as a header, only to the server", async () => {
    const href = Library.imageUrl(server, "/library/metadata/9/thumb/1", 400, 600);
    expect(new URL(href).searchParams.has("X-Plex-Token")).toBe(false);
    const calls = stub(() => new Response("png", { status: 200 }));
    expect(Result.isSuccess(await run(Library.image(ctx, server, href)))).toBe(true);
    expect(headers(calls[0]).get("X-Plex-Token")).toBe("server-token");
    const elsewhere = await run(Library.image(ctx, server, "https://evil.example/x.png"));
    expect(Result.isFailure(elsewhere)).toBe(true);
    expect(calls).toHaveLength(1);
  });
});

const onNow = (media: Record<string, unknown>) =>
  Response.json({
    MediaContainer: {
      Hub: [
        {
          Metadata: [
            { title: "News", Media: [{ Part: [{ key: "/livetv/301/news.m3u8" }], ...media }] },
          ],
        },
      ],
    },
  });

describe("live TV guide fallbacks", () => {
  test("an empty grid falls back to the On Now hub, keeping the colon in the EPG path", async () => {
    const calls = stub((url) =>
      url.pathname.endsWith("/grid")
        ? Response.json({ MediaContainer: {} })
        : onNow({ channelIdentifier: "301", onAir: true }),
    );
    const { item } = Result.getOrThrow(await run(Library.liveStream(ctx, server, channel)));
    expect(calls.map((c) => c.url.pathname)).toEqual([
      "/tv.plex.providers.epg.xmltv:71/grid",
      "/tv.plex.providers.epg.xmltv:71/hubs/onnow/all",
    ]);
    expect(calls.every((c) => !c.url.href.includes("%3A"))).toBe(true);
    expect(item.title).toBe("Multiplex TV · News");
  });

  test("a 404 from both guide endpoints degrades to LiveTvUnavailable, not an HTTP error", async () => {
    stub(() => new Response("", { status: 404 }));
    const result = await run(Library.liveStream(ctx, server, channel));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(LiveTvUnavailable);
  });

  test("other guide failures are still reported", async () => {
    stub(() => new Response("", { status: 500 }));
    const result = await run(Library.liveStream(ctx, server, channel));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });

  test("a channel with a tuner is tuned over POST, and its session keeps the name it was given", async () => {
    const tunable: Channel = { ...channel, tuning: { dvrKey: "7", channelIdentifier: "002" } };
    const tuned = {
      MediaContainer: {
        MediaSubscription: [
          {
            MediaGrabOperation: [
              {
                Metadata: {
                  key: "/livetv/sessions/abc",
                  ratingKey: "99",
                  title: "News",
                  Media: [{ Part: [{ key: "/livetv/sessions/abc/1/index.m3u8" }] }],
                },
              },
            ],
          },
        ],
      },
    };
    const calls = stub((url) =>
      url.pathname.endsWith("/tune")
        ? Response.json(tuned)
        : url.pathname.endsWith("/grid")
          ? Response.json({ MediaContainer: {} })
          : onNow({ channelIdentifier: "301", onAir: true }),
    );
    const { item, tuned: session } = Result.getOrThrow(
      await run(Library.liveStream(ctx, server, tunable, { id: "mine" })),
    );
    expect(calls.map((c) => [c.init?.method, c.url.pathname])).toEqual([
      ["POST", "/livetv/dvrs/7/channels/002/tune"],
    ]);
    expect(new Headers(calls[0]?.init?.headers).get("X-Plex-Session-Identifier")).toBe("mine");
    expect(item).toMatchObject({
      type: "channel",
      key: "/livetv/sessions/abc",
      title: "Multiplex TV · News",
      Media: [{ Part: [{ key: "/livetv/sessions/abc/1/index.m3u8" }] }],
    });
    expect(session).toEqual({ id: "mine", key: "/livetv/sessions/abc", ratingKey: "99" });
  });

  test("a tune the server is not ready for is asked for once more", async () => {
    const tunable: Channel = { ...channel, tuning: { dvrKey: "7", channelIdentifier: "002" } };
    const calls = stub(() => new Response("", { status: 503 }));
    const result = await run(Library.liveStream(ctx, server, tunable));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
    expect(calls).toHaveLength(2);
  });

  test("an antenna without a guide still lists its channels", async () => {
    stub((url) =>
      Response.json({
        MediaContainer: url.pathname.endsWith("/dvrs")
          ? { Dvr: [{ key: "1", lineup: "l" }] }
          : { Channel: [{ key: "5.1", title: "KQED" }] },
      }),
    );
    const channels = Result.getOrThrow(await run(Library.channels(ctx, server)));
    expect(channels.map((c) => [c.title, c.epgIdentifier])).toEqual([["KQED", undefined]]);
  });

  test("a tune that returns no stream says so", async () => {
    const message = "Could not tune channel. Please check your tuner or antenna.";
    stub(() => Response.json({ MediaContainer: { size: 0, message, status: -1 } }));
    const tunable: Channel = { ...channel, tuning: { dvrKey: "7", channelIdentifier: "002" } };
    const result = await run(Library.liveStream(ctx, server, tunable));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(LiveTvUnavailable);
    expect(Result.isFailure(result) && result.failure.message).toContain(message);
  });

  test("an unexpected EPG identifier is refused before any request", async () => {
    const calls = stub(() => new Response(""));
    const result = await run(
      Library.liveStream(ctx, server, { ...channel, epgIdentifier: "../../library?x" }),
    );
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(LiveTvUnavailable);
    expect(calls).toHaveLength(0);
  });
});

describe("section extras and Continue Watching removal", () => {
  test("remove from Continue Watching is a PUT with the rating key and server token", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    expect(Result.isSuccess(await run(Library.removeFromContinueWatching(ctx, server, "9")))).toBe(
      true,
    );
    const [call] = calls;
    expect(call?.init?.method).toBe("PUT");
    expect(call?.url.origin).toBe(server.uri);
    expect(call?.url.pathname).toBe("/actions/removeFromContinueWatching");
    expect(call?.url.searchParams.get("ratingKey")).toBe("9");
    expect(headers(call).get("X-Plex-Token")).toBe("server-token");
  });

  test("a refused removal is an HttpStatusError, not success", async () => {
    stub(() => new Response("", { status: 404 }));
    const result = await run(Library.removeFromContinueWatching(ctx, server, "9"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });

  test("section hubs keep titled hubs with drawable items, skipping odd entries", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: {
          size: 4,
          Hub: [
            {
              hubIdentifier: "movie.inprogress.1",
              type: "movie",
              title: "Continue Watching",
              size: 2,
              key: "/hubs/sections/1/continueWatching/items",
              more: false,
              Metadata: [movie("1"), { title: "no rating key" }],
            },
            {
              hubIdentifier: "movie.recentlyadded.1",
              title: "Recently Added",
              key: "/library/sections/1/all?sort=addedAt:desc",
              more: "1",
              Metadata: [movie("3")],
            },
            { hubIdentifier: "movie.empty.1", title: "Nothing Here", size: 0 },
            { title: "Untagged", Metadata: [movie("2")] },
            { hubIdentifier: "broken" },
          ],
        },
      }),
    );
    const hubs = Result.getOrThrow(await run(Library.sectionHubs(ctx, server, "1", 5)));
    expect(calls[0]?.url.pathname).toBe("/hubs/sections/1");
    expect(calls[0]?.url.searchParams.get("count")).toBe("5");
    expect(hubs.map((h) => [h.id, h.title, h.items.map((i) => i.ratingKey), h.key])).toEqual([
      ["movie.inprogress.1", "Continue Watching", ["1"], undefined],
      [
        "movie.recentlyadded.1",
        "Recently Added",
        ["3"],
        "/library/sections/1/all?sort=addedAt:desc",
      ],
      ["Untagged", "Untagged", ["2"], undefined],
    ]);
  });

  test("a server without section hubs (404) has none; other failures surface", async () => {
    stub(() => new Response("", { status: 404 }));
    expect(Result.getOrThrow(await run(Library.sectionHubs(ctx, server, "1")))).toEqual([]);
    restore?.();
    stub(() => new Response("", { status: 500 }));
    const result = await run(Library.sectionHubs(ctx, server, "1"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });

  test("collections page the section and accept counts as numbers or numeric strings", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: {
          Metadata: [
            {
              ratingKey: "901",
              key: "/library/collections/901/children",
              title: "A",
              childCount: 2,
            },
            {
              ratingKey: "902",
              key: "/library/collections/902/children",
              title: "B",
              childCount: "7",
            },
            { key: "/library/collections/903/children", title: "no rating key" },
          ],
        },
      }),
    );
    const collections = Result.getOrThrow(await run(Library.collections(ctx, server, "1")));
    expect(calls[0]?.url.pathname).toBe("/library/sections/1/collections");
    expect(Object.fromEntries(calls[0]?.url.searchParams ?? [])).toEqual({
      "X-Plex-Container-Start": "0",
      "X-Plex-Container-Size": "50",
    });
    expect(collections.map((c) => [c.ratingKey, c.childCount])).toEqual([
      ["901", 2],
      ["902", 7],
    ]);
  });

  test("a section with more collections than one page lists them all", async () => {
    stub((url) => {
      const start = Number(url.searchParams.get("X-Plex-Container-Start"));
      const size = Number(url.searchParams.get("X-Plex-Container-Size"));
      const Metadata = Array.from({ length: Math.min(size, 120 - start) }, (_, index) => ({
        ratingKey: String(start + index),
        key: `/library/collections/${start + index}/children`,
        title: `Collection ${start + index}`,
      }));
      return Response.json({ MediaContainer: { totalSize: 120, offset: start, Metadata } });
    });
    const collections = Result.getOrThrow(await run(Library.collections(ctx, server, "1")));
    expect(new Set(collections.map((c) => c.ratingKey)).size).toBe(120);
  });

  test("collection items come from the collection's children", async () => {
    const calls = stub(() =>
      Response.json({ MediaContainer: { Metadata: [movie("101"), movie("102"), movie("101")] } }),
    );
    const items = Result.getOrThrow(await run(Library.collectionItems(ctx, server, "901")));
    expect(calls[0]?.url.pathname).toBe("/library/collections/901/children");
    expect(items.map((i) => i.ratingKey)).toEqual(["101", "102"]);
  });

  test("a hostile section key never leaves the verified server", async () => {
    const calls = stub(() => Response.json({ MediaContainer: {} }));
    await run(Library.collections(ctx, server, "../../evil.example/x"));
    expect(calls.every((c) => c.url.origin === server.uri)).toBe(true);
    expect(calls[0]?.url.pathname).toBe("/library/sections/..%2F..%2Fevil.example%2Fx/collections");
  });
});

test("a track Plex has not numbered yet never costs the item", async () => {
  stub(() =>
    Response.json({
      MediaContainer: {
        Metadata: [
          {
            ratingKey: "1",
            key: "/library/metadata/1",
            type: "episode",
            title: "Pilot",
            Media: [
              {
                Part: [
                  {
                    key: "/p",
                    Stream: [
                      { streamType: 3, codec: "eia_608" },
                      { id: 7, streamType: 2, codec: "aac" },
                    ],
                  },
                ],
              },
            ],
          },
        ],
      },
    }),
  );
  const item = Result.getOrThrow(await run(Library.details(ctx, server, "1")));
  expect(item.Media?.[0]?.Part[0]?.Stream?.map((track) => track.id)).toEqual([7]);
});
