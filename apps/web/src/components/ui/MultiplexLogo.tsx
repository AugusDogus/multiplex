/** Path of the Multiplex looped-square `⌘` mark in a 24x24 viewBox. */
export const multiplexLogoPath =
  "M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3";

export type MultiplexLogoProps = {
  /** Accessible name; omit when adjacent text already names the brand. */
  readonly label?: string;
  readonly className?: string;
};

/** The Multiplex `⌘` logo, stroked in `currentColor` and sized `1em` by default. */
export function MultiplexLogo(props: MultiplexLogoProps) {
  const a11y = props.label
    ? { role: "img", "aria-label": props.label }
    : { "aria-hidden": true as const };
  return (
    <svg
      className={props.className ?? "mpx-logo"}
      xmlns="http://www.w3.org/2000/svg"
      viewBox="0 0 24 24"
      fill="none"
      stroke="currentColor"
      strokeWidth={2}
      strokeLinecap="round"
      strokeLinejoin="round"
      {...a11y}
    >
      <path d={multiplexLogoPath} />
    </svg>
  );
}
