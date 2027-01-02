/** Rows that stay where the viewer sees them, whatever an answer brings meanwhile. */
import { useRef } from "react";

/** How long after a press what is gone counts as what the viewer took out. */
const pressedMs = 10_000;

/**
 * `now`, with the rows of `shown` that the viewer `sees` at their places. What is new goes under
 * them, and everything stands in its own order the next time. A row that is gone stays as it was,
 * unless the viewer has just taken it out: nothing under it moves by itself.
 */
export function settled<A extends { readonly id: string }>(
  shown: readonly A[],
  now: readonly A[],
  sees: number,
  takesOut: boolean,
): readonly A[] {
  const latest = new Map(now.map((row) => [row.id, row]));
  const kept = shown.slice(0, sees).flatMap((row) => latest.get(row.id) ?? (takesOut ? [] : [row]));
  const ids = new Set(kept.map(({ id }) => id));
  return [...kept, ...now.filter(({ id }) => !ids.has(id))];
}

/** How many of the rows in `list` begin above the bottom of the window. */
function seenIn(list: HTMLElement | null): number {
  if (list === null) return 0;
  const tops = [...list.children].map((row) => row.getBoundingClientRect().top);
  return tops.findLastIndex((top) => top < window.innerHeight) + 1;
}

/** The rows of a page as they are drawn while it `isShown`. Each draws one element in `list`. */
export function useSettledRows<A extends { readonly id: string }>(
  now: readonly A[],
  isShown: boolean,
) {
  const list = useRef<HTMLDivElement>(null);
  const shown = useRef<readonly A[]>([]);
  const pressedAt = useRef(-Infinity);
  const isSame =
    shown.current.length === now.length && shown.current.every((row, at) => row.id === now[at]?.id);
  const rows =
    isSame || shown.current.length === 0 || !isShown || document.visibilityState === "hidden"
      ? now
      : settled(
          shown.current,
          now,
          seenIn(list.current),
          performance.now() - pressedAt.current < pressedMs,
        );
  shown.current = rows;
  return {
    rows,
    list,
    /** The viewer pressed something in a row, or in a menu that was opened from it. */
    onPress: () => {
      pressedAt.current = performance.now();
    },
  };
}
