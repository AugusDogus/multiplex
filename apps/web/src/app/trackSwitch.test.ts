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
  Quality,
  type TrackDelivery,
  type TranscodeSession,
} from "../client/playback";
import { Streams } from "../client/streams";
import { StreamPair, TrackSelection } from "./trackSelection";
import { type SwitchRequest, TrackSwitch } from "./trackSwitch";
import { type StopSession, TranscodeSessions } from "./transcodeSessions";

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
const song: MediaItem = {
  ratingKey: "12",
  key: "/library/metadata/12",
  type: "track",
  title: "Song",
  duration: 240_000,
  Media: [{ container: "wma", Part: [{ key: "/library/parts/12/file.wma", container: "wma" }] }],
};
const browser = {
  decodingInfo: () => Promise.resolve({ supported: false, smooth: false }),
  canPlayNativeHls: false,
  mseSupported: true,
  hdrScreen: true,
};

const delivery = (subtitles: "off" | "burn"): TrackDelivery => ({
  kind: "Transcoded",
  subtitles,
});
const pick = (tracks: TrackDelivery, subtitleId: string, audioId = "1"): TrackSelection => ({
  delivery: tracks,
  audioId,
  subtitleId,
});
const video = (id: string): TranscodeSession => ({ id, media: "video" });

