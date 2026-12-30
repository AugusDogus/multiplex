/** Which part of a long grid is drawn. Places count from 0; `to` is the first one after. */
export type Range = { readonly from: number; readonly to: number };

/** How a grid is laid out now. Every row is as tall, with the gap under it. */
export type GridLayout = {
  readonly columns: number;
  readonly rowHeight: number;
  readonly gap: number;
};

/** What a grid is made of from its top to its end: rows of places, and room for those not drawn. */
export type GridPart =
  | { readonly kind: "Places"; readonly from: number; readonly to: number }
  | { readonly kind: "Room"; readonly before: number; readonly height: number };

/** How far past the window rows are drawn, so that they are there before the viewer is. */
const aheadPx = 800;

const clamp = (value: number, least: number, most: number) =>
  Math.min(most, Math.max(least, value));

const rowsOf = (total: number, { columns }: GridLayout) => Math.ceil(total / columns);

export const GridWindow = {
  /** How tall the whole grid is; the last row has no gap under it. */
  height: (total: number, layout: GridLayout) =>
    Math.max(0, rowsOf(total, layout) * layout.rowHeight - layout.gap),

  /** The places near a window of `height` whose top is `above` pixels past that of the grid. */
  near: (above: number, height: number, total: number, layout: GridLayout): Range => {
    const { columns, rowHeight } = layout;
    const rows = rowsOf(total, layout);
    const first = clamp(Math.floor((above - aheadPx) / rowHeight), 0, Math.max(0, rows - 1));
    const end = clamp(Math.ceil((above + height + aheadPx) / rowHeight), first + 1, rows);
    return { from: first * columns, to: Math.min(total, end * columns) };
  },

  /** `drawn`, and the row of `held` wherever that is, with room for all the rest. */
  parts: (
    drawn: Range,
    held: number | undefined,
    total: number,
    layout: GridLayout,
  ): readonly GridPart[] => {
    const { columns, rowHeight, gap } = layout;
    const row = held === undefined ? undefined : Math.floor(held / columns) * columns;
    const alone =
      row === undefined || row >= total || (row >= drawn.from && row < drawn.to)
        ? []
        : [{ from: row, to: Math.min(total, row + columns) }];
    const parts: GridPart[] = [];
    let at = 0;
    const leaveRoom = (to: number) => {
      const rows = Math.ceil((to - at) / columns);
      if (rows > 0) parts.push({ kind: "Room", before: to, height: rows * rowHeight - gap });
    };
    for (const range of [...alone, drawn].toSorted((a, b) => a.from - b.from)) {
      leaveRoom(range.from);
      parts.push({ kind: "Places", ...range });
      at = range.to;
    }
    leaveRoom(total);
    return parts;
  },

  /** The place that an arrow key leads to from `place`. */
  step: (place: number, key: string, columns: number, total: number): number | undefined => {
    const by = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -columns, ArrowDown: columns }[key];
    if (by === undefined) return undefined;
    const to = place + by;
    // Down from the last full row leads to the end, although nothing is straight below.
    if (
      key === "ArrowDown" &&
      to >= total &&
      Math.floor(place / columns) < Math.floor((total - 1) / columns)
    )
      return total - 1;
    return to < 0 || to >= total ? undefined : to;
  },
} as const;
