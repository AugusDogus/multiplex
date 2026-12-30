import {
  type CSSProperties,
  type KeyboardEvent,
  type MouseEvent,
  type PointerEvent,
  useState,
} from "react";

/** Keyboard step sizes for the player sliders. */
const SliderStep = { seekSeconds: 5, volume: 0.05 } as const;

const clamp = (value: number, min: number, max: number) => Math.min(max, Math.max(min, value));

/** `h:mm:ss` or `m:ss`; non-finite durations (live, unloaded) read as `0:00`. */
export function clock(seconds: number) {
  if (!Number.isFinite(seconds)) return "0:00";
  const s = Math.max(0, Math.floor(seconds));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const ss = String(s % 60).padStart(2, "0");
  return h > 0 ? `${h}:${String(m).padStart(2, "0")}:${ss}` : `${m}:${ss}`;
}

const widthPct = (fraction: number): CSSProperties => ({
  width: `${clamp(fraction, 0, 1) * 100}%`,
});
const leftPct = (fraction: number): CSSProperties => ({
  left: `${clamp(fraction, 0, 1) * 100}%`,
});

/** The phone player lies on its side, so there a track runs down the screen instead of across. */
function fractionAt(
  track: HTMLElement,
  at: { readonly clientX: number; readonly clientY: number },
) {
  const { left, top, width, height } = track.getBoundingClientRect();
  const [offset, length] = height > width ? [at.clientY - top, height] : [at.clientX - left, width];
  return length > 0 ? clamp(offset / length, 0, 1) : 0;
}

/**
 * Pointer-captured drag on a pill track: `onMove` while the pointer is down, `onEnd` on release.
 * Capture keeps the drag alive when the pointer leaves the track, without document listeners.
 */
function dragHandlers(
  enabled: boolean,
  onMove: (fraction: number) => void,
  onEnd: (fraction: number) => void,
) {
  const end = (event: PointerEvent<HTMLDivElement>) => {
    const track = event.currentTarget;
    if (!track.hasPointerCapture(event.pointerId)) return;
    track.releasePointerCapture(event.pointerId);
    onEnd(fractionAt(track, event));
  };
  return {
    // A press must not leave the focus here, where the arrow keys would then move this slider.
    onMouseDown: (event: MouseEvent<HTMLDivElement>) => event.preventDefault(),
    onPointerDown: (event: PointerEvent<HTMLDivElement>) => {
      if (!enabled || event.button !== 0) return;
      const track = event.currentTarget;
      track.setPointerCapture(event.pointerId);
      onMove(fractionAt(track, event));
    },
    onPointerMove: (event: PointerEvent<HTMLDivElement>) => {
      if (event.currentTarget.hasPointerCapture(event.pointerId))
        onMove(fractionAt(event.currentTarget, event));
    },
    onPointerUp: end,
    onPointerCancel: end,
  };
}

export type SeekBarProps = {
  /** Shown position in seconds (the scrub preview while dragging). */
  readonly current: number;
  readonly duration: number;
  /** The stream is still on its way, so the bar shows a place but does not go to another. */
  readonly isOpening?: boolean;
  /** End of the buffered range around the playhead, in seconds. */
  readonly buffered: number;
  /** Drag preview; the media element is not touched until `onCommit`. */
  readonly onScrub: (seconds: number) => void;
  readonly onCommit: (seconds: number) => void;
};

