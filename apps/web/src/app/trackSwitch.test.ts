import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { HttpStatusError } from "../client/errors";
import type { MediaItem } from "../client/library";
import {
  Playback,
  type PlaybackIntent,
  planPlayback,
  type TrackDelivery,
} from "../client/playback";
import { TrackSelection } from "./trackSelection";
import { type StopTranscode, TranscodeSessions } from "./transcodeSessions";

const identity = ClientIdentity.make("switch-test");
const ctx = { endpoints: Endpoints.live(), identity };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};
const movie: MediaItem = {
  ratingKey: "9",
  key: "/library/metadata/9",
  type: "movie",
  title: "Film",
  duration: 6_000_000,
  Media: [{ container: "mkv", Part: [{ key: "/library/parts/9/file.mkv", container: "mkv" }] }],
};
const browser = {
  decodingInfo: () => Promise.resolve({ supported: false, smooth: false }),
  canPlayNativeHls: false,
  mseSupported: true,
};

const delivery = (subtitles: "off" | "sidecar" | "burn"): TrackDelivery => ({
  kind: "Transcoded",
  subtitles,
});
const pick = (tracks: TrackDelivery, subtitleId: string, audioId = "1") => ({
  delivery: tracks,
  audioId,
  subtitleId,
});

const transcode = async (tracks: TrackDelivery) => {
  const intent: PlaybackIntent = await Effect.runPromise(
    planPlayback(ctx, server, movie, browser, {
      offsetSeconds: 0,
      viewport: { width: 1920, height: 1080 },
      tracks,
    }),
  );
  if (intent.kind !== "Hls" || intent.session === undefined) throw new Error("expected HLS");
  return { session: intent.session, url: new URL(intent.url) };
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };
let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});
function stubFetch(status = 200) {
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    calls.push({ url: new URL(input instanceof Request ? input.url : String(input)), init });
    return Promise.resolve(new Response(null, { status }));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return calls;
}

/** Sessions whose detach-stops run when `flush` is called, recording every stop. */
function recorder() {
  const stops: { readonly session: string; readonly keepalive: boolean }[] = [];
  const deferred: (() => void)[] = [];
  const stop: StopTranscode = (session, options) =>
    stops.push({ session, keepalive: options.keepalive });
  const sessions = TranscodeSessions.make(stop, (run) => deferred.push(run));
  const flush = () => deferred.splice(0).forEach((run) => run());
  return { stops, sessions, flush };
}

/** A window stand-in that delivers `pagehide`/`pageshow` to its listeners. */
function fakeWindow() {
  const listeners = new Map<string, (event: Event) => void>();
  return {
    addEventListener: (type: string, listener: EventListenerOrEventListenerObject | null) => {
      if (typeof listener === "function") listeners.set(type, listener);
    },
    removeEventListener: (type: string) => listeners.delete(type),
    fire: (type: string, persisted = false) =>
      listeners.get(type)?.(Object.assign(new Event(type), { persisted })),
  };
}

