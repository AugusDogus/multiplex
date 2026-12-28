/** Following a Watch Together room: its commands move the player. */
import { type RefObject, useEffect, useRef } from "react";
import { Arbiter, type ArbiterAction } from "../../client/syncplay/arbiter";

/** How close to its end a video counts as finished. */
const endSlackSeconds = 0.5;

/** A directive from the room: where playback should be and how to get there. */
export type SyncCommand = {
  readonly seq: number;
  /** When the room said so. A player that loads first carries it out later, and the room plays on. */
  readonly atMs: number;
  readonly paused: boolean;
  readonly action: ArbiterAction;
};

/** Carries out each new command, and answers with a way to carry out the last one again. */
export function useRoomCommand(
  media: RefObject<HTMLMediaElement | null>,
  command: SyncCommand | undefined,
  /** The command started playback, or the browser refused to. */
  onPlayed: (isBlocked: boolean) => void,
) {
  const appliedSeq = useRef<number | undefined>(undefined);
  const nudgeReset = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  useEffect(() => () => clearTimeout(nudgeReset.current), []);
  const apply = (target: SyncCommand | undefined) => {
    const el = media.current;
    // Before metadata loads, seeks and play() are lost; onLoadedMetadata re-applies.
    if (!el || !target || el.readyState < HTMLMediaElement.HAVE_METADATA) return;
    const { action } = target;
    const sinceMs = target.paused ? 0 : Math.max(0, Date.now() - target.atMs);
    const seekTo = action.kind === "hard_seek" ? (action.positionMs + sinceMs) / 1000 : undefined;
    // The room's clock runs on past the end. Playing an ended video would start it over.
    const beforeEnd = seekTo !== undefined && seekTo < el.duration - endSlackSeconds;
    if (el.ended && !target.paused && !beforeEnd) return;
    // A reload (track or quality change) re-runs this on new metadata; never replay an old seek.
    if (seekTo !== undefined && appliedSeq.current !== target.seq) el.currentTime = seekTo;
    appliedSeq.current = target.seq;
    clearTimeout(nudgeReset.current);
    el.playbackRate = action.kind === "soft_nudge" ? action.rate : 1;
    // A nudge closes its drift in bounded time; then return to 1.0x rather than overshooting.
    if (action.kind === "soft_nudge")
      nudgeReset.current = setTimeout(() => {
        el.playbackRate = 1;
      }, Arbiter.nudgeDurationMs(action));
    if (target.paused && !el.paused) el.pause();
    if (!target.paused && el.paused)
      el.play().then(
        () => onPlayed(false),
        () => onPlayed(true),
      );
  };
  useEffect(() => apply(command), [command]);

  return () => apply(command);
}
