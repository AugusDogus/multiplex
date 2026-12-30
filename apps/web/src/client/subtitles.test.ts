import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { SubtitleUnavailable, UnsafeServerPath } from "./errors";
import type { Stream } from "./library";
import { Subtitles } from "./subtitles";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("subtitle-test") };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};

const sub = (fields: Partial<Stream>): Stream => ({ id: 7, streamType: 3, ...fields });

describe("SRT to WebVTT", () => {
  test("converts timings, keeps i/b/u, drops font and ASS override tags, escapes markup", () => {
    const srt = [
      "\uFEFF1",
      "00:00:01,000 --> 00:00:04,500",
      '<font color="#ff0000">Hello</font> <i>world</i>',
      "{\\an8}Top & <3",
      "",
      "2",
      "0:01:02,5 --> 0:01:03,25",
      "Second",
      "",
    ].join("\r\n");
    expect(Result.getOrThrow(Subtitles.toWebVtt(srt, "srt"))).toBe(
      [
        "WEBVTT",
        "",
        "00:00:01.000 --> 00:00:04.500",
        "Hello <i>world</i>",
        "Top &amp; &lt;3",
        "",
        "00:01:02.500 --> 00:01:03.250",
        "Second",
        "",
      ].join("\n"),
    );
  });

  test("blocks without a valid timing line are skipped; a file with none is an error", () => {
    const vtt = Result.getOrThrow(
      Subtitles.toWebVtt("garbage\n\n1\n00:00:01,000 --> 00:00:02,000\nOk\n", "srt"),
    );
    expect(vtt).toBe("WEBVTT\n\n00:00:01.000 --> 00:00:02.000\nOk\n");
    const none = Subtitles.toWebVtt("not a subtitle file", "srt");
    expect(Result.isFailure(none) && none.failure).toContain("no SRT cues");
  });
});

describe("ASS/SSA to WebVTT", () => {
  const ass = [
    "[Script Info]",
    "Title: Example",
    "",
    "[V4+ Styles]",
    "Format: Name, Fontname",
    "Style: Default,Arial",
    "",
    "[Events]",
    "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text",
    "Dialogue: 0,0:00:05.10,0:00:07.00,Default,,0,0,0,,Later, with a comma",
    "Comment: 0,0:00:00.00,0:00:09.00,Default,,0,0,0,,not shown",
    "Dialogue: 0,0:00:01.00,0:00:02.50,Default,,0,0,0,,{\\i1}First{\\i0}\\Nline two\\hend",
    "Dialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,{\\p1}m 0 0 l 100 0{\\p0}",
  ].join("\n");

  test("reads the Events format, strips overrides, maps \\N and \\h, orders cues by start", () => {
    expect(Result.getOrThrow(Subtitles.toWebVtt(ass, "ass"))).toBe(
      [
        "WEBVTT",
        "",
        "00:00:01.000 --> 00:00:02.500",
        "First",
        "line two end",
        "",
        "00:00:05.100 --> 00:00:07.000",
        "Later, with a comma",
        "",
      ].join("\n"),
    );
  });

  test("a reordered Format line is honoured", () => {
    const reordered = [
      "[Events]",
      "Format: Start, End, Text",
      "Dialogue: 0:00:10.00,0:00:11.00,<b>bold?</b>",
    ].join("\n");
    expect(Result.getOrThrow(Subtitles.toWebVtt(reordered, "ass"))).toBe(
      "WEBVTT\n\n00:00:10.000 --> 00:00:11.000\n&lt;b&gt;bold?&lt;/b&gt;\n",
    );
  });
});

test("WebVTT passes through; a file without the header is refused", () => {
  const vtt = "WEBVTT\r\n\r\n00:00.000 --> 00:01.000\r\nHi\r\n";
  expect(Result.getOrThrow(Subtitles.toWebVtt(vtt, "vtt"))).toBe(
    "WEBVTT\n\n00:00.000 --> 00:01.000\nHi\n",
  );
  expect(Result.isFailure(Subtitles.toWebVtt("00:00.000 --> 00:01.000\nHi", "vtt"))).toBe(true);
});