describe("subtitle and audio switching", () => {
  test("embedded text to embedded text (sidecar to sidecar) re-plans onto a fresh session and stops the old one", async () => {
    expect(
      TrackSelection.same(pick(delivery("sidecar"), "21"), pick(delivery("sidecar"), "22")),
    ).toBe(false);

    const first = await transcode(delivery("sidecar"));
    const second = await transcode(delivery("sidecar"));
    expect(first.session).toMatch(/^[0-9a-f-]{36}$/);
    expect(second.session).not.toBe(first.session);
    expect(first.url.searchParams.get("session")).toBe(first.session);
    expect(second.url.searchParams.get("session")).toBe(second.session);
    expect(second.url.searchParams.get("subtitles")).toBe("sidecar");

    // The player swaps sessions: the old one is stopped, the new one is left running.
    const { stops, sessions, flush } = recorder();
    sessions.attach(first.session);
    sessions.detach(first.session);
    sessions.attach(second.session);
    flush();
    expect(stops).toEqual([{ session: first.session, keepalive: false }]);

    const calls = stubFetch();
    const stopped = await Playback.stopTranscode(server, identity, first.session);
    expect(Result.isSuccess(stopped)).toBe(true);
    expect(calls).toHaveLength(1);
    const call = calls[0];
    expect(call?.url.origin).toBe(server.uri);
    expect(call?.url.pathname).toBe("/video/:/transcode/universal/stop");
    expect(call?.url.searchParams.get("session")).toBe(first.session);
    expect(call?.url.searchParams.has("X-Plex-Token")).toBe(false);
    expect(call?.init?.redirect).toBe("error");
    const headers = new Headers(call?.init?.headers);
    expect(headers.get("X-Plex-Token")).toBe("server-token");
    expect(headers.get("X-Plex-Client-Identifier")).toBe("switch-test");
  });

  test("bitmap to bitmap (burn to burn) re-plans", () => {
    expect(TrackSelection.same(pick(delivery("burn"), "31"), pick(delivery("burn"), "32"))).toBe(
      false,
    );
    expect(TrackSelection.same(pick(delivery("burn"), "31"), pick(delivery("burn"), "31"))).toBe(
      true,
    );
  });

  test("a new audio track or delivery re-plans; client-rendered picks keep the stream", () => {
    expect(
      TrackSelection.same(pick(delivery("off"), "off", "1"), pick(delivery("off"), "off", "2")),
    ).toBe(false);
    expect(TrackSelection.same(pick(delivery("sidecar"), "21"), pick(delivery("burn"), "21"))).toBe(
      false,
    );
    // External text subtitles are rendered by the browser; the server stream is unchanged.
    const serverDefault: TrackDelivery = { kind: "ServerDefault" };
    expect(TrackSelection.same(pick(serverDefault, "41"), pick(serverDefault, "42"))).toBe(true);
    expect(TrackSelection.same(pick(delivery("off"), "41"), pick(delivery("off"), "off"))).toBe(
      true,
    );
  });

  test("a failed stop is a typed failure that says playback is unaffected", async () => {
    stubFetch(404);
    const stopped = await Playback.stopTranscode(server, identity, "s-1");
    expect(Result.isFailure(stopped) && stopped.failure).toBeInstanceOf(HttpStatusError);
    expect(Result.isFailure(stopped) && stopped.failure.message).toContain(
      "playback is unaffected",
    );
  });
});

describe("transcode session lifetime", () => {
  test("pagehide stops the active session with a keepalive request, auth in the query", () => {
    const { stops, sessions, flush } = recorder();
    const page = fakeWindow();
    let restored = 0;
    const unsubscribe = TranscodeSessions.onPageExit(page, sessions, () => restored++);
    sessions.attach("s-1");
    page.fire("pagehide");
    page.fire("pagehide");
    expect(stops).toEqual([{ session: "s-1", keepalive: true }]);

    // Restored from the back/forward cache: the stopped session is re-planned, not resumed.
    page.fire("pageshow", true);
    expect(restored).toBe(1);
    sessions.detach("s-1");
    sessions.attach("s-2");
    flush();
    expect(stops).toEqual([{ session: "s-1", keepalive: true }]);
    unsubscribe();

    const calls = stubFetch();
    void Playback.stopTranscode(server, identity, "s-1", { keepalive: true });
    // Synchronous: the request exists before any await, as an unloading page requires.
    expect(calls).toHaveLength(1);
    const call = calls[0];
    expect(call?.init?.keepalive).toBe(true);
    expect(call?.init?.headers).toBeUndefined();
    expect(call?.init?.redirect).toBe("error");
    expect(call?.url.pathname).toBe("/video/:/transcode/universal/stop");
    expect(Object.fromEntries(call?.url.searchParams ?? [])).toMatchObject({
      session: "s-1",
      "X-Plex-Token": "server-token",
      "X-Plex-Client-Identifier": "switch-test",
    });
  });

  test("closing the player stops its session; a StrictMode remount of the same session does not", () => {
    const { stops, sessions, flush } = recorder();
    sessions.attach("s-1");
    sessions.detach("s-1");
    sessions.attach("s-1");
    flush();
    expect(stops).toEqual([]);
    sessions.detach("s-1");
    flush();
    expect(stops).toEqual([{ session: "s-1", keepalive: false }]);
  });
});
