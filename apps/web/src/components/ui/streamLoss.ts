import type { Problem } from "../../client/problem";

/**
 * - `Dropped`: the server says that it has no such stream.
 * - `Refused`: it answered, and the browser hides what. Once it is there, that means `Dropped`.
 * - `CutShort`: it ended well before the title does.
 * - `Unanswered`: something did not come. The server may be gone.
 * - `Stuck`: the picture stands still, and nothing says why.
 */
type LossKind = "Dropped" | "Refused" | "CutShort" | "Unanswered" | "Stuck";

/** How a stream broke off, as the player saw it, and what the player can do about it. */
export type StreamLoss = {
  readonly kind: LossKind;
  /** Whether the player does nothing more by itself. */
  readonly isFatal: boolean;
  /** What to say if nothing helps. */
  readonly problem: Problem;
  /** Stops asking for more. What is loaded goes on playing. */
  readonly rest?: () => void;
  /** Asks for the rest of the same stream again. */
  readonly carryOn?: () => void;
  /** Has the server make the stream anew, and goes on loading behind what is there already. */
  readonly renew?: () => void;
};

/** What is done about a loss, for once nothing of the stream is left to play. */
export type Interruption = {
  /** `Waiting`: it goes on by itself. */
  readonly kind: "Waiting" | "GaveUp";
  readonly problem: Problem;
};

/** What the server says a title's length is, against a stream of it that can be cut short. */
export const StreamCut = {
  /** Whether a stream over at `endSeconds` leaves out the rest. The two always differ a little. */
  is: (endSeconds: number, lengthSeconds: number | undefined) =>
    lengthSeconds !== undefined && lengthSeconds - endSeconds > Math.max(10, lengthSeconds / 20),
} as const;
