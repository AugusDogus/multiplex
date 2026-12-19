import { Result } from "effect";
import { StreamPair, TrackSelection } from "./trackSelection";

/** Whether a switch re-plans only when the streamed tracks change, or always (a new quality). */
export type Replan = "IfChanged" | "Always";

/**
 * Saves an audio and subtitle pair on the part (`selectStreams`). Each write names both axes, so
 * whichever write lands last leaves the server on exactly one pair, never a mix of two.
 */
type Persist<E> = (streams: StreamPair) => Promise<Result.Result<void, E>>;

export type SwitchRequest<A, E> = {
  /** What the player actually streams now; a failed or stale switch leaves it in place. */
  readonly from: TrackSelection;
  readonly to: TrackSelection;
  readonly replan: Replan;
  /** Saves the part's stream pair on the server; absent when the part has none. */
  readonly persist?: Persist<E>;
  /** Plans the stream that shows `to`; runs after `persist`, which the transcoder reads. */
  readonly plan: () => Promise<Result.Result<A, E>>;
  /** Releases a plan a newer switch made stale, so its transcode session is never left running. */
  readonly discard: (stale: A) => void;
};

type Failed<E> = {
  readonly kind: "Failed";
  readonly selection: TrackSelection;
  readonly error: E;
  readonly restoreError?: E;
};

/**
 * - `Kept`: `to` is applied on the playing stream (client-rendered or unchanged tracks).
 * - `Replanned`: `to` is applied by attaching `planned`.
 * - `Failed`: nothing changed; `selection` is still what plays, so the same pick can be retried.
 *   `restoreError` is set when putting the pair of `selection` back on the server failed, so it
 *   still holds another pair; the next switch puts it back before planning.
 * - `Superseded`: a newer switch started; this one's result is ignored.
 */
type SwitchOutcome<A, E> =
  | { readonly kind: "Kept"; readonly selection: TrackSelection }
  | { readonly kind: "Replanned"; readonly selection: TrackSelection; readonly planned: A }
  | Failed<E>
  | { readonly kind: "Superseded" };

/**
 * Orders audio, subtitle and quality switches with a monotonic ticket: only the newest switch
 * may apply, so a slow earlier reply never overwrites a later pick. Server writes run one at a
 * time in pick order, and a write whose switch is already stale is skipped. A plan never starts
 * while an earlier write is in flight, so a quality change cannot race a track write the
 * transcoder reads.
 *
 * The switcher tracks the pair the server holds for the current item (`persisted`): every write
 * that lands is recorded, even one a newer pick superseded. A switch writes its pair only when
 * the server holds another, so a quality change (`to` is what plays) first puts back what plays
 * when the server drifted, and plans nothing if that write fails. A failed switch puts back the
 * pair that plays whenever the server holds another one.
 */
export type TrackSwitch = {
  readonly run: <A, E>(request: SwitchRequest<A, E>) => Promise<SwitchOutcome<A, E>>;
  /** Make every switch in flight stale (the player closed). */
  readonly supersede: () => void;
  /**
   * Start a new item: make every switch in flight stale and forget the old part's pair, so a
   * late write for the old item never triggers a restore on the new one.
   */
  readonly reset: () => void;
  /**
   * The pair the last landed write left on the server for this item; null before any lands, when
   * the part still holds what it loaded with (what plays).
   */
  readonly persisted: () => StreamPair | null;
};

const superseded = { kind: "Superseded" } as const;

export const TrackSwitch = {
  make: (): TrackSwitch => {
    let ticket = 0;
    /** Advances with each item, so a write for an earlier item never updates `persisted`. */
    let session = 0;
    let persisted: StreamPair | null = null;
    let writes: Promise<unknown> = Promise.resolve();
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
    const supersede = () => {
      ticket++;
    };
    return {
      run: async <A, E>(request: SwitchRequest<A, E>): Promise<SwitchOutcome<A, E>> => {
        const mine = ++ticket;
        const item = session;
        const stale = () => mine !== ticket;
        const { persist } = request;
        const from = TrackSelection.streams(request.from);
        const to = TrackSelection.streams(request.to);
        /** Whether the server holds `streams`; read only inside the write queue, where it is settled. */
        const holds = (streams: StreamPair) => StreamPair.same(persisted ?? from, streams);
        /** Writes `streams`, recording a landed write while the item is still current. */
        const write = async (save: Persist<E>, streams: StreamPair) => {
          const result = await save(streams);
          if (Result.isSuccess(result) && item === session) persisted = streams;
          return result;
        };
        /**
         * `from` keeps playing: put its pair back if the server holds another one (this switch's
         * save, an earlier superseded save, or a failed restore). Queued when called, so any newer
         * pick's write lands after it; skipped once a newer switch makes this one stale, since
         * that switch reconciles the server itself.
         */
        const restore = async (failed: Failed<E>): Promise<SwitchOutcome<A, E>> => {
          if (!persist || holds(from)) return failed;
          const restored = await serialize(async () =>
            stale() ? undefined : write(persist, from),
          );
          if (stale() || restored === undefined) return superseded;
          return Result.isFailure(restored)
            ? { ...failed, restoreError: restored.failure }
            : failed;
        };
        // Queued even without a write, so planning waits for every earlier write to land. A newer
        // pick queued behind this one writes its own pair: skip this write.
        const saved = await serialize(async () =>
          stale() || !persist || holds(to) ? undefined : write(persist, to),
        );
        if (stale()) return superseded;
        if (saved !== undefined && Result.isFailure(saved)) {
          const failed = { kind: "Failed", selection: request.from, error: saved.failure } as const;
          // The failed write was the pair that plays (a quality change reconciling the server):
          // repeating it at once would fail the same way.
          return StreamPair.same(to, from) ? failed : restore(failed);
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
        // The server may hold `to` while `from` keeps playing: put `from` back so a later
        // transcode renders what plays.
        return restore({ kind: "Failed", selection: request.from, error: planned.failure });
      },
      supersede,
      reset: () => {
        supersede();
        session++;
        persisted = null;
      },
      persisted: () => persisted,
    };
  },
} as const;