/** v1 cinema progress row: elapsed, pill track (buffered under played, hover time), duration. */
export function SeekBar(props: SeekBarProps) {
  const { current, duration } = props;
  const isKnown = Number.isFinite(duration) && duration > 0;
  const ready = isKnown && props.isOpening !== true;
  const [dragging, setDragging] = useState(false);
  const [hover, setHover] = useState<number | null>(null);
  const toSeconds = (fraction: number) => fraction * duration;
  const drag = dragHandlers(
    ready,
    (fraction) => {
      setDragging(true);
      props.onScrub(toSeconds(fraction));
    },
    (fraction) => {
      setDragging(false);
      props.onCommit(toSeconds(fraction));
    },
  );

  function onKeyDown(event: KeyboardEvent<HTMLDivElement>) {
    if (!ready) return;
    const next = (() => {
      switch (event.key) {
        case "ArrowLeft":
        case "ArrowDown":
          return current - SliderStep.seekSeconds;
        case "ArrowRight":
        case "ArrowUp":
          return current + SliderStep.seekSeconds;
        case "Home":
          return 0;
        case "End":
          return duration;
        default:
          return undefined;
      }
    })();
    if (next === undefined) return;
    event.preventDefault();
    props.onCommit(clamp(next, 0, duration));
  }

  return (
    <div className="grid grid-cols-[auto_1fr_auto] items-center gap-3">
      <span className="min-w-12 text-right font-mono text-sm text-current/90 tabular-nums select-none">
        {clock(current)}
      </span>
      <div
        className="group relative flex h-5 cursor-pointer touch-none items-center focus-visible:outline-none aria-disabled:cursor-default aria-disabled:opacity-50"
        role="slider"
        tabIndex={ready ? 0 : -1}
        aria-label="Seek"
        aria-valuemin={0}
        aria-valuemax={ready ? Math.floor(duration) : 0}
        aria-valuenow={ready ? Math.floor(clamp(current, 0, duration)) : 0}
        aria-valuetext={`${clock(current)} of ${clock(duration)}`}
        aria-disabled={!ready}
        data-dragging={dragging}
        onKeyDown={onKeyDown}
        {...drag}
        onPointerMove={(event) => {
          drag.onPointerMove(event);
          if (ready && event.pointerType !== "touch")
            setHover(fractionAt(event.currentTarget, event));
        }}
        onPointerLeave={() => setHover(null)}
      >
        <div className="relative h-2 w-full overflow-hidden rounded-full bg-current/20 transition-[height] duration-150 group-hover:h-3 group-focus-visible:ring-2 group-focus-visible:ring-current/80 group-data-[dragging=true]:h-3">
          <span
            className="absolute inset-y-0 left-0 rounded-full bg-current/25"
            data-layer="buffered"
            style={widthPct(ready ? props.buffered / duration : 0)}
          />
          <span
            className="absolute inset-y-0 left-0 rounded-full bg-current"
            data-layer="played"
            style={widthPct(isKnown ? current / duration : 0)}
          />
        </div>
        {hover !== null && !dragging ? (
          <span
            className="pointer-events-none absolute -top-7 -translate-x-1/2 rounded-md bg-black/85 px-2 py-0.5 font-mono text-[11px] whitespace-nowrap text-white tabular-nums shadow-md"
            style={leftPct(hover)}
            aria-hidden="true"
          >
            {clock(toSeconds(hover))}
          </span>
        ) : null}
      </div>
      <span className="min-w-12 text-left font-mono text-sm text-current/90 tabular-nums select-none">
        {clock(duration)}
      </span>
    </div>
  );
}

export type VolumeSliderProps = {
  /** 0 to 1. */
  readonly level: number;
  readonly muted: boolean;
  readonly onChange: (level: number) => void;
};

/** Draggable pill volume slider; reads 0 while muted so the fill matches what you hear. */
export function VolumeSlider(props: VolumeSliderProps) {
  const heard = props.muted ? 0 : props.level;
  const drag = dragHandlers(true, props.onChange, props.onChange);

  function onKeyDown(event: KeyboardEvent<HTMLDivElement>) {
    const next = (() => {
      switch (event.key) {
        case "ArrowLeft":
        case "ArrowDown":
          return heard - SliderStep.volume;
        case "ArrowRight":
        case "ArrowUp":
          return heard + SliderStep.volume;
        case "Home":
          return 0;
        case "End":
          return 1;
        default:
          return undefined;
      }
    })();
    if (next === undefined) return;
    event.preventDefault();
    props.onChange(clamp(next, 0, 1));
  }

  const percent = Math.round(heard * 100);
  return (
    <div
      className="group pointer-coarse:hidden relative hidden h-5 w-24 cursor-pointer touch-none items-center focus-visible:outline-none sm:flex"
      role="slider"
      tabIndex={0}
      aria-label="Volume"
      aria-valuemin={0}
      aria-valuemax={100}
      aria-valuenow={percent}
      aria-valuetext={`${percent}%`}
      onKeyDown={onKeyDown}
      {...drag}
    >
      <div className="relative h-1 w-full overflow-hidden rounded-full bg-current/25 group-focus-visible:ring-2 group-focus-visible:ring-current/80">
        <span
          className="absolute inset-y-0 left-0 rounded-full bg-current"
          data-layer="played"
          style={widthPct(heard)}
        />
      </div>
    </div>
  );
}
