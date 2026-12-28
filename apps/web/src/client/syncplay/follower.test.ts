import { afterEach, beforeEach, expect, jest, test } from "bun:test";
import { Arbiter, type ArbiterState } from "./arbiter";
import { Follower } from "./follower";
import { BufferReadiness } from "./readiness";

beforeEach(() => jest.useFakeTimers({ now: 1_000_000 }));
afterEach(() => jest.useRealTimers());

/** What a jump to `seconds` takes once its data is there, with a keyframe every 10 seconds. */
const decodeMs = (timesAsFast: number) => (seconds: number) =>
  100 + ((seconds % 10) * 1_000) / timesAsFast;

/**
 * A player in a room, where the data of a jump out of the buffer takes the next of `loadMs`, over
 * and over, and the buffer then fills `fill` times as fast as it plays.
 */
function seat(fill: number, ...loadMs: readonly number[]) {
  return heavySeat(() => 0, fill, ...loadMs);
}

/** The same with a film whose every jump takes `decode` as well. */
function heavySeat(
  decode: (seconds: number) => number,
  fill: number,
  ...loadMs: readonly number[]
) {
  const stepMs = 10;
  const seen = { jumps: [] as number[], loads: 0, pauses: 0, heldMs: 0 };
  let at = 0;
  let paused = true;
  let landsIn: number | undefined;
  let dataIn = 0;
  let buffer = { from: 0, to: 30 };
  const el = {
    ended: false,
    duration: 7_200,
    playbackRate: 1,
    get seeking() {
      return landsIn !== undefined;
    },
    get readyState() {
      return landsIn === undefined ? 4 : 1;
    },
    get paused() {
      return paused;
    },
    buffered: { length: 1, start: () => buffer.from, end: () => buffer.to },
    get currentTime() {
      return at;
    },
    set currentTime(seconds: number) {
      const inside = buffer.from <= seconds && seconds < buffer.to;
      dataIn = inside ? 0 : (loadMs[seen.loads++ % loadMs.length] ?? 0);
      landsIn = dataIn + decode(seconds);
      if (!inside) buffer = { from: 0, to: 0 };
      seen.jumps.push(seconds);
      at = seconds;
      follower.seeking();
    },
    pause: () => {
      paused = true;
      seen.pauses += 1;
    },
    play: () => {
      paused = false;
      return Promise.resolve();
    },
  };
  const follower = Follower.make(
    () => el,
    () => undefined,
  );

  let room: ArbiterState = Arbiter.initial("me", Date.now());
  let seq = 0;
  /** What the room says now, as `useRoom` hands it on. */
  function hear(change: { commandId?: number; paused?: boolean; positionMs?: number } = {}) {
    const playerMs = BufferReadiness.measuredPositionMs(el);
    const step = Arbiter.step(room, {
      kind: "remote_state",
      nowMs: Date.now(),
      fromDeviceId: "host",
      commandId: room.commandId,
      paused: room.paused,
      positionMs: Arbiter.positionAt(room, Date.now()),
      ...change,
      ...(playerMs === undefined ? {} : { localPositionMs: playerMs }),
    });
    room = step.state;
    if (step.action.kind === "none") return;
    if (playerMs === undefined && step.action.kind !== "hard_seek") return;
    const { commandId, paused: isPaused, positionMs, lastUpdateMs: atMs } = room;
    seq += 1;
    follower.apply({ seq, commandId, paused: isPaused, positionMs, atMs, action: step.action });
  }
  /** Lets time pass, with a tick from the room every second. */
  function pass(ms: number) {
    for (let t = 0; t < ms; t += stepMs) {
      if (landsIn !== undefined) {
        landsIn -= stepMs;
        dataIn -= stepMs;
        if (dataIn <= 0 && buffer.to === 0) buffer = { from: at, to: at + 1 };
        if (landsIn <= 0) landsIn = undefined;
        follower.loaded();
      } else if (landsIn === undefined && !paused) {
        at += (stepMs / 1_000) * el.playbackRate;
        if (el.playbackRate === 0) seen.heldMs += stepMs;
        buffer.to += (stepMs / 1_000) * fill;
        if (t % 250 === 0) follower.loaded();
      }
      jest.advanceTimersByTime(stepMs);
      if (Date.now() % 1_000 === 0) hear();
    }
  }
  const aheadMs = () => Math.round(at * 1_000 - Arbiter.positionAt(room, Date.now()));
  const start = () => {
    hear({ commandId: 1, paused: false, positionMs: 0 });
    pass(500);
    seen.jumps = [];
    seen.loads = 0;
  };
  return { el, seen, hear, pass, aheadMs, start };
}

/** Another seat goes to `positionMs`, and the room plays on for a while. */
function goTo(player: ReturnType<typeof seat>, commandId: number, positionMs: number) {
  Object.assign(player.seen, { jumps: [], heldMs: 0 });
  player.hear({ commandId, positionMs });
  player.pass(12_000);
  return player.seen;
}

