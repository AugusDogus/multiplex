import { type CSSProperties, useEffect, useRef, useState } from "react";

/** Countdown refresh; well under a second so the shown number never lags. */
const countdownTickMs = 250;

/** The next item card, shown in the last stretch of playback or once credits begin. */
export type UpNextPrompt = {
  readonly title: string;
  readonly detail?: string;
  /** Show the card from here (for example the credits marker) instead of only near the end. */
  readonly fromMs?: number;
  /**
   * Solo playback only: count down this many seconds once credits begin (or the media ends),
   * then play. Dismiss cancels; Watch Together never autoplays.
   */
  readonly autoplaySeconds?: number;
  readonly onPlay: () => void;
};

export const UpNext = {
  leadSeconds: 30,
  autoplaySeconds: 10,
  /** In the last `leadSeconds` of a known duration, or once `fromMs` (credits) is reached. */
  visible: (prompt: UpNextPrompt, currentSeconds: number, durationSeconds: number) =>
    Number.isFinite(durationSeconds) &&
    durationSeconds > 0 &&
    (durationSeconds - currentSeconds <= UpNext.leadSeconds ||
      (prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
  /**
   * Whether the autoplay countdown runs: only for prompts that autoplay, and only once the
   * credits marker is reached or the media has ended, so no episode is cut short. Pausing the
   * credits holds it.
   */
  countdownDue: (prompt: UpNextPrompt, currentSeconds: number, ended: boolean, paused = false) =>
    prompt.autoplaySeconds !== undefined &&
    (ended || (!paused && prompt.fromMs !== undefined && currentSeconds * 1000 >= prompt.fromMs)),
} as const;

/** Fraction of the Up Next countdown still to run, for its draining meter. */
type MeterVars = CSSProperties & Record<"--left", number>;
const meter = (fraction: number): MeterVars => ({ "--left": fraction });

/** Whether the card is up, and how many seconds are left until it plays by itself. */
export function useUpNext(
  prompt: UpNextPrompt | undefined,
  time: { readonly current: number; readonly duration: number; readonly paused: boolean },
  ended: boolean,
) {
  const [dismissed, setDismissed] = useState(false);
  const [countdown, setCountdown] = useState<number | null>(null);
  const shown =
    prompt !== undefined &&
    !dismissed &&
    (UpNext.visible(prompt, time.current, time.duration) || ended);
  const autoplaySeconds = prompt?.autoplaySeconds;
  const countingDown =
    prompt !== undefined &&
    shown &&
    autoplaySeconds !== undefined &&
    UpNext.countdownDue(prompt, time.current, ended, time.paused);
  const playNext = useRef(prompt?.onPlay);
  playNext.current = prompt?.onPlay;
  useEffect(() => {
    if (!countingDown || autoplaySeconds === undefined) {
      setCountdown(null);
      return;
    }
    const startedAt = Date.now();
    setCountdown(autoplaySeconds);
    const timer = setInterval(() => {
      const left = autoplaySeconds - Math.floor((Date.now() - startedAt) / 1000);
      if (left > 0) return setCountdown(left);
      clearInterval(timer);
      // The card stays up without a count while the next item loads, or if it cannot start.
      setCountdown(null);
      playNext.current?.();
    }, countdownTickMs);
    return () => clearInterval(timer);
  }, [countingDown, autoplaySeconds]);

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
      className="pointer-events-auto flex w-72 flex-col gap-2.5 rounded-2xl border border-white/15 bg-black/85 p-4 text-white shadow-2xl backdrop-blur-xl sm:w-80"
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
          className="flex-1 cursor-pointer rounded-lg bg-white px-3 py-2 text-xs font-semibold text-black transition-colors hover:bg-white/90"
          data-variant="primary"
          onClick={prompt.onPlay}
        >
          Play Now
        </button>
        <button
          type="button"
          className="cursor-pointer rounded-lg px-3 py-2 text-xs font-medium text-white/75 transition-colors hover:bg-white/10 hover:text-white"
          data-variant="ghost"
          onClick={props.onDismiss}
        >
          Dismiss
        </button>
      </div>
    </section>
  );
}