const transcode = async (item: MediaItem, tracks?: TrackDelivery) => {
  const intent: PlaybackIntent = await Effect.runPromise(
    planPlayback(ctx, server, item, browser, {
      offsetSeconds: 0,
      viewport: { width: 1920, height: 1080 },
      ...(tracks === undefined ? {} : { tracks }),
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
  const stops: { readonly session: TranscodeSession; readonly keepalive: boolean }[] = [];
  const deferred: (() => void)[] = [];
  const stop: StopSession<TranscodeSession> = (session, options) =>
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
  test("burned-in to burned-in re-plans onto a fresh session and stops the old one", async () => {
    expect(TrackSelection.same(pick(delivery("burn"), "21"), pick(delivery("burn"), "22"))).toBe(
      false,
    );

    const first = await transcode(movie, delivery("burn"));
    const second = await transcode(movie, delivery("burn"));
    expect(first.session.id).toMatch(/^[0-9a-f-]{36}$/);
    expect(first.session.media).toBe("video");
    expect(second.session.id).not.toBe(first.session.id);
    expect(first.url.searchParams.get("session")).toBe(first.session.id);
    expect(second.url.searchParams.get("session")).toBe(second.session.id);
    expect(Object.fromEntries(second.url.searchParams)).toMatchObject({
      directPlay: "0",
      directStream: "0",
      subtitles: "burn",
      subtitleSize: "100",
    });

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
    expect(call?.url.searchParams.get("session")).toBe(first.session.id);
    expect(call?.url.searchParams.has("X-Plex-Token")).toBe(false);
    expect(call?.init?.redirect).toBe("error");
    const headers = new Headers(call?.init?.headers);
    expect(headers.get("X-Plex-Token")).toBe("server-token");
    expect(headers.get("X-Plex-Client-Identifier")).toBe("switch-test");
  });

  test("an audio transcode is started and stopped on the music transcoder", async () => {
    const { session, url } = await transcode(song);
    expect(session.media).toBe("audio");
    expect(url.pathname).toBe("/music/:/transcode/universal/start.m3u8");
    // Without naming a format, a server refuses to convert music at all.
    expect(url.searchParams.get("X-Plex-Client-Profile-Extra")).toContain("type=musicProfile");

    const { stops, sessions, flush } = recorder();
    sessions.attach(session);
    sessions.detach(session);
    flush();
    expect(stops).toEqual([{ session, keepalive: false }]);

    const calls = stubFetch();
    const stopped = await Playback.stopTranscode(server, identity, session);
    expect(Result.isSuccess(stopped)).toBe(true);
    expect(calls.map((c) => c.url.pathname)).toEqual(["/music/:/transcode/universal/stop"]);
    expect(calls[0]?.url.searchParams.get("session")).toBe(session.id);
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
    expect(TrackSelection.same(pick(delivery("off"), "21"), pick(delivery("burn"), "21"))).toBe(
      false,
    );
    // External text subtitles are rendered by the browser; the server stream is unchanged.
    const serverDefault: TrackDelivery = { kind: "ServerDefault" };
    expect(TrackSelection.same(pick(serverDefault, "41"), pick(serverDefault, "42"))).toBe(true);
    expect(TrackSelection.same(pick(delivery("off"), "41"), pick(delivery("off"), "off"))).toBe(
      true,
    );
  });

  test("a session PMS already ended counts as stopped", async () => {
    stubFetch(404);
    const stopped = await Playback.stopTranscode(server, identity, video("s-1"));
    expect(Result.isSuccess(stopped)).toBe(true);
  });

  test("a failed stop is a typed failure", async () => {
    stubFetch(500);
    const stopped = await Playback.stopTranscode(server, identity, video("s-1"));
    expect(Result.isFailure(stopped) && stopped.failure).toBeInstanceOf(HttpStatusError);
  });
});

type Fail = { readonly message: string };
const playing = pick(delivery("burn"), "21");
const burn22 = pick(delivery("burn"), "22");
const burn23 = pick(delivery("burn"), "23");

/** A switch from `playing` whose steps answer as scripted, counting calls and discards. */
function scripted(
  to: TrackSelection,
  steps: {
    readonly persist?: () => Promise<Result.Result<void, Fail>>;
    readonly restore?: () => Promise<Result.Result<void, Fail>>;
    readonly plan?: () => Promise<Result.Result<string, Fail>>;
  },
) {
  const counts = { persist: 0, plan: 0, restore: 0 };
  const discarded: string[] = [];
  const request: SwitchRequest<string, Fail> = {
    from: playing,
    to,
    replan: "IfChanged",
    persist: (streams) => {
      // A write of the pair that plays (and not of `to`) puts it back.
      if (StreamPair.same(streams, TrackSelection.streams(to))) {
        counts.persist++;
        return steps.persist?.() ?? Promise.resolve(Result.void);
      }
      counts.restore++;
      return steps.restore?.() ?? Promise.resolve(Result.void);
    },
    plan: () => {
      counts.plan++;
      return steps.plan?.() ?? Promise.resolve(Result.succeed(`session-${to.subtitleId}`));
    },
    discard: (stale) => discarded.push(stale),
  };
  return { request, counts, discarded };
}

/** Lets queued promise chains (the write queue) advance without any real delay. */
const settle = (turns = 10): Promise<void> =>
  turns === 0 ? Promise.resolve() : Promise.resolve().then(() => settle(turns - 1));

/**
 * A media part on a fake PMS whose `PUT /library/parts/{id}` requests land only when the test
 * delivers them, as a slow network would; it records every request and any overlap.
 */
function fakePart() {
  const state = { persisted: playing.subtitleId, inFlight: 0, overlapped: false };
  const requests: string[] = [];
  const pending = new Map<string, () => void>();
  const put = (subtitleId: string) => {
    requests.push(subtitleId);
    if (++state.inFlight > 1) state.overlapped = true;
    const landed = Promise.withResolvers<Result.Result<void, Fail>>();
    pending.set(subtitleId, () => {
      state.persisted = subtitleId;
      state.inFlight--;
      landed.resolve(Result.void);
    });
    return landed.promise;
  };
  /** Delivers the PUT for `subtitleId`; false when no such request was ever sent. */
  const land = (subtitleId: string) => {
    const deliver = pending.get(subtitleId);
    pending.delete(subtitleId);
    deliver?.();
    return deliver !== undefined;
  };
  const request = (
    to: TrackSelection,
    plan: () => Promise<Result.Result<string, Fail>> = () =>
      Promise.resolve(Result.succeed(`session-${to.subtitleId}`)),
  ): SwitchRequest<string, Fail> => ({
    from: playing,
    to,
    replan: "IfChanged",
    persist: (streams) => put(String(streams.subtitleStreamID)),
    plan,
    discard: () => {},
  });
  return { state, requests, land, request };
}

type SavedStreams = ReturnType<typeof TrackSelection.streams>;

/**
 * A media part on a fake PMS that saves an audio and subtitle pair. Like `PUT /library/parts/{id}`,
 * a write updates only the streams it names. Writes land in order when the test delivers them.
 * Requests carry `TrackSelection.streams`, as Watch sends them.
 */
function fakePairPart(initial: TrackSelection) {
  const state: { saved: SavedStreams; plans: number; discarded: string[] } = {
    saved: TrackSelection.streams(initial),
    plans: 0,
    discarded: [],
  };
  const requests: SavedStreams[] = [];
  const pending: ((reply: Result.Result<void, Fail>) => void)[] = [];
  const put = (streams: SavedStreams) => {
    requests.push(streams);
    const landed = Promise.withResolvers<Result.Result<void, Fail>>();
    pending.push((reply) => {
      if (Result.isSuccess(reply)) state.saved = { ...state.saved, ...streams };
      landed.resolve(reply);
    });
    return landed.promise;
  };
  const deliver = (reply: Result.Result<void, Fail>) => {
    const next = pending.shift();
    next?.(reply);
    return next !== undefined;
  };
  /** Delivers the oldest PUT still on the wire; false when none is. */
  const land = () => deliver(Result.void);
  /** Fails the oldest PUT still on the wire without saving it; false when none is. */
  const fail = (message: string) => deliver(Result.fail({ message }));
  const request = (
    from: TrackSelection,
    to: TrackSelection,
    replan: SwitchRequest<string, Fail>["replan"] = "IfChanged",
    plan: () => Promise<Result.Result<string, Fail>> = () =>
      Promise.resolve(Result.succeed(`session-${to.audioId}-${to.subtitleId}`)),
  ): SwitchRequest<string, Fail> => ({
    from,
    to,
    replan,
    persist: put,
    plan: () => {
      state.plans++;
      return plan();
    },
    discard: (stale) => state.discarded.push(stale),
  });
  return { state, requests, land, fail, request };
}

/** What Web shows: a pick only once its switch applies; failed and stale switches change nothing. */
function webPicker(initial: TrackSelection) {
  const shown = { selection: initial };
  const show = (outcome: Awaited<ReturnType<TrackSwitch["run"]>>) => {
    if (outcome.kind === "Kept" || outcome.kind === "Replanned")
      shown.selection = outcome.selection;
    return outcome;
  };
  return { shown, show };
}

/**
 * (audio=2, sub=4) plays; PUT sub=5 lands on PMS but audio=3 supersedes it, then PUT audio=3
 * fails. Returns the outcomes once the restore PUT is on the wire.
 */
async function supersededSaveThenFailedSave() {
  const initial = pick(delivery("burn"), "4", "2");
  const switcher = TrackSwitch.make();
  const part = fakePairPart(initial);
  const web = webPicker(initial);

  const sub5 = switcher.run(part.request(initial, { ...initial, subtitleId: "5" })).then(web.show);
  await settle();
  const audio3 = switcher.run(part.request(initial, { ...initial, audioId: "3" })).then(web.show);
  await settle();

  expect(part.land()).toBe(true);
  expect(part.state.saved).toEqual({ audioStreamID: 2, subtitleStreamID: 5 });
  await settle();
  expect(part.fail("PUT audio=3 failed")).toBe(true);
  await settle();
  // PMS drifted to the superseded sub=5 pick, so the failed switch puts back what plays.
  expect(part.requests).toEqual([
    { audioStreamID: 2, subtitleStreamID: 5 },
    { audioStreamID: 3, subtitleStreamID: 4 },
    { audioStreamID: 2, subtitleStreamID: 4 },
  ]);
  return { initial, switcher, part, web, sub5, audio3 };
}

describe("track switch ordering and rollback", () => {
  test("a failed selectStreams keeps the playing selection and the same pick retries", async () => {
    const switcher = TrackSwitch.make();
    const failing = scripted(burn22, {
      persist: () => Promise.resolve(Result.fail({ message: "PUT failed" })),
    });
    const failed = await switcher.run(failing.request);
    expect(failed).toEqual({
      kind: "Failed",
      selection: playing,
      error: { message: "PUT failed" },
    });
    expect(failing.counts).toEqual({ persist: 1, plan: 0, restore: 0 });

    // Nothing advanced, so picking the same track again is a real change and re-plans.
    expect(failed.kind === "Failed" && TrackSelection.same(failed.selection, burn22)).toBe(false);
    const retry = scripted(burn22, {});
    expect(await switcher.run({ ...retry.request, from: playing })).toEqual({
      kind: "Replanned",
      selection: burn22,
      planned: "session-22",
    });
    expect(retry.counts).toEqual({ persist: 1, plan: 1, restore: 0 });
  });

  test("tracks the server was not told of are saved before it makes a stream", async () => {
    const switcher = TrackSwitch.make();
    // The Playback settings chose what plays; the server still has its own pair.
    switcher.holds(TrackSelection.streams(burn23));
    const quality = scripted(playing, {});
    const changed = await switcher.run({ ...quality.request, replan: "Always" });
    expect(changed).toMatchObject({ kind: "Replanned", selection: playing });
    expect(quality.counts).toEqual({ persist: 1, plan: 1, restore: 0 });
  });

  test("a failed re-plan keeps the playing selection and the same pick re-plans again", async () => {
    const switcher = TrackSwitch.make();
    let attempts = 0;
    const flaky = scripted(burn22, {
      plan: () =>
        Promise.resolve(
          ++attempts === 1
            ? Result.fail({ message: "transcoder busy" })
            : Result.succeed("session-22"),
        ),
    });
    const failed = await switcher.run(flaky.request);
    expect(failed).toMatchObject({ kind: "Failed", selection: playing });

    const retried = await switcher.run(flaky.request);
    expect(retried).toEqual({ kind: "Replanned", selection: burn22, planned: "session-22" });
    expect(flaky.counts).toEqual({ persist: 2, plan: 2, restore: 1 });
    expect(flaky.discarded).toEqual([]);
  });

  test("out-of-order replies apply only the newest pick and stop the stale session", async () => {
    const switcher = TrackSwitch.make();
    const slow = Promise.withResolvers<Result.Result<string, Fail>>();
    const older = scripted(burn22, { plan: () => slow.promise });
    const newer = scripted(pick(delivery("burn"), "23"), {});

    const olderOutcome = switcher.run(older.request);
    // Let the older switch reach its re-plan before the newer one starts.
    await settle();
    expect(older.counts).toEqual({ persist: 1, plan: 1, restore: 0 });
    const newerOutcome = await switcher.run(newer.request);
    expect(newerOutcome).toMatchObject({ kind: "Replanned", planned: "session-23" });

    slow.resolve(Result.succeed("session-22"));
    expect(await olderOutcome).toEqual({ kind: "Superseded" });
    expect(older.discarded).toEqual(["session-22"]);
    expect(newer.discarded).toEqual([]);
  });

  test("a stale failure is ignored, not reported over the newer pick", async () => {
    const switcher = TrackSwitch.make();
    const slow = Promise.withResolvers<Result.Result<void, Fail>>();
    const older = scripted(burn22, { persist: () => slow.promise });
    const olderOutcome = switcher.run(older.request);
    await settle();
    const newer = scripted(pick(delivery("burn"), "23"), {});
    const newerOutcome = switcher.run(newer.request);
    await settle();
    // The newer write waits for the older one to settle.
    expect(newer.counts.persist).toBe(0);

    slow.resolve(Result.fail({ message: "PUT failed" }));
    expect(await olderOutcome).toEqual({ kind: "Superseded" });
    expect((await newerOutcome).kind).toBe("Replanned");
    expect(older.counts.plan).toBe(0);
  });

  test("reverting to the playing track while a switch is in flight keeps the stream", async () => {
    const switcher = TrackSwitch.make();
    const slow = Promise.withResolvers<Result.Result<string, Fail>>();
    const away = scripted(burn22, { plan: () => slow.promise });
    const awayOutcome = switcher.run(away.request);
    await settle();

    const back = scripted(playing, {});
    expect(await switcher.run(back.request)).toEqual({ kind: "Kept", selection: playing });
    expect(back.counts).toEqual({ persist: 1, plan: 0, restore: 0 });

    slow.resolve(Result.succeed("session-22"));
    expect(await awayOutcome).toEqual({ kind: "Superseded" });
    expect(away.discarded).toEqual(["session-22"]);
  });

  test("a new quality always re-plans; leaving the player makes a switch in flight stale", async () => {
    const switcher = TrackSwitch.make();
    const quality = scripted(playing, {});
    expect(await switcher.run({ ...quality.request, replan: "Always" })).toMatchObject({
      kind: "Replanned",
      selection: playing,
    });

    const slow = Promise.withResolvers<Result.Result<string, Fail>>();
    const leaving = scripted(burn22, { plan: () => slow.promise });
    const outcome = switcher.run(leaving.request);
    await settle();
    switcher.supersede();
    slow.resolve(Result.succeed("session-22"));
    expect(await outcome).toEqual({ kind: "Superseded" });
    expect(leaving.discarded).toEqual(["session-22"]);
  });

  test("a delayed PUT for 22 never lands after the PUT for 23", async () => {
    const switcher = TrackSwitch.make();
    const part = fakePart();
    const outcome22 = switcher.run(part.request(burn22));
    await settle();
    const outcome23 = switcher.run(part.request(burn23));
    await settle();
    // 23's PUT is held until 22's settles, so the network cannot deliver it first.
    expect(part.requests).toEqual(["22"]);
    expect(part.land("23")).toBe(false);

    expect(part.land("22")).toBe(true);
    await settle();
    expect(part.requests).toEqual(["22", "23"]);
    expect(part.land("23")).toBe(true);

    expect(await outcome22).toEqual({ kind: "Superseded" });
    expect(await outcome23).toEqual({
      kind: "Replanned",
      selection: burn23,
      planned: "session-23",
    });
    expect(part.state.persisted).toBe("23");
    expect(part.state.overlapped).toBe(false);
  });

  test("a queued pick a newer pick superseded is skipped before it reaches PMS", async () => {
    const switcher = TrackSwitch.make();
    const part = fakePart();
    const outcome22 = switcher.run(part.request(burn22));
    await settle();
    const outcome23 = switcher.run(part.request(burn23));
    const outcome24 = switcher.run(part.request(pick(delivery("burn"), "24")));
    await settle();
    expect(part.requests).toEqual(["22"]);
    expect(part.land("22")).toBe(true);
    await settle();
    expect(part.requests).toEqual(["22", "24"]);
    expect(part.land("24")).toBe(true);

    expect(await outcome22).toEqual({ kind: "Superseded" });
    expect(await outcome23).toEqual({ kind: "Superseded" });
    expect(await outcome24).toMatchObject({ kind: "Replanned", planned: "session-24" });
    expect(part.state.persisted).toBe("24");
    expect(part.state.overlapped).toBe(false);
  });

  test("a failed re-plan after a saved pick restores the playing streams on PMS", async () => {
    const switcher = TrackSwitch.make();
    const part = fakePart();
    const outcome = switcher.run(
      part.request(burn22, () => Promise.resolve(Result.fail({ message: "transcoder busy" }))),
    );
    await settle();
    expect(part.land("22")).toBe(true);
    await settle();
    expect(part.requests).toEqual(["22", playing.subtitleId]);
    expect(part.land(playing.subtitleId)).toBe(true);

    expect(await outcome).toEqual({
      kind: "Failed",
      selection: playing,
      error: { message: "transcoder busy" },
    });
    expect(part.state.persisted).toBe(playing.subtitleId);
  });

  test("a failed restore is reported with the re-plan failure", async () => {
    const switcher = TrackSwitch.make();
    const failing = scripted(burn22, {
      plan: () => Promise.resolve(Result.fail({ message: "transcoder busy" })),
      restore: () => Promise.resolve(Result.fail({ message: "PUT failed" })),
    });
    expect(await switcher.run(failing.request)).toEqual({
      kind: "Failed",
      selection: playing,
      error: { message: "transcoder busy" },
      restoreError: { message: "PUT failed" },
    });
    expect(failing.counts).toEqual({ persist: 1, plan: 1, restore: 1 });
  });

  test("a superseded failed re-plan leaves PMS on the newer pick", async () => {
    const switcher = TrackSwitch.make();
    const slow = Promise.withResolvers<Result.Result<string, Fail>>();
    const older = scripted(burn22, { plan: () => slow.promise });
    const olderOutcome = switcher.run(older.request);
    await settle();
    const newer = scripted(burn23, {});
    expect((await switcher.run(newer.request)).kind).toBe("Replanned");

    slow.resolve(Result.fail({ message: "transcoder busy" }));
    expect(await olderOutcome).toEqual({ kind: "Superseded" });
    expect(older.counts.restore).toBe(0);
  });

  test("a delayed subtitle PUT never mixes into a later audio pick: Web and PMS agree", async () => {
    // (audio=2, sub=4) plays; the viewer picks sub=5, then audio=3 before PUT sub=5 lands.
    const initial = pick(delivery("burn"), "4", "2");
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);

    const sub5 = switcher
      .run(part.request(initial, { ...initial, subtitleId: "5" }))
      .then(web.show);
    await settle();
    // sub=5 is not applied yet, so the audio pick starts from what still plays: (2, 4).
    const audio3 = switcher.run(part.request(initial, { ...initial, audioId: "3" })).then(web.show);
    await settle();

    expect(part.land()).toBe(true);
    expect(part.state.saved).toEqual({ audioStreamID: 2, subtitleStreamID: 5 });
    await settle();
    expect(part.land()).toBe(true);

    expect(await sub5).toEqual({ kind: "Superseded" });
    expect(await audio3).toMatchObject({ kind: "Replanned", planned: "session-3-4" });
    // Each PUT names both axes, so the late sub=5 write cannot survive the audio=3 write.
    expect(part.requests).toEqual([
      { audioStreamID: 2, subtitleStreamID: 5 },
      { audioStreamID: 3, subtitleStreamID: 4 },
    ]);
    expect(web.shown.selection).toMatchObject({ audioId: "3", subtitleId: "4" });
    expect(part.state.saved).toEqual({ audioStreamID: 3, subtitleStreamID: 4 });
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
  });

  test("a quality change waits for an in-flight track PUT and re-saves what plays", async () => {
    const initial = pick(delivery("burn"), "4", "2");
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);

    const sub5 = switcher
      .run(part.request(initial, { ...initial, subtitleId: "5" }))
      .then(web.show);
    await settle();
    const quality = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    // No transcode starts while PUT sub=5 is on the wire.
    expect(part.state.plans).toBe(0);
    expect(part.requests).toHaveLength(1);

    expect(part.land()).toBe(true);
    await settle();
    // The quality switch first puts back the pair that plays, then plans.
    expect(part.state.plans).toBe(0);
    expect(part.land()).toBe(true);

    expect(await sub5).toEqual({ kind: "Superseded" });
    expect(await quality).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.state.plans).toBe(1);
    expect(part.requests).toEqual([
      { audioStreamID: 2, subtitleStreamID: 5 },
      { audioStreamID: 2, subtitleStreamID: 4 },
    ]);
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
  });

  test("a failed save after a superseded save landed restores the playing pair on PMS", async () => {
    const { initial, part, web, sub5, audio3 } = await supersededSaveThenFailedSave();
    expect(part.land()).toBe(true);

    expect(await sub5).toEqual({ kind: "Superseded" });
    expect(await audio3).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "PUT audio=3 failed" },
    });
    expect(web.shown.selection).toEqual(initial);
    expect(part.state.saved).toEqual({ audioStreamID: 2, subtitleStreamID: 4 });
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
    expect(part.state.plans).toBe(0);
  });

  test("a failed restore after a failed save is reported with the save failure", async () => {
    const { initial, part, web, audio3 } = await supersededSaveThenFailedSave();
    expect(part.fail("PUT restore failed")).toBe(true);

    expect(await audio3).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "PUT audio=3 failed" },
      restoreError: { message: "PUT restore failed" },
    });
    expect(web.shown.selection).toEqual(initial);
    expect(part.state.saved).toEqual({ audioStreamID: 2, subtitleStreamID: 5 });
  });

  test("a failed save with no superseded save landed sends no restore", async () => {
    const initial = pick(delivery("burn"), "4", "2");
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const applied = switcher.run(part.request(initial, { ...initial, subtitleId: "5" }));
    await settle();
    expect(part.land()).toBe(true);
    expect(await applied).toMatchObject({ kind: "Replanned", planned: "session-2-5" });

    const next = { ...initial, subtitleId: "5" };
    const failing = switcher.run(part.request(next, { ...next, audioId: "3" }));
    await settle();
    expect(part.fail("PUT audio=3 failed")).toBe(true);
    expect(await failing).toMatchObject({ kind: "Failed", selection: next });
    expect(part.requests).toHaveLength(2);
    expect(part.state.saved).toEqual(TrackSelection.streams(next));
  });

  test("a pick superseded while planning, then a failed save, restores the playing pair", async () => {
    // (audio=2, sub=4) plays; Subtitles Off saves (2, 0) and starts planning.
    const initial = pick(delivery("burn"), "4", "2");
    const off = pick(delivery("off"), "off", "2");
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);
    const planning = Promise.withResolvers<Result.Result<string, Fail>>();

    const subtitlesOff = switcher
      .run(part.request(initial, off, "IfChanged", () => planning.promise))
      .then(web.show);
    await settle();
    expect(part.land()).toBe(true);
    await settle();
    expect(part.state.plans).toBe(1);
    expect(switcher.persisted()).toEqual({ audioStreamID: 2, subtitleStreamID: 0 });

    // Audio 3 supersedes Off mid-plan, starting from what still plays, and its save fails.
    const audio3 = switcher.run(part.request(initial, { ...initial, audioId: "3" })).then(web.show);
    await settle();
    expect(part.fail("PUT audio=3 failed")).toBe(true);
    await settle();
    expect(part.requests).toEqual([
      { audioStreamID: 2, subtitleStreamID: 0 },
      { audioStreamID: 3, subtitleStreamID: 4 },
      { audioStreamID: 2, subtitleStreamID: 4 },
    ]);
    expect(part.land()).toBe(true);
    expect(await audio3).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "PUT audio=3 failed" },
    });

    planning.resolve(Result.succeed("session-off"));
    expect(await subtitlesOff).toEqual({ kind: "Superseded" });
    expect(part.state.discarded).toEqual(["session-off"]);
    expect(switcher.persisted()).toEqual({ audioStreamID: 2, subtitleStreamID: 4 });
    expect(web.shown.selection).toEqual(initial);
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
    expect(part.state.plans).toBe(1);
  });

  test("a quality change on a part in sync sends no PUT", async () => {
    const initial = pick(delivery("burn"), "4", "2");
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    expect(await switcher.run(part.request(initial, initial, "Always"))).toMatchObject({
      kind: "Replanned",
      selection: initial,
    });
    expect(part.requests).toEqual([]);
    expect(part.state.plans).toBe(1);
  });

  test("a quality change puts back the playing pair a failed restore left, then plans", async () => {
    const { initial, switcher, part, web, audio3 } = await supersededSaveThenFailedSave();
    expect(part.fail("PUT restore failed")).toBe(true);
    expect(await audio3).toMatchObject({
      kind: "Failed",
      restoreError: { message: "PUT restore failed" },
    });
    expect(switcher.persisted()).toEqual({ audioStreamID: 2, subtitleStreamID: 5 });

    const quality = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    // No transcode starts until PMS holds what plays again.
    expect(part.state.plans).toBe(0);
    expect(part.requests).toHaveLength(4);
    expect(part.requests[3]).toEqual({ audioStreamID: 2, subtitleStreamID: 4 });
    expect(part.land()).toBe(true);
    expect(await quality).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.state.plans).toBe(1);
    expect(switcher.persisted()).toEqual({ audioStreamID: 2, subtitleStreamID: 4 });

    // Back in sync: the next quality change plans with no PUT.
    expect(await switcher.run(part.request(initial, initial, "Always"))).toMatchObject({
      kind: "Replanned",
    });
    expect(part.requests).toHaveLength(4);
    expect(part.state.plans).toBe(2);
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
  });

  test("a quality change whose reconciling PUT fails plans nothing and keeps playback", async () => {
    const { initial, switcher, part, web, audio3 } = await supersededSaveThenFailedSave();
    expect(part.fail("PUT restore failed")).toBe(true);
    await audio3;

    const quality = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    expect(part.fail("PUT reconcile failed")).toBe(true);
    expect(await quality).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "PUT reconcile failed" },
    });
    // The failed PUT is not repeated at once, and no transcode was planned.
    expect(part.requests).toHaveLength(4);
    expect(part.state.plans).toBe(0);
    expect(web.shown.selection).toEqual(initial);
    expect(switcher.persisted()).toEqual({ audioStreamID: 2, subtitleStreamID: 5 });
  });

  test("reset scopes the persisted pair to one item: a late write never restores on the next", async () => {
    const initial = pick(delivery("burn"), "4", "2");
    const switcher = TrackSwitch.make();
    const itemA = fakePairPart(initial);
    const itemB = fakePairPart(initial);

    const sub5 = switcher.run(itemA.request(initial, { ...initial, subtitleId: "5" }));
    await settle();
    switcher.reset();
    expect(itemA.land()).toBe(true);
    expect(await sub5).toEqual({ kind: "Superseded" });
    expect(switcher.persisted()).toBeNull();

    // Item B: a quality change finds nothing to put back, and a failed save sends no restore.
    expect(await switcher.run(itemB.request(initial, initial, "Always"))).toMatchObject({
      kind: "Replanned",
    });
    const failing = switcher.run(itemB.request(initial, { ...initial, audioId: "3" }));
    await settle();
    expect(itemB.fail("PUT audio=3 failed")).toBe(true);
    expect(await failing).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "PUT audio=3 failed" },
    });
    expect(itemA.requests).toEqual([{ audioStreamID: 2, subtitleStreamID: 5 }]);
    expect(itemB.requests).toEqual([{ audioStreamID: 3, subtitleStreamID: 4 }]);
    expect(switcher.persisted()).toBeNull();
  });

  test("a save PMS applied but whose reply dropped is put back before the next quality plan", async () => {
    // Audio 11 plays; PUT audio=12 lands on PMS, then the connection drops before the reply.
    const initial = pick(delivery("off"), "off", "11");
    const audio12 = { ...initial, audioId: "12" };
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);

    const switched = switcher.run(part.request(initial, audio12)).then(web.show);
    await settle();
    part.state.saved = TrackSelection.streams(audio12);
    expect(part.fail("connection reset")).toBe(true);
    expect(await switched).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "connection reset" },
    });
    // No PUT is repeated inside the failed switch.
    expect(part.requests).toEqual([{ audioStreamID: 12, subtitleStreamID: 0 }]);
    expect(web.shown.selection).toEqual(initial);
    expect(switcher.server()).toEqual({ kind: "Unknown" });

    // Reconnected: 720p first puts back audio 11, then plans.
    const q720 = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    expect(part.state.plans).toBe(0);
    expect(part.requests).toEqual([
      { audioStreamID: 12, subtitleStreamID: 0 },
      { audioStreamID: 11, subtitleStreamID: 0 },
    ]);
    expect(part.land()).toBe(true);
    expect(await q720).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.state.plans).toBe(1);
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
    expect(switcher.server()).toEqual({ kind: "Confirmed", streams: part.state.saved });

    // In sync again: 480p plans with no PUT.
    expect(await switcher.run(part.request(initial, initial, "Always"))).toMatchObject({
      kind: "Replanned",
    });
    expect(part.requests).toHaveLength(2);
    expect(part.state.plans).toBe(2);
  });

  test("a quality change still offline after a dropped save plans nothing; a retry reconciles", async () => {
    const initial = pick(delivery("off"), "off", "11");
    const audio12 = { ...initial, audioId: "12" };
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);

    const switched = switcher.run(part.request(initial, audio12)).then(web.show);
    await settle();
    part.state.saved = TrackSelection.streams(audio12);
    expect(part.fail("connection reset")).toBe(true);
    expect(await switched).toMatchObject({ kind: "Failed", selection: initial });

    // Still offline: the reconciling PUT fails, so 720p plans nothing.
    const offline = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    expect(part.fail("network unreachable")).toBe(true);
    expect(await offline).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "network unreachable" },
    });
    expect(part.state.plans).toBe(0);
    expect(part.requests).toHaveLength(2);
    expect(web.shown.selection).toEqual(initial);
    expect(switcher.server()).toEqual({ kind: "Unknown" });

    // Reconnected: the retry puts back audio 11, then plans.
    const retry = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    expect(part.state.plans).toBe(0);
    expect(part.requests).toHaveLength(3);
    expect(part.requests[2]).toEqual({ audioStreamID: 11, subtitleStreamID: 0 });
    expect(part.land()).toBe(true);
    expect(await retry).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.state.plans).toBe(1);
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
  });

  test("unflagged audio plays the first track, so a dropped save is put back to it", async () => {
    // Audio [5, 7] with neither selected nor default: PMS plays 5, and Web shows it as current.
    const item: MediaItem = {
      ...movie,
      Media: [
        {
          container: "mkv",
          Part: [
            {
              id: 77,
              key: "/library/parts/77/file.mkv",
              Stream: [
                { id: 5, streamType: 2 },
                { id: 7, streamType: 2 },
              ],
            },
          ],
        },
      ],
    };
    const initial = pick(delivery("off"), "off", String(Streams.currentAudio(item)?.id ?? ""));
    expect(initial.audioId).toBe("5");
    const audio7 = { ...initial, audioId: "7" };
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const web = webPicker(initial);

    // PUT audio=7 lands on PMS, then the reply drops.
    const switched = switcher.run(part.request(initial, audio7)).then(web.show);
    await settle();
    part.state.saved = TrackSelection.streams(audio7);
    expect(part.fail("connection reset")).toBe(true);
    expect(await switched).toMatchObject({ kind: "Failed", selection: initial });

    // A quality change puts audio 5 back before it plans.
    const quality = switcher.run(part.request(initial, initial, "Always")).then(web.show);
    await settle();
    expect(part.state.plans).toBe(0);
    expect(part.land()).toBe(true);
    expect(await quality).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.requests).toEqual([
      { audioStreamID: 7, subtitleStreamID: 0 },
      { audioStreamID: 5, subtitleStreamID: 0 },
    ]);
    expect(part.state.saved).toEqual({ audioStreamID: 5, subtitleStreamID: 0 });
    expect(web.shown.selection.audioId).toBe("5");
    expect(switcher.server()).toEqual({ kind: "Confirmed", streams: part.state.saved });
  });

  test("a re-plan with nothing to save still waits for an earlier write to land", async () => {
    const switcher = TrackSwitch.make();
    const part = fakePart();
    const outcome22 = switcher.run(part.request(burn22));
    await settle();
    let plans = 0;
    const quality = switcher.run<string, Fail>({
      from: playing,
      to: playing,
      replan: "Always",
      plan: () => {
        plans++;
        return Promise.resolve(Result.succeed("session-quality"));
      },
      discard: () => {},
    });
    await settle();
    expect(plans).toBe(0);

    expect(part.land("22")).toBe(true);
    expect(await outcome22).toEqual({ kind: "Superseded" });
    expect(await quality).toMatchObject({ kind: "Replanned", planned: "session-quality" });
    expect(plans).toBe(1);
  });
});

