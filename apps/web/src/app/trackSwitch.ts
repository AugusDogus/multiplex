import { Result } from "effect";
import { TrackSelection } from "./trackSelection";

/** Whether a switch re-plans only when the streamed tracks change, or always (a new quality). */
export type Replan = "IfChanged" | "Always";

export type SwitchRequest<A, E> = {
  /** What the player actually streams now; a failed or stale switch leaves it in place. */
  readonly from: TrackSelection;
  readonly to: TrackSelection;
  readonly replan: Replan;
  /** Saves the part's stream choice on the server (`selectStreams`); absent when none is due. */
  readonly persist?: () => Promise<Result.Result<void, E>>;
  /** Plans the stream that shows `to`; runs after `persist`, which the transcoder reads. */
  readonly plan: () => Promise<Result.Result<A, E>>;
  /** Releases a plan a newer switch made stale, so its transcode session is never left running. */
  readonly discard: (stale: A) => void;
};

/**
 * - `Kept`: `to` is applied on the playing stream (client-rendered or unchanged tracks).
 * - `Replanned`: `to` is applied by attaching `planned`.
 * - `Failed`: nothing changed; `selection` is still what plays, so the same pick can be retried.
 * - `Superseded`: a newer switch started; this one's result is ignored.
 */
export type SwitchOutcome<A, E> =
  | { readonly kind: "Kept"; readonly selection: TrackSelection }
  | { readonly kind: "Replanned"; readonly selection: TrackSelection; readonly planned: A }
  | { readonly kind: "Failed"; readonly selection: TrackSelection; readonly error: E }
  | { readonly kind: "Superseded" };

/**
 * Orders audio, subtitle and quality switches with a monotonic ticket: only the newest switch
 * may apply, so a slow earlier reply never overwrites a later pick.
 */
export type TrackSwitch = {
  readonly run: <A, E>(request: SwitchRequest<A, E>) => Promise<SwitchOutcome<A, E>>;
  /** Make every switch in flight stale (the item changed or the player closed). */
  readonly supersede: () => void;
};

const superseded = { kind: "Superseded" } as const;

export const TrackSwitch = {
  make: (): TrackSwitch => {
    let ticket = 0;
    return {
      run: async (request) => {
        const mine = ++ticket;
        const stale = () => mine !== ticket;
        if (request.persist) {
          const saved = await request.persist();
          if (stale()) return superseded;
          if (Result.isFailure(saved))
            return { kind: "Failed", selection: request.from, error: saved.failure };
        }
        if (request.replan === "IfChanged" && TrackSelection.same(request.from, request.to))
          return { kind: "Kept", selection: request.to };
        const planned = await request.plan();
        if (stale()) {
          if (Result.isSuccess(planned)) request.discard(planned.success);
          return superseded;
        }
        return Result.isFailure(planned)
          ? { kind: "Failed", selection: request.from, error: planned.failure }
          : { kind: "Replanned", selection: request.to, planned: planned.success };
      },
      supersede: () => {
        ticket++;
      },
    };
  },
} as const;
