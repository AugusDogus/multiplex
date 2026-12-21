import { Skelly } from "use-skelly/react";
import { Tile } from "../components/ui";

/**
 * Animated inline spinner for button and header waiting states.
 * Layout skeletons use `use-skelly` over the real DOM structure so they never drift.
 */
export function Spinner(props: { readonly label?: string }) {
  return (
    <span className="web-spinner-wrap" role={props.label ? "status" : undefined}>
      <span className="web-spinner" aria-hidden="true" />
      {props.label ? <span className="mpx-visually-hidden">{props.label}</span> : null}
    </span>
  );
}

const placeholderRows = [
  { id: "r1", title: "Loading title placeholder", subtitle: "Secondary metadata line" },
  { id: "r2", title: "Another item title here", subtitle: "Details and runtime" },
  { id: "r3", title: "Third row placeholder", subtitle: "Status label" },
  { id: "r4", title: "Fourth row placeholder", subtitle: "Episode metadata" },
] as const;

/** Layout-measured skelly list matching `.web-list` rows. */
export function ListSkelly(props: {
  readonly name: string;
  readonly count?: number;
  readonly label: string;
}) {
  const rows = placeholderRows.slice(0, props.count ?? 3);
  return (
    <div aria-busy="true">
      <span className="mpx-visually-hidden" role="status">
        {props.label}
      </span>
      <Skelly name={props.name} loading visual="shimmer">
        <ul className="web-list" aria-hidden="true">
          {rows.map((row) => (
            <li key={row.id} className="web-list__row">
              <strong>{row.title}</strong>
              <span className="web-muted">{row.subtitle}</span>
            </li>
          ))}
        </ul>
      </Skelly>
    </div>
  );
}

const placeholderTiles = Array.from({ length: 12 }, (_, i) => ({
  id: `t${i}`,
  title: i % 2 === 0 ? "Featured Title" : "Another Title Name",
  subtitle: i % 2 === 0 ? "2024" : "S1 · E1",
}));

/** Layout-measured skelly grid matching `.web-grid` poster/still tiles. */
export function GridSkelly(props: {
  readonly name: string;
  readonly shape?: "poster" | "still" | "square" | "photo" | "channel";
  readonly label: string;
}) {
  const shape = props.shape ?? "poster";
  const tileShape =
    shape === "channel"
      ? ({ kind: "channel", badge: "TV", live: false } as const)
      : ({ kind: shape } as const);
  return (
    <div aria-busy="true">
      <span className="mpx-visually-hidden" role="status">
        {props.label}
      </span>
      <Skelly name={props.name} loading visual="shimmer">
        <ul className="web-grid" data-shape={shape} aria-hidden="true">
          {placeholderTiles.map((tile) => (
            <li key={tile.id}>
              <Tile
                shape={tileShape}
                title={tile.title}
                subtitle={tile.subtitle}
                imageUrl="data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7"
                onSelect={() => {}}
              />
            </li>
          ))}
        </ul>
      </Skelly>
    </div>
  );
}
