import { describe, expect, test } from "bun:test";
import { type ProgressAction, type ProgressEvent, Progress, type ProgressState } from "./progress";

const duration = 100_000;
const tick = (
  timeMs: number,
  nowMs: number,
  state: "playing" | "paused" = "playing",
): ProgressEvent => ({ kind: "Tick", state, timeMs, durationMs: duration, nowMs });

/** Feed events in order and collect every action. */
function play(events: readonly ProgressEvent[]) {
  let state: ProgressState = Progress.initial;
  const actions: ProgressAction[][] = [];
  for (const event of events) {
    const step = Progress.step(state, event);
    state = step.next;
    actions.push([...step.actions]);
  }
  return { state, actions };
}

describe("Progress", () => {
  test("reports on the first tick, then every 10 seconds while playing", () => {
    const { actions } = play([
      tick(0, 0),
      tick(4_000, 4_000),
      tick(9_999, 9_999),
      tick(10_000, 10_000),
    ]);
    expect(actions.map((a) => a.length)).toEqual([1, 0, 0, 1]);
    expect(actions[0]).toEqual([
      { kind: "Timeline", state: "playing", timeMs: 0, durationMs: duration },
    ]);
  });

  test("pause, resume and seeks report immediately", () => {
    const { actions } = play([
      tick(0, 0),
      tick(1_000, 1_000, "paused"),
      tick(1_000, 2_000, "playing"),
      { kind: "Seeked", state: "playing", timeMs: 40_000, durationMs: duration, nowMs: 2_500 },
    ]);
    expect(
      actions.flat().map((a) => (a.kind === "Timeline" ? `${a.state}@${a.timeMs}` : a.kind)),
    ).toEqual(["playing@0", "paused@1000", "playing@1000", "playing@40000"]);
  });

  test("scrobbles exactly once at 90%", () => {
    const { actions, state } = play([tick(89_000, 0), tick(90_000, 1_000), tick(95_000, 20_000)]);
    expect(actions.map((a) => a.filter((x) => x.kind === "Scrobble").length)).toEqual([0, 1, 0]);
    expect(state.kind === "Reporting" && state.scrobbled).toBe(true);
  });

  test("stopping reports the last position once; nothing after", () => {
    const { actions, state } = play([
      tick(30_000, 0),
      { kind: "Stopped", nowMs: 1_000 },
      { kind: "Stopped", nowMs: 2_000 },
      tick(31_000, 3_000),
    ]);
    expect(actions).toEqual([
      [{ kind: "Timeline", state: "playing", timeMs: 30_000, durationMs: duration }],
      [{ kind: "Timeline", state: "stopped", timeMs: 30_000, durationMs: duration }],
      [],
      [],
    ]);
    expect(state.kind).toBe("Stopped");
  });

  test("stopping before anything played sends nothing and keeps reporting possible", () => {
    const { actions, state } = play([{ kind: "Stopped", nowMs: 0 }, tick(0, 1)]);
    expect(actions.map((a) => a.length)).toEqual([0, 1]);
    expect(state.kind).toBe("Reporting");
  });
});
