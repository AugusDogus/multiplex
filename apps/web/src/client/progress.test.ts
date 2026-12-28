import { describe, expect, test } from "bun:test";
import { type ProgressEvent, Progress, type ProgressReport, type ProgressState } from "./progress";

const duration = 100_000;
const tick = (
  timeMs: number,
  nowMs: number,
  state: "playing" | "paused" = "playing",
): ProgressEvent => ({ kind: "Tick", state, timeMs, durationMs: duration, nowMs });

/** Feed events in order and collect every report. */
function play(events: readonly ProgressEvent[]) {
  let state: ProgressState = Progress.initial;
  const reports: ProgressReport[][] = [];
  for (const event of events) {
    const step = Progress.step(state, event);
    state = step.next;
    reports.push([...step.reports]);
  }
  return { state, reports };
}

describe("Progress", () => {
  test("reports on the first tick, then every 10 seconds while playing", () => {
    const { reports } = play([
      tick(0, 0),
      tick(4_000, 4_000),
      tick(9_999, 9_999),
      tick(10_000, 10_000),
    ]);
    expect(reports.map((a) => a.length)).toEqual([1, 0, 1, 0]);
    expect(reports[0]).toEqual([{ state: "playing", timeMs: 0, durationMs: duration }]);
  });

  test("pause, resume and seeks report immediately", () => {
    const { reports } = play([
      tick(0, 0),
      tick(1_000, 1_000, "paused"),
      tick(1_000, 2_000, "playing"),
      { kind: "Seeked", state: "playing", timeMs: 40_000, durationMs: duration, nowMs: 2_500 },
    ]);
    expect(reports.flat().map((r) => `${r.state}@${r.timeMs}`)).toEqual([
      "playing@0",
      "paused@1000",
      "playing@1000",
      "playing@40000",
    ]);
  });

  test("a stream that ends short of Plex's length is reported at the very end", () => {
    const at = (timeMs: number, ended: boolean) =>
      Progress.position({ ended, timeMs, durationMs: duration });
    expect(at(98_700, true)).toBe(duration);
    expect(at(98_700, false)).toBe(98_700);
    // One that broke off halfway was not watched to the end.
    expect(at(50_000, true)).toBe(50_000);
  });

  test("stopping reports the last position once; nothing after", () => {
    const { reports, state } = play([
      tick(30_000, 0),
      { kind: "Stopped", nowMs: 1_000 },
      { kind: "Stopped", nowMs: 2_000 },
      tick(31_000, 3_000),
    ]);
    expect(reports).toEqual([
      [{ state: "playing", timeMs: 30_000, durationMs: duration }],
      [{ state: "stopped", timeMs: 30_000, durationMs: duration }],
      [],
      [],
    ]);
    expect(state.kind).toBe("Stopped");
  });

  test("stopping before anything played sends nothing and keeps reporting possible", () => {
    const { reports, state } = play([{ kind: "Stopped", nowMs: 0 }, tick(0, 1)]);
    expect(reports.map((a) => a.length)).toEqual([0, 1]);
    expect(state.kind).toBe("Reporting");
  });
});
