import { expect, test } from "bun:test";
import { simulate, simulateChaos, simulateTimeline, suite } from "./index";
import { watchHistory } from "./timeline.tear";

test.each(["anonymous", "first"])(
  "late playing reports preserve completion for session %s",
  (name) => {
    const session = name === "anonymous" ? undefined : name;
    const history = watchHistory();
    const playing = { path: "/:/timeline", state: "playing", time: 89, duration: 100 } as const;
    history.deliver(1, playing, session);
    expect(history.metadata()).toEqual({ viewCount: 0, viewOffset: 89 });
    history.deliver(2, { ...playing, state: "stopped", time: 95 }, session);
    expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
    // A duplicate can arrive as a new send, past the transport's sequence filter.
    history.deliver(3, playing, session);
    expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
    history.deliver(4, { path: "/:/scrobble" });
    expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
  },
);

test("a scrobble arriving before the first timeline report counts once", () => {
  const history = watchHistory();
  history.deliver(undefined, { path: "/:/scrobble" }, "first");
  history.deliver(
    undefined,
    { path: "/:/timeline", state: "stopped", time: 95, duration: 100 },
    "first",
  );
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
});

test("an unseen session's late stop retires its delayed playing reports", () => {
  const history = watchHistory();
  const playing = { path: "/:/timeline", state: "playing", time: 94, duration: 100 } as const;
  history.deliver(1, { path: "/:/scrobble" }, "B");
  history.deliver(2, { ...playing, state: "stopped", time: 95 }, "A");
  history.deliver(1, playing, "A");
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
  history.deliver(3, playing, "A");
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
});

test("a paused replay updates progress only from a newer report", () => {
  const history = watchHistory();
  const paused = { path: "/:/timeline", state: "paused", time: 95, duration: 100 } as const;
  history.deliver(1, { path: "/:/scrobble" }, "B");
  history.deliver(2, paused, "A");
  history.deliver(1, { ...paused, state: "playing", time: 94 }, "A");
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
  history.deliver(3, { ...paused, time: 30 }, "A");
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 30 });
});

test("timeline replays require a fresh start or a new session", () => {
  const history = watchHistory();
  const playing = { path: "/:/timeline", state: "playing", time: 95, duration: 100 } as const;
  history.deliver(2, playing);
  history.deliver(1, { ...playing, time: 3 });
  history.deliver(3, { ...playing, time: 10 });
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 0 });
  history.deliver(4, { ...playing, time: 9 });
  history.deliver(2, playing);
  expect(history.metadata()).toEqual({ viewCount: 1, viewOffset: 9 });
  history.deliver(1, playing, "first");
  history.deliver(1, { ...playing, time: 89 }, "second");
  history.deliver(2, playing, "first");
  expect(history.metadata()).toEqual({ viewCount: 2, viewOffset: 89 });
});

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
