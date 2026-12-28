/**
 * Pure SyncPlay arbitration, checked against `spec/conformance/syncplay.vectors.json` (v2.1.0).
 *
 * The room's command counter is monotonic. A local command claims `commandId + 1` and stays
 * `Claimed` until the server echoes it back (confirm) or another peer's command with the same
 * or a higher id wins (we adopt theirs). A same-id frame while `Confirmed` is a heartbeat that
 * re-anchors the timeline and corrects measured drift. Anything older is stale.
 */

export const Drift = {
  softThresholdMs: 40,
  hardSeekThresholdMs: 400,
  minRate: 0.97,
  maxRate: 1.03,
  pausedSeekThresholdMs: 0,
} as const;

/**
 * How long a claim waits for its receipt before a tick wins. The real server answers within its
 * round trip; one that never will has dropped the claim, and the room is where the ticks say.
 */
export const claimWaitMs = 2_000;

/** Longest a soft nudge may hold a non-1.0x rate before the player returns to 1.0x. */
const maxNudgeMs = Drift.hardSeekThresholdMs / (Drift.maxRate - 1);

type Authority = { readonly kind: "Confirmed" } | { readonly kind: "Claimed" };

export type ArbiterState = {
  readonly localDeviceId: string;
  readonly commandId: number;
  readonly paused: boolean;
  readonly positionMs: number;
  readonly lastUpdateMs: number;
  readonly playbackRate: number;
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
      /** Measured player position. When absent, drift is measured against the projected timeline. */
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
  /** Whether a remote frame replaced the shared timeline. */
  readonly accepted: boolean;
  readonly action: ArbiterAction;
};

const none: ArbiterAction = { kind: "none" };
const confirmed: Authority = { kind: "Confirmed" };

function clamp(n: number, min: number, max: number) {
  return Math.min(max, Math.max(min, n));
}

const rateOf = (action: ArbiterAction) => (action.kind === "soft_nudge" ? action.rate : 1);

export const Arbiter = {
  initial: (localDeviceId: string, nowMs: number): ArbiterState => ({
    localDeviceId,
    commandId: 0,
    paused: true,
    positionMs: 0,
    lastUpdateMs: nowMs,
    playbackRate: 1,
    authority: confirmed,
  }),

  /** Where the shared timeline says playback is now. */
  positionAt: (state: ArbiterState, nowMs: number) =>
    state.paused ? state.positionMs : state.positionMs + Math.max(0, nowMs - state.lastUpdateMs),

  /** Correction for a player at `localMs` (currently `wasPaused`) that should be at `targetMs`. */
  correct: (
    targetMs: number,
    localMs: number,
    wasPaused: boolean,
    paused: boolean,
  ): ArbiterAction => {
    const driftMs = targetMs - localMs;
    const magnitude = Math.abs(driftMs);
    if (
      wasPaused !== paused ||
      (paused && magnitude > Drift.pausedSeekThresholdMs) ||
      magnitude > Drift.hardSeekThresholdMs
    )
      return { kind: "hard_seek", driftMs, positionMs: targetMs };
    if (paused || magnitude <= Drift.softThresholdMs) return none;
    return {
      kind: "soft_nudge",
      driftMs,
      rate: clamp(
        1 + (driftMs / Drift.hardSeekThresholdMs) * (Drift.maxRate - 1),
        Drift.minRate,
        Drift.maxRate,
      ),
    };
  },

  /**
   * The position to answer a server tick with. The server adds network delay to whatever it is told,
   * so echoing its own number back would run the room a little fast forever: a player following the
   * room answers with where it really is. One still loading or far off echoes instead, so it catches
   * up without dragging everyone else to it.
   */
  reportedPositionMs: (roomMs: number, paused: boolean, measuredMs: number | undefined) =>
    paused || measuredMs === undefined || Math.abs(measuredMs - roomMs) > Drift.hardSeekThresholdMs
      ? roomMs
      : measuredMs,

  /** The claim as it goes out once more: from where the timeline is by now, and waiting anew. */
  sentAgain: (state: ArbiterState, nowMs: number): ArbiterState => ({
    ...state,
    positionMs: Arbiter.positionAt(state, nowMs),
    lastUpdateMs: nowMs,
  }),

  /**
   * Whether a claim has waited long enough. Its counter stays used, so a late receipt for it can
   * never pass for the next claim's.
   */
  isUnanswered: (state: ArbiterState, nowMs: number) =>
    state.authority.kind === "Claimed" && nowMs - state.lastUpdateMs >= claimWaitMs,

  /** How long a soft nudge should hold its rate before returning to 1.0x, bounded. */
  nudgeDurationMs: (action: Extract<ArbiterAction, { kind: "soft_nudge" }>) => {
    const delta = Math.abs(action.rate - 1);
    return delta === 0 ? 0 : Math.min(maxNudgeMs, Math.abs(action.driftMs) / delta);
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
          playbackRate: 1,
          authority: { kind: "Claimed" },
        },
        accepted: true,
        action: { kind: "broadcast", commandId, paused, positionMs: event.positionMs },
      };
    }
    if (event.commandId < state.commandId) return { state, accepted: false, action: none };
    if (
      event.commandId === state.commandId &&
      state.authority.kind === "Claimed" &&
      event.fromDeviceId === state.localDeviceId
    )
      return { state: { ...state, authority: confirmed }, accepted: false, action: none };
    // A newer command, a lost equal-id claim race, or a heartbeat for the confirmed command.
    const localMs = event.localPositionMs ?? Arbiter.positionAt(state, event.nowMs);
    const action = Arbiter.correct(event.positionMs, localMs, state.paused, event.paused);
    return {
      state: {
        ...state,
        commandId: event.commandId,
        paused: event.paused,
        positionMs: event.positionMs,
        lastUpdateMs: event.nowMs,
        playbackRate: rateOf(action),
        authority: confirmed,
      },
      accepted: true,
      action,
    };
  },
} as const;