/**
 * Audio 5 plays on transcode `s-1`; PUT audio=7 lands on PMS but its reply drops. Watch wires
 * a bfcache restore to the switcher exactly like this: a switch to what plays that always
 * re-plans (`switchTo(playing, prefs, "PageRestore")`).
 */
async function droppedSaveThenHidden() {
  const initial = pick(delivery("off"), "off", "5");
  const switcher = TrackSwitch.make();
  const part = fakePairPart(initial);
  const web = webPicker(initial);
  const { stops, sessions } = recorder();
  const page = fakeWindow();
  const restores: Promise<Awaited<ReturnType<TrackSwitch["run"]>>>[] = [];
  TranscodeSessions.onPageExit(page, sessions, () => {
    restores.push(switcher.run(part.request(initial, initial, "Always")).then(web.show));
  });
  sessions.attach(video("s-1"));

  const audio7 = switcher.run(part.request(initial, { ...initial, audioId: "7" })).then(web.show);
  await settle();
  part.state.saved = { audioStreamID: 7, subtitleStreamID: 0 };
  expect(part.fail("connection reset")).toBe(true);
  expect(await audio7).toMatchObject({ kind: "Failed", selection: initial });
  expect(switcher.server()).toEqual({ kind: "Unknown" });

  page.fire("pagehide");
  expect(stops).toEqual([{ session: video("s-1"), keepalive: true }]);
  page.fire("pageshow", true);
  expect(restores).toHaveLength(1);
  await settle();
  return { initial, switcher, part, web, restores };
}