describe("subtitle planning", () => {
  test("external text files render in the browser with no transcode", () => {
    for (const codec of ["srt", "subrip", "ass", "ssa", "vtt", "webvtt"])
      expect(Subtitles.plan(sub({ codec, key: "/library/streams/7" })).kind).toBe("Client");
    expect(Subtitles.plan(sub({ codec: "SRT", key: "/library/streams/7" }))).toMatchObject({
      kind: "Client",
      key: "/library/streams/7",
      format: "srt",
    });
  });

  test("embedded subtitles burn over HLS; external SRT/ASS/VTT render client-side", () => {
    for (const codec of ["mov_text", "tx3g", "srt", "subrip", "webvtt", "vtt", "ass", "ssa"])
      expect(Subtitles.plan(sub({ codec })).kind).toBe("Burn");
    for (const codec of ["pgs", "hdmv_pgs_subtitle", "vobsub", "dvd_subtitle"])
      expect(Subtitles.plan(sub({ codec })).kind).toBe("Burn");
    // An external file in a format the browser path cannot convert falls back to server burn.
    expect(Subtitles.plan(sub({ codec: "smi", key: "/library/streams/7" })).kind).toBe("Burn");
    expect(Subtitles.plan(undefined)).toEqual({ kind: "Off" });
  });

  test("delivery: embedded subtitles burn over HLS; off and client-side leave the video alone", () => {
    const client = Subtitles.plan(sub({ codec: "srt", key: "/library/streams/7" }));
    expect(Subtitles.delivery(client, false)).toEqual({ kind: "ServerDefault" });
    expect(Subtitles.delivery({ kind: "Off" }, false)).toEqual({ kind: "ServerDefault" });
    expect(Subtitles.delivery(client, true)).toEqual({ kind: "Transcoded", subtitles: "off" });
    expect(Subtitles.delivery(Subtitles.plan(sub({ codec: "mov_text" })), false)).toEqual({
      kind: "Transcoded",
      subtitles: "burn",
    });
    expect(Subtitles.delivery(Subtitles.plan(sub({ codec: "pgs" })), true)).toEqual({
      kind: "Transcoded",
      subtitles: "burn",
    });
  });
});

describe("loading an external subtitle", () => {
  let restore: (() => void) | undefined;
  afterEach(() => {
    restore?.();
    restore = undefined;
  });
  function stub(respond: () => Response) {
    const calls: { url: URL; init: RequestInit | undefined }[] = [];
    const fake = (input: RequestInfo | URL, init?: RequestInit) => {
      calls.push({ url: new URL(input instanceof Request ? input.url : String(input)), init });
      return Promise.resolve(respond());
    };
    const spy = spyOn(globalThis, "fetch").mockImplementation(
      Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
    );
    restore = () => spy.mockRestore();
    return calls;
  }

  test("fetches the stream key from the verified server with Plex auth and converts it", async () => {
    const calls = stub(() => new Response("1\n00:00:01,000 --> 00:00:02,000\nHi\n"));
    const plan = Subtitles.plan(sub({ codec: "srt", key: "/library/streams/7" }));
    if (plan.kind !== "Client") throw new Error("expected a client plan");
    const vtt = await Effect.runPromise(Subtitles.load(ctx, server, plan));
    expect(vtt).toBe("WEBVTT\n\n00:00:01.000 --> 00:00:02.000\nHi\n");
    expect(calls[0]?.url.href).toBe(`${server.uri}/library/streams/7`);
    const headers = new Headers(calls[0]?.init?.headers);
    expect(headers.get("X-Plex-Token")).toBe("server-token");
    expect(headers.get("X-Plex-Client-Identifier")).toBe("subtitle-test");
  });

  test("an unreadable file is a SubtitleUnavailable that says playback continues", async () => {
    stub(() => new Response("this is not srt"));
    const plan = Subtitles.plan(sub({ codec: "srt", key: "/library/streams/7" }));
    if (plan.kind !== "Client") throw new Error("expected a client plan");
    const result = await Effect.runPromise(Effect.result(Subtitles.load(ctx, server, plan)));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(SubtitleUnavailable);
    expect(Result.isFailure(result) && result.failure.message).toContain("Playback continues");
  });

  test("a stream key that is not server-relative is refused before any request", async () => {
    const calls = stub(() => new Response(""));
    const result = await Effect.runPromise(
      Effect.result(
        Subtitles.load(ctx, server, {
          kind: "Client",
          stream: sub({ codec: "srt" }),
          key: "https://evil.example/x.srt",
          format: "srt",
        }),
      ),
    );
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(UnsafeServerPath);
    expect(calls).toHaveLength(0);
  });
});

const video = (colorTrc: string) => ({ id: 1, streamType: 1, colorTrc });
const audio = (channels: number, codec = "eac3") => ({ id: 2, streamType: 2, channels, codec });

test("drawing a subtitle into the picture costs HDR and surround sound, and says nothing of what was not there", () => {
  expect(Subtitles.loss(video("smpte2084"), audio(8))).toEndWith(
    "you lose HDR and surround sound.",
  );
  expect(Subtitles.loss(video("arib-std-b67"), audio(2))).toEndWith("you lose HDR.");
  expect(Subtitles.loss(video("bt709"), audio(6))).toEndWith("you lose surround sound.");
  expect(Subtitles.loss(video("bt709"), audio(2))).toBeUndefined();
  expect(Subtitles.loss(video("bt709"), audio(6, "aac"))).toBeUndefined();
  expect(Subtitles.loss(undefined, undefined)).toBeUndefined();
});
