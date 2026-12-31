/**
 * A room in which nobody has a picture. Its clock runs on all the same, so that everybody would miss
 * what it passes. The rule is `standstill` in `spec/conformance/README.md`.
 */
import { Arbiter, type ArbiterState } from "./arbiter";

/** Shorter than this, everybody is only loading after a jump. */
const standsMs = 5_000;
/** Between two looks at the room, a difference of this much means that somebody moved it. */
const movedMs = 2_000;

export type Standstill =
  | { readonly kind: "Someone" }
  | {
      readonly kind: "Nobody";
      readonly sinceMs: number;
      /** Where the room was when the last one lost the picture. */
      readonly positionMs: number;
      /** The room as it was seen last. */
      readonly seen: { readonly atMs: number; readonly positionMs: number };
    };

const someone: Standstill = { kind: "Someone" };

export const Standstill = {
  standsMs,
  movedMs,
  someone,

  /**
   * After anything that was heard of the room. A seat counts as without a picture only when it said
   * so: Plex's own apps say that they are ready once, and never take it back.
   */
  next: (
    current: Standstill,
    seats: Iterable<boolean | null>,
    state: ArbiterState,
    nowMs: number,
  ): Standstill => {
    const all = [...seats];
    const isNobody = all.length > 0 && all.every((isReady) => isReady === false);
    // A paused room waits by itself.
    if (!isNobody || state.paused) return someone;
    const positionMs = Arbiter.positionAt(state, nowMs);
    const seen = { atMs: nowMs, positionMs };
    if (current.kind === "Nobody") {
      const passedMs = nowMs - current.seen.atMs;
      if (Math.abs(positionMs - current.seen.positionMs - passedMs) <= movedMs)
        return { ...current, seen };
    }
    return { kind: "Nobody", sinceMs: nowMs, positionMs, seen };
  },

  /**
   * Where a client takes the room back to when its own server was gone and its picture is there
   * again; nothing when somebody may have watched on, and it joins them where the room is.
   */
  goesBackTo: (current: Standstill, nowMs: number): number | undefined =>
    current.kind === "Nobody" && nowMs - current.sinceMs >= standsMs
      ? current.positionMs
      : undefined,
} as const;