describe("transcode session lifetime", () => {
  test("pagehide stops the active session with a keepalive request, auth in the query", () => {
    const { stops, sessions, flush } = recorder();
    const page = fakeWindow();
    let restored = 0;
    const unsubscribe = TranscodeSessions.onPageExit(page, sessions, () => restored++);
    sessions.attach(video("s-1"));
    page.fire("pagehide");
    page.fire("pagehide");
    expect(stops).toEqual([{ session: video("s-1"), keepalive: true }]);

    // Restored from the back/forward cache: the stopped session is re-planned, not resumed.
    page.fire("pageshow", true);
    expect(restored).toBe(1);
    sessions.detach(video("s-1"));
    sessions.attach(video("s-2"));
    flush();
    expect(stops).toEqual([{ session: video("s-1"), keepalive: true }]);
    unsubscribe();

    const calls = stubFetch();
    void Playback.stopTranscode(server, identity, video("s-1"), { keepalive: true });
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

  test("a bfcache restore after a dropped save puts the playing audio back before re-planning", async () => {
    const { initial, switcher, part, web, restores } = await droppedSaveThenHidden();
    // PMS is asked for audio 5 again, and no replacement transcode is planned until it lands.
    expect(part.requests).toEqual([
      { audioStreamID: 7, subtitleStreamID: 0 },
      { audioStreamID: 5, subtitleStreamID: 0 },
    ]);
    expect(part.state.plans).toBe(0);
    expect(part.land()).toBe(true);
    expect(await restores[0]).toMatchObject({ kind: "Replanned", selection: initial });
    expect(part.state.plans).toBe(1);
    expect(part.state.saved).toEqual({ audioStreamID: 5, subtitleStreamID: 0 });
    expect(part.state.saved).toEqual(TrackSelection.streams(web.shown.selection));
    expect(switcher.server()).toEqual({ kind: "Confirmed", streams: part.state.saved });
  });

  test("a bfcache restore whose reconciling PUT fails plans no mismatched transcode", async () => {
    const { initial, part, restores } = await droppedSaveThenHidden();
    expect(part.fail("network unreachable")).toBe(true);
    expect(await restores[0]).toEqual({
      kind: "Failed",
      selection: initial,
      error: { message: "network unreachable" },
    });
    expect(part.state.plans).toBe(0);
    expect(part.requests).toHaveLength(2);
    expect(part.state.saved).toEqual({ audioStreamID: 7, subtitleStreamID: 0 });
  });

  test("a bfcache restore of a part in sync re-plans with no PUT", async () => {
    const initial = pick(delivery("off"), "off", "5");
    const page = fakeWindow();
    const { sessions } = recorder();
    const switcher = TrackSwitch.make();
    const part = fakePairPart(initial);
    const restores: Promise<Awaited<ReturnType<TrackSwitch["run"]>>>[] = [];
    let plays = initial;
    TranscodeSessions.onPageExit(page, sessions, () => {
      restores.push(switcher.run(part.request(plays, plays, "Always")));
    });

    // Never switched (server state unset): restore plans with no PUT.
    sessions.attach(video("s-1"));
    page.fire("pagehide");
    page.fire("pageshow", true);
    expect(await restores[0]).toMatchObject({ kind: "Replanned", selection: initial });

    // Confirmed on what plays after a switch that landed: restore again sends no PUT.
    const audio7 = { ...initial, audioId: "7" };
    const switched = switcher.run(part.request(initial, audio7));
    await settle();
    expect(part.land()).toBe(true);
    expect(await switched).toMatchObject({ kind: "Replanned", selection: audio7 });
    expect(switcher.server()).toEqual({
      kind: "Confirmed",
      streams: TrackSelection.streams(audio7),
    });
    plays = audio7;
    sessions.attach(video("s-2"));
    page.fire("pagehide");
    page.fire("pageshow", true);
    expect(restores).toHaveLength(2);
    expect(await restores[1]).toMatchObject({ kind: "Replanned", selection: audio7 });
    expect(part.requests).toEqual([{ audioStreamID: 7, subtitleStreamID: 0 }]);
    expect(part.state.plans).toBe(3);
  });

  test("closing the player stops its session; a StrictMode remount of the same session does not", () => {
    const { stops, sessions, flush } = recorder();
    sessions.attach(video("s-1"));
    sessions.detach(video("s-1"));
    sessions.attach(video("s-1"));
    flush();
    expect(stops).toEqual([]);
    sessions.detach(video("s-1"));
    flush();
    expect(stops).toEqual([{ session: video("s-1"), keepalive: false }]);
  });
});

/** Whether the transcoder copies the audio as is (`directStreamAudio`). */
const audioCopy = (intent: PlaybackIntent) => {
  if (intent.kind !== "Hls") throw new Error(`expected HLS, got ${intent.kind}`);
  return new URL(intent.url).searchParams.get("directStreamAudio");
};
/** Each stream's ID with its `selected` flag. */
const flags = (item: MediaItem) => Streams.all(item).map((s) => [s.id, s.selected]);

describe("planning after a track switch", () => {
  /** H.264 MP4 with AAC 5 (selected) then DTS 7, as the server reports it on load. */
  const dual: MediaItem = {
    ratingKey: "9",
    key: "/library/metadata/9",
    type: "movie",
    title: "Film",
    duration: 6_000_000,
    Media: [
      {
        container: "mp4",
        videoCodec: "h264",
        audioCodec: "aac",
        Part: [
          {
            id: 90,
            key: "/library/parts/9/file.mp4",
            container: "mp4",
            Stream: [
              { id: 1, streamType: 1, codec: "h264" },
              { id: 5, streamType: 2, codec: "aac", selected: true },
              { id: 7, streamType: 2, codec: "dts", selected: false },
            ],
          },
        ],
      },
    ],
  };
  /** A browser that decodes H.264 and AAC; DTS is unmapped, so it is never copied. */
  const capable = {
    decodingInfo: () => Promise.resolve({ supported: true, smooth: true }),
    canPlayNativeHls: false,
    mseSupported: true,
    hdrScreen: true,
  };
  const p720 = Quality.presets.find((q) => Quality.id(q) === "720p");
  type Prefs = { readonly quality: Quality; readonly tracks: TrackDelivery };

  /**
   * One switch as `Watch` runs it: project `to` onto the playing item, save the pair, plan from
   * the projection, and keep the projection as the item for the next switch.
   */
  const switchTo = async (
    switcher: TrackSwitch,
    item: MediaItem,
    from: TrackSelection,
    to: TrackSelection,
    prefs: Prefs,
    replan: "IfChanged" | "Always",
  ) => {
    const next = Streams.withSelection(item, { audioId: to.audioId, subtitleId: to.subtitleId });
    const outcome = await switcher.run<PlaybackIntent, Fail>({
      from,
      to,
      replan,
      persist: () => Promise.resolve(Result.void),
      plan: () =>
        Effect.runPromise(
          Effect.result(
            planPlayback(ctx, server, next, capable, {
              offsetSeconds: 0,
              viewport: { width: 1920, height: 1080 },
              quality: prefs.quality,
              tracks: prefs.tracks,
            }),
          ),
        ),
      discard: () => {},
    });
    if (outcome.kind !== "Replanned") throw new Error(`expected Replanned, got ${outcome.kind}`);
    return { item: next, intent: outcome.planned };
  };

  test("withSelection flags exactly the picked audio and subtitle, leaving the rest", () => {
    const withSubs: MediaItem = {
      ...dual,
      Media: [
        {
          container: "mp4",
          Part: [
            {
              key: "/p.mp4",
              Stream: [
                { id: 1, streamType: 1, selected: true },
                { id: 5, streamType: 2, selected: true },
                { id: 7, streamType: 2 },
                { id: 30, streamType: 3, selected: true },
                { id: 31, streamType: 3 },
              ],
            },
          ],
        },
      ],
    };
    expect(flags(Streams.withSelection(withSubs, { audioId: "7", subtitleId: "31" }))).toEqual([
      [1, true],
      [5, false],
      [7, true],
      [30, false],
      [31, true],
    ]);
    expect(flags(Streams.withSelection(withSubs, { audioId: "5", subtitleId: "off" }))).toEqual([
      [1, true],
      [5, true],
      [7, false],
      [30, false],
      [31, false],
    ]);
    // The input is never mutated.
    expect(flags(withSubs)).toEqual([
      [1, true],
      [5, true],
      [7, undefined],
      [30, true],
      [31, undefined],
    ]);
  });

  test("DTS picked over a selected AAC converts its audio on every later plan; AAC back copies", async () => {
    if (!p720) throw new Error("720p preset");
    const switcher = TrackSwitch.make();
    const off = delivery("off");
    const original: Prefs = { quality: Quality.original, tracks: off };
    const aac: TrackSelection = {
      delivery: { kind: "ServerDefault" },
      audioId: "5",
      subtitleId: "off",
    };
    const dts: TrackSelection = { delivery: off, audioId: "7", subtitleId: "off" };

    // Audio pick: the stale item still flags AAC 5, but the plan must see DTS 7.
    const picked = await switchTo(switcher, dual, aac, dts, original, "IfChanged");
    expect(Streams.currentAudio(picked.item)?.id).toBe(7);
    expect(audioCopy(picked.intent)).toBe("0");

    // A later quality change and a page restore plan from the item the pick left.
    const capped = await switchTo(
      switcher,
      picked.item,
      dts,
      dts,
      { ...original, quality: p720 },
      "Always",
    );
    expect(audioCopy(capped.intent)).toBe("0");
    const restored = await switchTo(switcher, capped.item, dts, dts, original, "Always");
    expect(audioCopy(restored.intent)).toBe("0");

    // Back to AAC 5 (no burned subtitles): the file's first track again, so Original direct
    // plays and a 720p cap copies the audio.
    const back = await switchTo(
      switcher,
      restored.item,
      dts,
      aac,
      { quality: Quality.original, tracks: { kind: "ServerDefault" } },
      "IfChanged",
    );
    expect(Streams.currentAudio(back.item)?.id).toBe(5);
    expect(back.intent.kind).toBe("Direct");
    const backCapped = await switchTo(
      switcher,
      back.item,
      aac,
      aac,
      { quality: p720, tracks: { kind: "ServerDefault" } },
      "Always",
    );
    expect(audioCopy(backCapped.intent)).toBe("1");
    // Picked through the Audio menu (subtitles off, transcoded), AAC 5 is copied as is too.
    const menu = await switchTo(
      switcher,
      backCapped.item,
      aac,
      { ...aac, delivery: off },
      original,
      "IfChanged",
    );
    expect(audioCopy(menu.intent)).toBe("1");
  });
});
