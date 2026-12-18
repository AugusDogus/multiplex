import { expect, test } from "bun:test";
import { simulate, suite, vectors, verify } from "./index";
import { apply, log } from "./model";

test("every conformance vector passes, and an incorrect expectation fails by ID", () => {
  expect(suite.syncplayVectors).toHaveLength(11);
  expect(verify()).toEqual({ total: vectors.length, passed: vectors.length, failures: [] });
  const [first, ...rest] = suite.syncplayVectors;
  const incorrectRate = { ...first, expect: { ...first.expect, playbackRate: 0.99 } };
  expect(verify({ ...suite, syncplayVectors: [incorrectRate, ...rest] }).failures).toEqual([
    first.id,
  ]);
  const changed = { ...first, expect: { ...first.expect, accepted: !first.expect.accepted } };
  expect(verify({ ...suite, syncplayVectors: [changed, ...rest] }).failures).toEqual([first.id]);
});

test("replayable concurrent seeks, reordered commits, handoff, failover and partition healing", () => {
  const runs = Array.from({ length: 128 }, (_, seed) => simulate(seed, suite));
  expect(runs.filter((r) => r.failures.length > 0)).toEqual([]);
  expect(runs.map((r) => simulate(r.seed, suite))).toEqual(runs);
  expect(new Set(runs.map((r) => r.winner))).toEqual(new Set(["a", "b"]));
  expect(new Set(runs.map((r) => r.electedAt))).toEqual(new Set([0, 8000, 16000]));
});

function correction(delta: number, paused = false) {
  return apply(
    {
      localDeviceId: "a",
      authority: "confirmed",
      commandId: 1,
      paused,
      positionMs: 1000,
      lastUpdateMs: 0,
    },
    {
      kind: "remote_state",
      fromDeviceId: "b",
      commandId: 2,
      paused,
      positionMs: (paused ? 1000 : 2000) + delta,
      nowMs: 1000,
    },
    suite.drift,
  );
}
test("drift boundaries include paused and negative drift after advancing playhead", () => {
  expect(correction(40).action).toBe("none");
  expect(correction(-41).action).toBe("soft_nudge");
  expect(correction(-400).state.playbackRate).toBe(0.97);
  expect(correction(400).state.playbackRate).toBe(1.03);
  expect(correction(-401).action).toBe("hard_seek");
  expect(correction(1, true).action).toBe("hard_seek");
});
test("a confirmed heartbeat projects the room at 1x unless a measurement is available", () => {
  const { state } = correction(-400);
  const tick = {
    kind: "remote_state",
    commandId: state.commandId,
    fromDeviceId: state.localDeviceId,
    paused: false,
    nowMs: state.lastUpdateMs + 5000,
    positionMs: state.positionMs + 5000,
  } as const;
  expect(apply(state, tick, suite.drift)).toMatchObject({
    accepted: true,
    action: "none",
    state: { authority: "confirmed", playbackRate: 1 },
  });
  expect(
    apply(state, { ...tick, localPositionMs: tick.positionMs + 200 }, suite.drift),
  ).toMatchObject({
    accepted: true,
    action: "soft_nudge",
    state: { playbackRate: 0.985 },
  });
});

const burst = (id: string, emoji: string) =>
  ({ kind: "reaction", id, userId: 1, emoji, sentAtMs: 1 }) as const;
test("bounded reactions deduplicate before eviction", () => {
  const events = [
    burst("1", "one"),
    burst("2", "two"),
    burst("2", "duplicate"),
    burst("3", "three"),
  ];
  expect([...log(events, 2).reactions.values()]).toEqual(["two", "three"]);
  expect(log(events, 0).reactions.size).toBe(0);
});
