import type { CSSProperties } from "react";
import { SeatDots, type SeatView } from "./Room";

export type HeroAction = { readonly label: string; readonly onPress: () => void };

export type HeroProps = {
  readonly title: string;
  readonly overline?: string;
  readonly meta?: readonly string[];
  readonly synopsis?: string;
  readonly backdropUrl?: string;
  /**
   * Artwork key colour from server metadata (for example Plex UltraBlur). Data, not a
   * design token, so it may be any CSS colour; defaults to the Multiplex accent.
   */
  readonly keyColor?: string;
  readonly primary: HeroAction;
  readonly secondary: HeroAction;
  /** Active Watch Together seats for this title. */
  readonly seats?: readonly SeatView[];
};

export function Hero(props: HeroProps) {
  const style: (CSSProperties & { "--hero-key": string }) | undefined = props.keyColor
    ? { "--hero-key": props.keyColor }
    : undefined;
  return (
    <section className="mpx-hero" style={style} aria-label={props.title}>
      {props.backdropUrl ? (
        <img className="mpx-hero__backdrop" src={props.backdropUrl} alt="" decoding="async" />
      ) : null}
      <div className="mpx-hero__wash" aria-hidden="true" />
      <div className="mpx-hero__body">
        {props.overline ? <p className="mpx-hero__overline">{props.overline}</p> : null}
        <h1 className="mpx-hero__title">{props.title}</h1>
        {props.meta && props.meta.length > 0 ? (
          <p className="mpx-hero__meta">{props.meta.join(" · ")}</p>
        ) : null}
        {props.synopsis ? <p className="mpx-hero__synopsis">{props.synopsis}</p> : null}
        <div className="mpx-hero__actions">
          <button
            type="button"
            className="mpx-button"
            data-variant="primary"
            onClick={props.primary.onPress}
          >
            {props.primary.label}
          </button>
          <button
            type="button"
            className="mpx-button"
            data-variant="secondary"
            onClick={props.secondary.onPress}
          >
            {props.secondary.label}
          </button>
        </div>
        {props.seats && props.seats.length > 0 ? (
          <div className="mpx-hero__seats">
            <SeatDots seats={props.seats} />
            <span>{props.seats.length} watching together</span>
          </div>
        ) : null}
      </div>
    </section>
  );
}
