import { expect, test } from "bun:test";
import { simulate, simulateChaos, simulateTimeline, suite } from "./index";

test("timeline races preserve resume offsets, one completion and explicit resets", () => {
  const runs = Array.from({ length: 64 }, (_, seed) => simulateTimeline(seed));
  expect(runs.filter((run) => run.failures.length > 0)).toEqual([]);
  expect(runs.map(({ seed }) => simulateTimeline(seed))).toEqual(runs);
  expect(new Set(runs.map((run) => run.finisher))).toEqual(
    new Set(["web", "desktop", "apple", "console"]),
  );
});

test("four players recover from scrub loss and failover during a social flood", () => {
  const runs = Array.from({ length: 64 }, (_, seed) => simulateChaos(seed, suite));
  expect(runs.filter((run) => run.failures.length > 0)).toEqual([]);
  expect(runs.map(({ seed }) => simulateChaos(seed, suite))).toEqual(runs);
  expect(new Set(runs.map((run) => run.leader))).toEqual(new Set(["desktop", "apple"]));
});

test("a failover race reports a replayable seed through the SyncPlay entry point", () => {
  const simultaneous = { ...suite, rotation: { ...suite.rotation, createStaggerMs: 0 } };
  const run = simulateChaos(12, simultaneous);
  expect(run.failures).toContainEqual(expect.stringMatching(/seed 12 at \d+ms: failover/));
  expect(simulateChaos(run.seed, simultaneous)).toEqual(run);
  expect(simulate(run.seed, simultaneous).failures).toEqual(expect.arrayContaining(run.failures));
});
