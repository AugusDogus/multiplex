import type { ReactNode, Ref } from "react";
import { Img } from "./Img";
import { PlayerIcon } from "./PlayerIcon";

/** Each shape maps to one Multiplex aspect token; only channels carry a badge. */
export type TileShape =
  | { readonly kind: "poster" }
  | { readonly kind: "still" }
  | { readonly kind: "square" }
  | { readonly kind: "photo" }
  | { readonly kind: "channel"; readonly badge: string; readonly live: boolean };

export type TileProps = {
  readonly shape: TileShape;
  readonly title: string;
  readonly subtitle?: string;
  readonly imageUrl?: string;
  /** Watched fraction, 0..1. Hidden when absent or zero. */
  readonly progress?: number;
  /** Fully watched: shows a checkmark badge. */
  readonly watched?: boolean;
  /** Seat dots for Watch Together rooms playing this item. */
  readonly seats?: ReactNode;
  readonly onSelect: () => void;
  readonly onFocus?: () => void;
  readonly tabIndex?: number;
  readonly index?: number;
  readonly ref?: Ref<HTMLButtonElement>;
};

export function Tile(props: TileProps) {
  const { shape, progress } = props;
  const shown = progress !== undefined && progress > 0 ? Math.min(1, progress) : undefined;
  const placeholder = (
    <span className="mpx-tile__placeholder" aria-hidden="true">
      {props.title.slice(0, 1)}
    </span>
  );
  return (
    <button
      type="button"
      className="mpx-tile"
      data-shape={shape.kind}
      data-index={props.index}
      tabIndex={props.tabIndex}
      ref={props.ref}
      onClick={props.onSelect}
      onFocus={props.onFocus}
      aria-label={[props.title, props.subtitle, props.watched === true ? "watched" : undefined]
        .filter(Boolean)
        .join(", ")}
    >
      <span className="mpx-tile__art">
        {props.imageUrl ? (
          <Img
            src={props.imageUrl}
            alt=""
            loading="lazy"
            decoding="async"
            draggable={false}
            fallback={placeholder}
          />
        ) : (
          placeholder
        )}
        {shape.kind === "channel" ? (
          <span className="mpx-tile__badge" data-live={shape.live}>
            {shape.live ? <span className="mpx-live-dot" aria-hidden="true" /> : null}
            {shape.badge}
          </span>
        ) : null}
        {props.seats ? <span className="mpx-tile__seats">{props.seats}</span> : null}
        {props.watched === true ? (
          <span className="mpx-tile__watched" aria-hidden="true">
            <PlayerIcon name="check" small />
          </span>
        ) : null}
        {shown !== undefined ? (
          <span
            className="mpx-tile__progress"
            role="progressbar"
            aria-valuemin={0}
            aria-valuemax={100}
            aria-valuenow={Math.round(shown * 100)}
            aria-label="Watched"
          >
            <span className="mpx-tile__track">
              <span style={{ inlineSize: `${shown * 100}%` }} />
            </span>
          </span>
        ) : null}
      </span>
      <span className="mpx-tile__caption" aria-hidden="true">
        <span className="mpx-tile__title">{props.title}</span>
        {props.subtitle ? <span className="mpx-tile__subtitle">{props.subtitle}</span> : null}
      </span>
    </button>
  );
}
