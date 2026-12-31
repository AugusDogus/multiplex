import { type CSSProperties, useEffect, useRef, useState } from "react";
import { Spinner } from "./spinner";

/** The next item card, shown in the last stretch of playback or once credits begin. */
export type UpNextPrompt = {
  readonly title: string;
  readonly detail?: string;
  /** Offer it from here (for example the credits marker) instead of only near the end. */
  readonly fromMs?: number;
  /** Count down over this many seconds before the end, then play. Dismiss cancels. */
  readonly autoplaySeconds?: number;
  /** A room has played out, which a player that is still loading has not. */
  readonly isOver?: boolean;
  /** It is on its way, which can take a moment in a room. */
  readonly isOpening?: boolean;
  /** `Asked` by a press, or `Due` because this one ended. */
  readonly onPlay: (why: "Asked" | "Due") => void;
  /** Hears whether the card is up, so that the viewer may be taken along. */
  readonly onOffered?: (isOffered: boolean) => void;
};

export const UpNext = {
  /** Without a marker the card covers no more than the countdown. */
  leadSeconds: 5,
  autoplaySeconds: 5,
  /** In the last `leadSeconds` of a known duration, or once `fromMs` (credits) is reached. */
  visible: (prompt: UpNextPrompt, currentSeconds: number, durationSeconds: number) =>
    Number.isFinite(durationSeconds) &&
    durationSeconds > 0 &&
    (durationSeconds - currentSeconds <= UpNext.leadSeconds ||
      (prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
  /**
   * Seconds to say until it plays by itself: only in the last ones, since a film can go on during
   * and after its credits, and not while paused there.
   */
  countdown: (
    prompt: UpNextPrompt,
    time: { readonly current: number; readonly duration: number; readonly paused: boolean },
  ): number | null => {
    const left = time.duration - time.current;
    return prompt.autoplaySeconds !== undefined &&
      !time.paused &&
      left > 0 &&
      left <= prompt.autoplaySeconds
      ? Math.ceil(left)
      : null;
  },
} as const;

/** Fraction of the Up Next countdown still to run, for its draining meter. */
type MeterVars = CSSProperties & Record<"--left", number>;
const meter = (fraction: number): MeterVars => ({ "--left": fraction });

/** Whether the card is up, and how many seconds are left until it plays by itself. */
export function useUpNext(
  prompt: UpNextPrompt | undefined,
  time: { readonly current: number; readonly duration: number; readonly paused: boolean },
  hasEnded: boolean,
) {
  const ended = hasEnded || prompt?.isOver === true;
  const [dismissed, setDismissed] = useState(false);
  const shown =
    prompt !== undefined &&
    !dismissed &&
    (UpNext.visible(prompt, time.current, time.duration) || ended);
  /** The last picture has gone by. The card stays up while the next item loads. */
  const isDue = ended && shown && prompt.autoplaySeconds !== undefined;
  const playNext = useRef(prompt?.onPlay);
  playNext.current = prompt?.onPlay;
  useEffect(() => {
    if (isDue) playNext.current?.("Due");
  }, [isDue]);
  const offered = useRef(prompt?.onOffered);
  offered.current = prompt?.onOffered;
  useEffect(() => offered.current?.(shown), [shown]);
  const countdown = shown && !ended && !prompt.isOpening ? UpNext.countdown(prompt, time) : null;

  return { shown: shown ? prompt : undefined, countdown, dismiss: () => setDismissed(true) };
}

export function UpNextCard(props: {
  readonly prompt: UpNextPrompt;
  readonly countdown: number | null;
  readonly onDismiss: () => void;
}) {
  const { prompt, countdown } = props;
  const { autoplaySeconds } = prompt;
  return (
    <section
      className="pointer-events-auto flex w-72 max-w-full flex-col gap-2.5 rounded-2xl border border-white/15 bg-black/85 p-4 text-white shadow-2xl backdrop-blur-xl sm:w-80"
      aria-label="Up next"
    >
      <p className="text-[11px] font-semibold tracking-wider text-white/60 uppercase">Up Next</p>
      <p className="text-base leading-tight font-semibold">{prompt.title}</p>
      {prompt.detail ? <p className="text-xs text-white/70">{prompt.detail}</p> : null}
      {countdown !== null && autoplaySeconds !== undefined ? (
        <p
          className="flex flex-col gap-1.5 text-xs text-white/80 tabular-nums"
          role="timer"
          aria-live="polite"
        >
          <span>Playing in {countdown}s</span>
          <span
            className="relative block h-1 w-full overflow-hidden rounded-full bg-white/20"
            aria-hidden="true"
            style={meter(countdown / autoplaySeconds)}
          >
            <span
              className="block h-full rounded-full bg-white transition-[width] duration-300"
              style={{
                width: `${Math.max(0, Math.min(1, countdown / autoplaySeconds)) * 100}%`,
              }}
            />
          </span>
        </p>
      ) : null}
      <div className="flex items-center gap-2 pt-1">
        <button
          type="button"
          className="flex flex-1 cursor-pointer items-center justify-center rounded-lg bg-white px-3 py-2 text-xs font-semibold text-black transition-colors hover:bg-white/90 disabled:cursor-default"
          data-variant="primary"
          disabled={prompt.isOpening === true}
          onClick={() => prompt.onPlay("Asked")}
        >
          {prompt.isOpening ? (
            <Spinner className="size-4" aria-label="Opening the next episode" />
          ) : (
            "Play Now"
          )}
        </button>
        {prompt.isOpening ? null : (
          <button
            type="button"
            className="cursor-pointer rounded-lg px-3 py-2 text-xs font-medium text-white/75 transition-colors hover:bg-white/10 hover:text-white"
            data-variant="ghost"
            onClick={props.onDismiss}
          >
            Dismiss
          </button>
        )}
      </div>
    </section>
  );
}
