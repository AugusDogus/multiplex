import { type RefObject, useLayoutEffect, useState, useSyncExternalStore } from "react";

/** At least this many, or a skeleton looks like a page with little in it. */
const leastRows = 4;

const onResize = (changed: () => void) => {
  window.addEventListener("resize", changed);
  return () => window.removeEventListener("resize", changed);
};

/**
 * How many children a skeleton needs so that its last row is cut off by the bottom of the window.
 * They all have the size of the first, which the stylesheet decides, as it does the columns.
 */
export function useCellsToFill(list: RefObject<HTMLElement | null>, least = leastRows): number {
  const width = useSyncExternalStore(
    onResize,
    () => window.innerWidth,
    () => 0,
  );
  const height = useSyncExternalStore(
    onResize,
    () => window.innerHeight,
    () => 0,
  );
  const [cells, setCells] = useState(3 * least);
  useLayoutEffect(() => {
    const cell = list.current?.firstElementChild;
    if (!list.current || !cell) return;
    const style = window.getComputedStyle(list.current);
    const columns = Math.max(1, style.gridTemplateColumns.split(" ").length);
    const row = cell.getBoundingClientRect().height + (Number.parseFloat(style.rowGap) || 0);
    if (row > 0) setCells(columns * Math.max(least, Math.ceil(height / row)));
  }, [list, least, width, height]);
  return cells;
}
