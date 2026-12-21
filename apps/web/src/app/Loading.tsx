/**
 * Animated loading indicators and shape-matched skeletons. Never render bare floating
 * "Loading..." text on screen: pair visual indicators with visually hidden status labels.
 */

export function Spinner(props: { readonly label?: string }) {
  return (
    <span className="web-spinner-wrap" role={props.label ? "status" : undefined}>
      <span className="web-spinner" aria-hidden="true" />
      {props.label ? <span className="mpx-visually-hidden">{props.label}</span> : null}
    </span>
  );
}

export function SkeletonRows(props: { readonly count?: number; readonly label: string }) {
  const rows = Array.from({ length: props.count ?? 3 }, (_, i) => i);
  return (
    <div className="web-skeleton-list" aria-busy="true">
      <span className="mpx-visually-hidden" role="status">
        {props.label}
      </span>
      {rows.map((i) => (
        <div key={i} className="web-skeleton-list__row" aria-hidden="true">
          <span className="web-skeleton__line" />
          <span className="web-skeleton__line" data-size="short" />
        </div>
      ))}
    </div>
  );
}

export function SkeletonGrid(props: { readonly count?: number; readonly label: string }) {
  const tiles = Array.from({ length: props.count ?? 8 }, (_, i) => i);
  return (
    <div className="web-skeleton-grid" aria-busy="true">
      <span className="mpx-visually-hidden" role="status">
        {props.label}
      </span>
      {tiles.map((i) => (
        <span key={i} className="web-skeleton__tile" aria-hidden="true" />
      ))}
    </div>
  );
}
