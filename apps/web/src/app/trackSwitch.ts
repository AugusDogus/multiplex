import { Result } from "effect";
import { TrackSelection } from "./trackSelection";

/** Whether a switch re-plans only when the streamed tracks change, or always (a new quality). */
export type Replan = "IfChanged" | "Always";

/**
 * The server-side stream choice of a switch: both write the part's streams (`selectStreams`).
 * Each write saves a complete audio and subtitle pair, so whichever write lands last leaves the
 * server on exactly the tracks of one pick, never a mix of two.
 */
type Persist<E> = {
  /** Saves the streams of `to`. */
  readonly save: () => Promise<Result.Result<void, E>>;
  /**
   * Saves the streams of `from` again: after `save` landed but the re-plan failed, or after `save`
   * failed while the server still holds an earlier superseded pick.
   */
  readonly restore: () => Promise<Result.Result<void, E>>;
};

export type SwitchRequest<A, E> = {
  /** What the player actually streams now; a failed or stale switch leaves it in place. */
  readonly from: TrackSelection;
  readonly to: TrackSelection;
  readonly replan: Replan;
  /** Saves the part's stream choice on the server (`selectStreams`); absent when the part has none. */
  readonly persist?: Persist<E>;
  /** Plans the stream that shows `to`; runs after `persist`, which the transcoder reads. */
  readonly plan: () => Promise<Result.Result<A, E>>;
  /** Releases a plan a newer switch made stale, so its transcode session is never left running. */
  readonly discard: (stale: A) => void;
};

/**
 * - `Kept`: `to` is applied on the playing stream (client-rendered or unchanged tracks).
 * - `Replanned`: `to` is applied by attaching `planned`.
 * - `Failed`: nothing changed; `selection` is still what plays, so the same pick can be retried.
 *   `restoreError` is set when restoring `from` on the server failed, so it still holds another pick.
 * - `Superseded`: a newer switch started; this one's result is ignored.
 */
type SwitchOutcome<A, E> =
  | { readonly kind: "Kept"; readonly selection: TrackSelection }
  | { readonly kind: "Replanned"; readonly selection: TrackSelection; readonly planned: A }
  | {
      readonly kind: "Failed";
      readonly selection: TrackSelection;
      readonly error: E;
      readonly restoreError?: E;
    }
  | { readonly kind: "Superseded" };

/**
 * Orders audio, subtitle and quality switches with a monotonic ticket: only the newest switch
 * may apply, so a slow earlier reply never overwrites a later pick. Server writes run one at a
 * time in pick order, and a write whose switch is already stale is skipped, so the server's
 * saved streams always end on the newest pick. A plan never starts while an earlier write is in
 * flight, so a quality change cannot race a track write the transcoder reads.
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
    let writes: Promise<unknown> = Promise.resolve();
    /**
     * The server holds streams no applied switch shows: a save landed for a pick a newer one
     * superseded, or a restore failed. Updated as each write settles, in server order.
     */
    let serverDrifted = false;
    /**
     * Runs `write` once every earlier write settles, so the server never sees overlapping
     * `selectStreams` requests. Must be called synchronously in ticket order.
     */
    const serialize = <T>(write: () => Promise<T>): Promise<T> => {
      const done = writes.then(write);
      writes = done.then(
        () => undefined,
        () => undefined,
      );
      return done;
    };
    /**
     * Saves `from` again so the server holds what plays. Queued when called, so any newer pick's
     * write still lands after it.
     */
    const restore = <E>(persist: Persist<E>) =>
      serialize(async () => {
        const result = await persist.restore();
        serverDrifted = Result.isFailure(result);
        return result;
      });
    return {
      run: async (request) => {
        const mine = ++ticket;
        const stale = () => mine !== ticket;
        const { persist } = request;
        // Queued even without a write, so planning waits for every earlier write to land. A newer
        // pick queued behind this one will write its own streams: skip this write.
        const saved = await serialize(async () => {
          if (stale() || !persist) return undefined;
          const result = await persist.save();
          // A save that lands for a stale pick leaves the server on streams Web never applies.
          if (Result.isSuccess(result)) serverDrifted = stale();
          return result;
        });
        if (stale()) return superseded;
        if (saved !== undefined && Result.isFailure(saved)) {
          const failed = { kind: "Failed", selection: request.from, error: saved.failure } as const;
          // This save never landed, but an earlier superseded one did: put back what plays.
          if (!persist || !serverDrifted) return failed;
          const restored = await restore(persist);
          if (stale()) return superseded;
          return Result.isFailure(restored)
            ? { ...failed, restoreError: restored.failure }
            : failed;
        }
        if (request.replan === "IfChanged" && TrackSelection.same(request.from, request.to))
          return { kind: "Kept", selection: request.to };
        const planned = await request.plan();
        if (stale()) {
          if (Result.isSuccess(planned)) request.discard(planned.success);
          return superseded;
        }
        if (Result.isSuccess(planned))
          return { kind: "Replanned", selection: request.to, planned: planned.success };
        const failed = { kind: "Failed", selection: request.from, error: planned.failure } as const;
        if (!persist) return failed;
        // The server saved `to` but `from` keeps playing: save `from` again so a later transcode
        // renders what plays.
        const restored = await restore(persist);
        if (stale()) return superseded;
        return Result.isFailure(restored) ? { ...failed, restoreError: restored.failure } : failed;
      },
      supersede: () => {
        ticket++;
      },
    };
  },
} as const;
