import type { CSSProperties } from "react";
import { Img } from "./Img";
import { PlayerIcon } from "./PlayerIcon";
import { SeatDots, type SeatView } from "./Room";

type HeroAction = { readonly label: string; readonly onPress: () => void };

export type HeroProps = {
  readonly title: string;
  /** Facts under the title (episode code, year, runtime or time left), joined with middots. */
  readonly meta?: readonly string[];
  readonly synopsis?: string;
  readonly backdropUrl?: string;
  /**
   * Artwork key colour from server metadata (for example Plex UltraBlur). Data, not a
   * design token, so it may be any CSS colour; defaults to the Multiplex accent.
   */
  readonly keyColor?: string;
  /** Solid play action (Play or Resume). */
  readonly primary: HeroAction;
  /** Glass Watch Together action. */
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
        <Img className="mpx-hero__backdrop" src={props.backdropUrl} alt="" decoding="async" />
      ) : null}
      <div className="mpx-hero__wash" aria-hidden="true" />
      <div className="mpx-hero__body">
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
            <PlayerIcon name="play" small />
            {props.primary.label}
          </button>
          <button
            type="button"
            className="mpx-button"
            data-variant="glass"
            onClick={props.secondary.onPress}
          >
            <PlayerIcon name="users" small />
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