test("a player that lands late plays on until its buffer reaches the room", () => {
  const player = seat(3, 2_000);
  player.start();
  const { jumps, heldMs } = goTo(player, 2, 600_000);
  // The second jump was to what the buffer held by then.
  expect(jumps).toHaveLength(2);
  expect(player.seen.loads).toBe(1);
  expect(heldMs).toBe(0);
  expect(Math.abs(player.aheadMs())).toBeLessThan(50);
});

test("a buffer that fills too slowly is left behind for a jump ahead, and the picture waits", () => {
  const player = seat(1.1, 2_000, 1_200);
  player.start();
  const { jumps, heldMs } = goTo(player, 2, 600_000);
  expect(jumps).toHaveLength(2);
  expect(player.seen.loads).toBe(2);
  // It aimed 2 seconds ahead after a load of 2, and needed only 1.2 of them.
  expect(heldMs).toBeWithin(750, 850);
  expect(Math.abs(player.aheadMs())).toBeLessThan(50);
  expect(player.el.playbackRate).toBe(1);
});

test("a player that knows how long loading takes does it once", () => {
  const player = seat(1.5, 1_600, 1_900, 1_500, 1_950, 2_300);
  player.start();
  goTo(player, 2, 600_000);
  for (const [commandId, positionMs] of [
    [3, 1_200_000],
    [4, 300_000],
    [5, 2_400_000],
  ] as const) {
    player.seen.loads = 0;
    goTo(player, commandId, positionMs);
    // Landing a little short is put right from the buffer, which loads nothing.
    expect(player.seen.loads).toBe(1);
    expect(Math.abs(player.aheadMs())).toBeLessThan(400);
  }
});

test("a quick player is not aimed ahead, nor one that has the place buffered", () => {
  const quick = seat(3, 200);
  quick.start();
  expect(goTo(quick, 2, 1_200_000)).toMatchObject({ jumps: [1_200], heldMs: 0 });
  expect(goTo(quick, 3, 1_800_000)).toMatchObject({ jumps: [1_800], heldMs: 0 });

  const slow = seat(3, 2_000);
  slow.start();
  goTo(slow, 2, 600_000);
  expect(goTo(slow, 3, 605_000)).toMatchObject({ jumps: [605], heldMs: 0 });
});

test("a film that is slow to decode is aimed ahead inside the buffer too", () => {
  const player = heavySeat(decodeMs(3), 10, 100);
  player.start();
  player.pass(20_000);
  // The first lands seconds late without any network in the way, the next knows by how much.
  const first = goTo(player, 2, 608_000).jumps.length;
  expect(first).toBeLessThanOrEqual(3);
  let jumps = 0;
  for (let commandId = 3; commandId < 13; commandId++) {
    const at = Math.round(player.el.currentTime * 1_000);
    jumps += goTo(player, commandId, at + 7_000).jumps.length;
    expect(Math.abs(player.aheadMs())).toBeLessThan(50);
  }
  expect(jumps).toBeLessThanOrEqual(13);
  expect(player.seen.loads).toBeLessThanOrEqual(2);
});

test("a jump that landed behind is never followed by one that aims no further", () => {
  const player = heavySeat(decodeMs(2), 10, 100);
  player.start();
  player.pass(2_000);
  const { jumps } = goTo(player, 2, 609_000);
  const behindMs = decodeMs(2)(609);
  expect((jumps[1] ?? 0) * 1_000).toBeGreaterThan(609_000 + behindMs + behindMs);
});

test("going on after a pause decodes nothing again", () => {
  const player = heavySeat(decodeMs(2), 10, 100);
  player.start();
  player.pass(8_000);
  const positionMs = player.el.currentTime * 1_000;
  player.hear({ commandId: 2, paused: true, positionMs });
  player.pass(6_000);
  player.seen.jumps = [];
  player.hear({ commandId: 3, paused: false, positionMs });
  player.pass(3_000);
  expect(player.seen.jumps).toEqual([]);
  expect(Math.abs(player.aheadMs())).toBeLessThan(50);
});

/** One that landed ahead of the room, and waits for it. */
function held() {
  const player = seat(1.1, 3_000, 10);
  player.start();
  player.hear({ commandId: 2, positionMs: 600_000 });
  player.pass(5_500);
  expect(player.el.playbackRate).toBe(0);
  expect(player.el.paused).toBe(false);
  expect(player.seen.pauses).toBe(0);
  player.seen.jumps = [];
  return player;
}

test("holding is no pause, and whatever the room says next ends it", () => {
  const left = held();
  left.hear({ commandId: 3, positionMs: 30_000 });
  expect(left.el.playbackRate).toBe(1);
  expect(left.seen.jumps).toHaveLength(1);

  const paused = held();
  paused.hear({ commandId: 3, paused: true, positionMs: 601_000 });
  expect([paused.el.playbackRate, paused.el.paused]).toEqual([1, true]);
  paused.pass(3_000);
  expect(paused.el.currentTime).toBe(601);
});

test("without the room's link a seek of the viewer's stays where it is", () => {
  const player = seat(3, 2_000);
  player.start();
  player.pass(2_000);
  player.seen.jumps = [];
  player.el.currentTime = 3;
  // No tick comes in to say anything about it.
  player.pass(400);
  expect(player.seen).toMatchObject({ jumps: [3], heldMs: 0 });
});
