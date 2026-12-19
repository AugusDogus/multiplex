import { type CSSProperties, type KeyboardEvent, type PointerEvent, useState } from "react";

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

type Vars<K extends string> = CSSProperties & Record<`--${K}`, number>;
const fill = (fraction: number): Vars<"fill"> => ({ "--fill": clamp(fraction, 0, 1) });
const at = (fraction: number): Vars<"at"> => ({ "--at": clamp(fraction, 0, 1) });

function fractionAt(track: HTMLElement, clientX: number) {
  const rect = track.getBoundingClientRect();
  return rect.width > 0 ? clamp((clientX - rect.left) / rect.width, 0, 1) : 0;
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
    onEnd(fractionAt(track, event.clientX));
  };
  return {
    onPointerDown: (event: PointerEvent<HTMLDivElement>) => {
      if (!enabled || event.button !== 0) return;
      event.preventDefault();
      const track = event.currentTarget;
      track.setPointerCapture(event.pointerId);
      track.focus();
      onMove(fractionAt(track, event.clientX));
    },
    onPointerMove: (event: PointerEvent<HTMLDivElement>) => {
      if (event.currentTarget.hasPointerCapture(event.pointerId))
        onMove(fractionAt(event.currentTarget, event.clientX));
    },
    onPointerUp: end,
    onPointerCancel: end,
  };
}

export type SeekBarProps = {
  /** Shown position in seconds (the scrub preview while dragging). */
  readonly current: number;
  readonly duration: number;
  /** End of the buffered range around the playhead, in seconds. */
  readonly buffered: number;
  /** Drag preview; the media element is not touched until `onCommit`. */
  readonly onScrub: (seconds: number) => void;
  readonly onCommit: (seconds: number) => void;
};

/** v1 cinema progress row: elapsed, pill track (buffered under played, hover time), duration. */
export function SeekBar(props: SeekBarProps) {
  const { current, duration } = props;
  const ready = Number.isFinite(duration) && duration > 0;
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
    <div className="mpx-transport__progress">
      <span className="mpx-transport__time" data-align="end">
        {clock(current)}
      </span>
      <div
        className="mpx-scrubber"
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
            setHover(fractionAt(event.currentTarget, event.clientX));
        }}
        onPointerLeave={() => setHover(null)}
      >
        <span
          className="mpx-pill__fill"
          data-layer="buffered"
          style={fill(ready ? props.buffered / duration : 0)}
        />
        <span
          className="mpx-pill__fill"
          data-layer="played"
          style={fill(ready ? current / duration : 0)}
        />
        {hover !== null && !dragging ? (
          <span className="mpx-scrubber__tooltip" style={at(hover)} aria-hidden="true">
            {clock(toSeconds(hover))}
          </span>
        ) : null}
      </div>
      <span className="mpx-transport__time">{clock(duration)}</span>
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
      className="mpx-volume"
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
      <span className="mpx-pill__fill" data-layer="played" style={fill(heard)} />
    </div>
  );
}
