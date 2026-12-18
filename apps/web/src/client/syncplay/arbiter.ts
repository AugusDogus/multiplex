/**
 * Pure SyncPlay arbitration, checked against `spec/conformance/syncplay.vectors.json`.
 *
 * The room's command counter is monotonic. A local command claims `commandId + 1`
 * and stays `Claimed` until the server echoes it back (confirm) or another peer's
 * command with the same or a higher id wins (we adopt theirs). Anything older is stale.
 */

export const Drift = {
  softThresholdMs: 40,
  hardSeekThresholdMs: 400,
  minRate: 0.97,
  maxRate: 1.03,
  /** Close a soft drift over this window, clamped to the rate bounds above. */
  correctionWindowMs: 2000,
} as const;

export type Authority = { readonly kind: "Confirmed" } | { readonly kind: "Claimed" };

export type ArbiterState = {
  readonly localDeviceId: string;
  readonly commandId: number;
  readonly paused: boolean;
  readonly positionMs: number;
  readonly lastUpdateMs: number;
  readonly authority: Authority;
};

export type ArbiterEvent =
  | {
      readonly kind: "remote_state";
      readonly nowMs: number;
      readonly fromDeviceId: string | null;
      readonly commandId: number;
      readonly paused: boolean;
      readonly positionMs: number;
      /** Measured player position. When present, same-id heartbeats correct real drift. */
      readonly localPositionMs?: number;
    }
  | { readonly kind: "local_seek"; readonly nowMs: number; readonly positionMs: number }
  | {
      readonly kind: "local_playstate";
      readonly nowMs: number;
      readonly paused: boolean;
      readonly positionMs: number;
    };

export type ArbiterAction =
  | { readonly kind: "none" }
  | { readonly kind: "soft_nudge"; readonly driftMs: number; readonly rate: number }
  | { readonly kind: "hard_seek"; readonly driftMs: number; readonly positionMs: number }
  | {
      readonly kind: "broadcast";
      readonly commandId: number;
      readonly paused: boolean;
      readonly positionMs: number;
    };

export type ArbiterStep = {
  readonly state: ArbiterState;
  /** Whether a remote command replaced local playback. */
  readonly accepted: boolean;
  readonly action: ArbiterAction;
};

const none: ArbiterAction = { kind: "none" };
const confirmed: Authority = { kind: "Confirmed" };

function clamp(n: number, min: number, max: number) {
  return Math.min(max, Math.max(min, n));
}

export const Arbiter = {
  initial: (localDeviceId: string, nowMs: number): ArbiterState => ({
    localDeviceId,
    commandId: 0,
    paused: true,
    positionMs: 0,
    lastUpdateMs: nowMs,
    authority: confirmed,
  }),

  /** Where the shared timeline says playback is now. */
  positionAt: (state: ArbiterState, nowMs: number) =>
    state.paused ? state.positionMs : state.positionMs + (nowMs - state.lastUpdateMs),

  /** Correction for a player at `localMs` that should be at `targetMs`. */
  correct: (targetMs: number, localMs: number, paused: boolean): ArbiterAction => {
    const driftMs = targetMs - localMs;
    const magnitude = Math.abs(driftMs);
    if (magnitude > Drift.hardSeekThresholdMs || (paused && magnitude >= Drift.softThresholdMs))
      return { kind: "hard_seek", driftMs, positionMs: targetMs };
    if (magnitude >= Drift.softThresholdMs)
      return {
        kind: "soft_nudge",
        driftMs,
        rate: clamp(1 + driftMs / Drift.correctionWindowMs, Drift.minRate, Drift.maxRate),
      };
    return none;
  },

  step: (state: ArbiterState, event: ArbiterEvent): ArbiterStep => {
    if (event.kind !== "remote_state") {
      const commandId = state.commandId + 1;
      const paused = event.kind === "local_playstate" ? event.paused : state.paused;
      return {
        state: {
          ...state,
          commandId,
          paused,
          positionMs: event.positionMs,
          lastUpdateMs: event.nowMs,
          authority: { kind: "Claimed" },
        },
        accepted: true,
        action: { kind: "broadcast", commandId, paused, positionMs: event.positionMs },
      };
    }
    const reject = { state, accepted: false, action: none };
    if (event.commandId < state.commandId) return reject;
    if (event.commandId === state.commandId) {
      const fromSelf = event.fromDeviceId === state.localDeviceId;
      if (state.authority.kind === "Claimed" && fromSelf)
        return { state: { ...state, authority: confirmed }, accepted: false, action: none };
      if (state.authority.kind === "Confirmed") {
        if (event.localPositionMs === undefined) return reject;
        // Heartbeat for the current command: re-anchor and correct measured drift only.
        return {
          state: { ...state, positionMs: event.positionMs, lastUpdateMs: event.nowMs },
          accepted: false,
          action: Arbiter.correct(event.positionMs, event.localPositionMs, state.paused),
        };
      }
      // Claimed, but another peer's command took this id first: theirs wins.
    }
    const localMs = event.localPositionMs ?? Arbiter.positionAt(state, event.nowMs);
    return {
      state: {
        ...state,
        commandId: event.commandId,
        paused: event.paused,
        positionMs: event.positionMs,
        lastUpdateMs: event.nowMs,
        authority: confirmed,
      },
      accepted: true,
      action: Arbiter.correct(event.positionMs, localMs, event.paused),
    };
  },
} as const;
