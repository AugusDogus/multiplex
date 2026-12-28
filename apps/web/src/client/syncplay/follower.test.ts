import { afterEach, beforeEach, expect, jest, test } from "bun:test";
import { Arbiter, type ArbiterState } from "./arbiter";
import { Follower } from "./follower";
import { BufferReadiness } from "./readiness";

beforeEach(() => jest.useFakeTimers({ now: 1_000_000 }));
afterEach(() => jest.useRealTimers());

/**
 * A player in a room, where a jump out of the buffer takes the next of `loadMs`, over and over, and
 * the buffer then fills `fill` times as fast as it plays.
 */
function seat(fill: number, ...loadMs: readonly number[]) {
  const stepMs = 10;
  const seen = { jumps: [] as number[], loads: 0, pauses: 0, heldMs: 0 };
  let at = 0;
  let paused = true;
  let landsIn: number | undefined;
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
      landsIn = inside ? 0 : (loadMs[seen.loads++ % loadMs.length] ?? 0);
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
      if (landsIn !== undefined && (landsIn -= stepMs) <= 0) {
        landsIn = undefined;
        if (buffer.to === 0) buffer = { from: at, to: at + 1 };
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
  // It aimed 2.5 seconds ahead after a load of 2, and needed only 1.2 of them.
  expect(heldMs).toBeWithin(1_250, 1_350);
  expect(Math.abs(player.aheadMs())).toBeLessThan(50);
  expect(player.el.playbackRate).toBe(1);
});

test("a player that knows how long a jump takes gets there with one", () => {
  const player = seat(1.5, 1_600, 1_900, 1_500, 1_950, 2_300);
  player.start();
  goTo(player, 2, 600_000);
  for (const [commandId, positionMs] of [
    [3, 1_200_000],
    [4, 300_000],
    [5, 2_400_000],
  ] as const) {
    expect(goTo(player, commandId, positionMs).jumps).toHaveLength(1);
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
