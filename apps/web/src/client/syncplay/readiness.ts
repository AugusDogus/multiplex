import { Result } from "effect";
import type { SyncPlayError } from "../errors";

/** A media element's buffer, read at one moment. */
export type BufferSnapshot = {
  /** `HTMLMediaElement.readyState`: 0 (nothing) through 4 (`HAVE_ENOUGH_DATA`). */
  readonly readyState: number;
  readonly currentTime: number;
  /** Seconds; `NaN` before metadata and `Infinity` for live streams. */
  readonly duration: number;
  /** End of the buffered range holding `currentTime`, or 0 when nothing there is buffered. */
  readonly bufferedEnd: number;
};

/** Interruptions the element signalled since it last made progress. */
export type MediaActivity = {
  readonly waiting: boolean;
  readonly stalled: boolean;
  readonly seeking: boolean;
};

/** `HTMLMediaElement` ready states, named here so this module needs no DOM. */
const haveFutureData = 3;
const haveEnoughData = 4;

/**
 * Whether this player can play smoothly now: what SyncPlay `Set.ready` reports. It is never a
 * choice the viewer makes; Plex clients derive it from the connection and the buffer.
 */
export const BufferReadiness = {
  /** Buffered seconds ahead of the playhead that count as enough at `HAVE_FUTURE_DATA`. */
  aheadSeconds: 10,
  /** A buffer reaching this close to the end holds everything left to play. */
  endSlackSeconds: 2,
  /** A freshly loading element: nothing buffered, so it waits. */
  loading: { waiting: true, stalled: false, seeking: false } satisfies MediaActivity,
  /**
   * Where a media element is, or `undefined` while it loads: the room moves on meanwhile, and a
   * correction for that would start the loading over, once a second and for good on a server that
   * needs longer.
   */
  measuredPositionMs: (
    el: Pick<HTMLMediaElement, "seeking" | "readyState" | "ended" | "currentTime">,
  ) =>
    el.seeking || (el.readyState < haveFutureData && !el.ended) ? undefined : el.currentTime * 1000,
  of: (snapshot: BufferSnapshot, activity: MediaActivity): boolean => {
    if (activity.waiting || activity.stalled || activity.seeking) return false;
    if (snapshot.readyState >= haveEnoughData) return true;
    if (snapshot.readyState < haveFutureData) return false;
    const ahead = snapshot.bufferedEnd - snapshot.currentTime;
    const toEnd = snapshot.duration - snapshot.bufferedEnd;
    return (
      ahead >= BufferReadiness.aheadSeconds ||
      (Number.isFinite(snapshot.duration) &&
        snapshot.bufferedEnd > 0 &&
        toEnd <= BufferReadiness.endSlackSeconds)
    );
  },
} as const;

export type ReadyPublisher = {
  /** The player's newest readiness; sent when it differs from what the room last heard. */
  readonly report: (ready: boolean) => void;
  /** A new link (joined or reconnected) has heard nothing yet: send the current readiness. */
  readonly relink: () => void;
};

export const ReadyPublisher = {
  /**
   * Publishes buffer readiness as `Set.ready`, once per change and only over an open link. A
   * failed send is forgotten, so the next report or `relink` retries it.
   */
  make: (link: {
    readonly isOpen: () => boolean;
    readonly send: (ready: boolean) => Promise<Result.Result<void, SyncPlayError>>;
    readonly onError: (error: SyncPlayError) => void;
  }): ReadyPublisher => {
    let latest: boolean | undefined;
    let sent: boolean | undefined;
    const flush = () => {
      if (latest === undefined || latest === sent || !link.isOpen()) return;
      const value = latest;
      sent = value;
      void link.send(value).then((result) => {
        if (Result.isSuccess(result)) return;
        if (sent === value) sent = undefined;
        link.onError(result.failure);
      });
    };
    return {
      report: (ready) => {
        latest = ready;
        flush();
      },
      relink: () => {
        sent = undefined;
        flush();
      },
    };
  },
} as const;
