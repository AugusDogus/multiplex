import type { TimelineState } from "./library";

/** What the player observed: a regular tick, a completed seek, or the viewer leaving. */
export type ProgressEvent =
  | {
      readonly kind: "Tick" | "Seeked";
      readonly state: Exclude<TimelineState, "stopped">;
      readonly timeMs: number;
      readonly durationMs: number;
      readonly nowMs: number;
    }
  | { readonly kind: "Stopped"; readonly nowMs: number };

/** One `/:/timeline` report. */
export type ProgressReport = {
  readonly state: TimelineState;
  readonly timeMs: number;
  readonly durationMs: number;
};

export type ProgressState =
  | { readonly kind: "Idle" }
  | {
      readonly kind: "Reporting";
      readonly state: Exclude<TimelineState, "stopped">;
      readonly timeMs: number;
      readonly durationMs: number;
      readonly reportedAtMs: number;
      /** Whether a report has gone out from past the start and short of the end. */
      readonly underway: boolean;
    }
  | { readonly kind: "Stopped" };

const idle: ProgressState = { kind: "Idle" };

/** How far in the first report from past the start is due; half of anything shorter than twice this. */
const beginsMs = 5_000;
/** Past this a server may count the view; songs count later still. */
const countsFrom = 0.9;
const isUnderway = (at: { readonly timeMs: number; readonly durationMs: number }) =>
  at.timeMs > 0 && at.timeMs < at.durationMs * countsFrom;

/** A stream can end a little before the length Plex lists; one that ends earlier than this broke off. */
const endFraction = 0.95;

/**
 * Plex progress reporting as a pure step function: `/:/timeline` every `intervalMs` while
 * playing, immediately on pause/resume and seeks, and `stopped` once on exit. The server counts
 * the view from these reports, at the point its owner chose, so marking the item watched as well
 * would count a second one. It counts a report from the end only after one from somewhere past the
 * start: the first of those goes out early, and before any jump to the end.
 */
export const Progress = {
  intervalMs: 10_000,
  initial: idle,

  /** Where the playhead is: at the very end once the stream has ended, however long Plex says it is. */
  position: (sample: {
    readonly ended: boolean;
    readonly timeMs: number;
    readonly durationMs: number;
  }) =>
    sample.ended && sample.timeMs >= sample.durationMs * endFraction
      ? sample.durationMs
      : sample.timeMs,

  step: (
    current: ProgressState,
    event: ProgressEvent,
  ): { readonly next: ProgressState; readonly reports: readonly ProgressReport[] } => {
    if (current.kind === "Stopped") return { next: current, reports: [] };
    if (event.kind === "Stopped") {
      // Nothing was reported, so there is no session to stop (also absorbs React dev remounts).
      if (current.kind === "Idle") return { next: current, reports: [] };
      return {
        next: { kind: "Stopped" },
        reports: [{ state: "stopped", timeMs: current.timeMs, durationMs: current.durationMs }],
      };
    }
    const due =
      current.kind === "Idle" ||
      event.kind === "Seeked" ||
      current.state !== event.state ||
      event.nowMs - current.reportedAtMs >= Progress.intervalMs;
    const underway = current.kind === "Reporting" && current.underway;
    const begins =
      !underway && isUnderway(event) && event.timeMs >= Math.min(beginsMs, event.durationMs / 2);
    // A jump to the end, before anything was reported on the way.
    const before =
      current.kind === "Reporting" &&
      !underway &&
      isUnderway(current) &&
      event.timeMs >= event.durationMs * countsFrom
        ? [{ state: current.state, timeMs: current.timeMs, durationMs: current.durationMs }]
        : [];
    const report = due || begins || before.length > 0;
    return {
      next: {
        kind: "Reporting",
        state: event.state,
        timeMs: event.timeMs,
        durationMs: event.durationMs,
        reportedAtMs: current.kind === "Reporting" && !report ? current.reportedAtMs : event.nowMs,
        underway: underway || before.length > 0 || (report && isUnderway(event)),
      },
      reports: report
        ? [...before, { state: event.state, timeMs: event.timeMs, durationMs: event.durationMs }]
        : [],
    };
  },
} as const;
