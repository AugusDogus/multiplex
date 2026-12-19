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

export type ProgressAction =
  | {
      readonly kind: "Timeline";
      readonly state: TimelineState;
      readonly timeMs: number;
      readonly durationMs: number;
    }
  | { readonly kind: "Scrobble" };

export type ProgressState =
  | { readonly kind: "Idle" }
  | {
      readonly kind: "Reporting";
      readonly state: Exclude<TimelineState, "stopped">;
      readonly timeMs: number;
      readonly durationMs: number;
      readonly reportedAtMs: number;
      readonly scrobbled: boolean;
    }
  | { readonly kind: "Stopped" };

const idle: ProgressState = { kind: "Idle" };

/**
 * Plex progress reporting as a pure step function: `/:/timeline` every `intervalMs` while
 * playing, immediately on pause/resume and seeks, `stopped` once on exit, and one scrobble
 * when playback crosses `scrobbleFraction`.
 */
export const Progress = {
  intervalMs: 10_000,
  scrobbleFraction: 0.9,
  initial: idle,

  step: (
    current: ProgressState,
    event: ProgressEvent,
  ): { readonly next: ProgressState; readonly actions: readonly ProgressAction[] } => {
    if (current.kind === "Stopped") return { next: current, actions: [] };
    if (event.kind === "Stopped") {
      // Nothing was reported, so there is no session to stop (also absorbs React dev remounts).
      if (current.kind === "Idle") return { next: current, actions: [] };
      return {
        next: { kind: "Stopped" },
        actions: [
          {
            kind: "Timeline",
            state: "stopped",
            timeMs: current.timeMs,
            durationMs: current.durationMs,
          },
        ],
      };
    }
    const due =
      current.kind === "Idle" ||
      event.kind === "Seeked" ||
      current.state !== event.state ||
      event.nowMs - current.reportedAtMs >= Progress.intervalMs;
    const alreadyScrobbled = current.kind === "Reporting" && current.scrobbled;
    const scrobble =
      !alreadyScrobbled &&
      event.durationMs > 0 &&
      event.timeMs / event.durationMs >= Progress.scrobbleFraction;
    const actions: ProgressAction[] = [
      ...(due
        ? [
            {
              kind: "Timeline" as const,
              state: event.state,
              timeMs: event.timeMs,
              durationMs: event.durationMs,
            },
          ]
        : []),
      ...(scrobble ? [{ kind: "Scrobble" as const }] : []),
    ];
    return {
      next: {
        kind: "Reporting",
        state: event.state,
        timeMs: event.timeMs,
        durationMs: event.durationMs,
        reportedAtMs: current.kind === "Reporting" && !due ? current.reportedAtMs : event.nowMs,
        scrobbled: alreadyScrobbled || scrobble,
      },
      actions,
    };
  },
} as const;
