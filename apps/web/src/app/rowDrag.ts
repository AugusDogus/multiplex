/** Dragging a row of a list to another place by its handle, with a mouse or a finger. */
import { type PointerEvent, useCallback, useEffect, useRef } from "react";
import { useScrollArea } from "./scrollPlace";

/** How near the top or the bottom of the page the list starts to run under the pointer. */
const edgePx = 112;
/** The fastest that it runs, right at the edge. */
const pxPerMs = 1.4;
const slideMs = 160;

/** What a browser makes of the same movement by itself: it drags a link along, or selects text. */
const ownDrags = ["dragstart", "selectstart"] as const;
const prevent = (event: Event) => event.preventDefault();

/** Where a row lies, from the top of the list, before anything was dragged. */
export type RowPlace = { readonly top: number; readonly height: number };

/** The place that the row at `from` has come to, moved down by `by` pixels. */
export function rowPlace(rows: readonly RowPlace[], from: number, by: number): number {
  const row = rows[from];
  if (row === undefined) return from;
  const top = row.top + by;
  const middle = (other: RowPlace) => other.top + other.height / 2;
  // It takes the place of whichever row it covers by half.
  if (by > 0) {
    const next = rows.findIndex((other, at) => at > from && middle(other) > top + row.height);
    return next === -1 ? rows.length - 1 : next - 1;
  }
  const before = rows.findIndex((other) => middle(other) >= top);
  return before === -1 ? from : Math.min(before, from);
}

/** How far from its old place the row at `from` lies once it is at `to`. */
function wayTo(rows: readonly RowPlace[], from: number, to: number, gap: number) {
  const passed = to > from ? rows.slice(from + 1, to + 1) : rows.slice(to, from);
  const way = passed.reduce((sum, { height }) => sum + height + gap, 0);
  return to > from ? way : -way;
}

/**
 * The rows are the children of `list`. They move on screen without being drawn again, which would
 * be slow with hundreds; `onDrop` hears where the row was let go of. Escape puts it back.
 */
export function useRowDrag(onDrop: (from: number, to: number) => void) {
  const list = useRef<HTMLOListElement>(null);
  const area = useScrollArea();
  const latest = useRef(onDrop);
  latest.current = onDrop;
  const cancel = useRef<() => void>(undefined);
  useEffect(() => () => cancel.current?.(), []);

  const grab = useCallback(
    (event: PointerEvent<HTMLElement>) => {
      const handle = event.currentTarget;
      const row = handle.closest("li");
      const rows = [...(list.current?.children ?? [])].filter((r) => r instanceof HTMLElement);
      const from = rows.findIndex((r) => r === row);
      if (event.button !== 0 || !event.isPrimary || row === null || from === -1) return;
      cancel.current?.();

      const { pointerId } = event;
      const box = area?.element() ?? null;
      const places = rows.map((r): RowPlace => ({ top: r.offsetTop, height: r.offsetHeight }));
      const [first] = places;
      const own = places[from];
      const last = places.at(-1);
      if (first === undefined || own === undefined || last === undefined) return;
      const second = places[1];
      const gap = second === undefined ? 0 : second.top - first.top - first.height;
      const pitch = own.height + gap;
      const least = first.top - own.top;
      const most = last.top + last.height - own.top - own.height;
      const startY = event.clientY;
      const startScroll = box?.scrollTop ?? 0;
      let pointerY = startY;
      let by = 0;
      let to = from;
      let frame = 0;
      let drawnAt = performance.now();

      const draw = () => {
        const moved = pointerY - startY + (box?.scrollTop ?? 0) - startScroll;
        by = Math.min(most, Math.max(least, moved));
        row.style.transform = `translateY(${by}px)`;
        const now = rowPlace(places, from, by);
        if (now === to) return;
        // Only the rows between the old place and the new one have anything to do.
        for (let at = Math.min(from, to, now); at <= Math.max(from, to, now); at += 1) {
          const other = rows[at];
          if (other === undefined || at === from) continue;
          const shift = at > from && at <= now ? -pitch : at < from && at >= now ? pitch : 0;
          other.style.transition = `transform ${slideMs}ms var(--ease-out)`;
          other.style.transform = shift === 0 ? "" : `translateY(${shift}px)`;
        }
        to = now;
      };

      /** Runs the page while the pointer is near an edge of it. */
      const run = (now: number) => {
        const elapsed = Math.min(50, now - drawnAt);
        drawnAt = now;
        if (box !== null) {
          const { top, bottom } = box.getBoundingClientRect();
          const past =
            pointerY > bottom - edgePx
              ? pointerY - (bottom - edgePx)
              : pointerY < top + edgePx
                ? pointerY - (top + edgePx)
                : 0;
          // Not before the row was moved: it may have been grabbed at the edge.
          if (past !== 0 && Math.sign(past) === Math.sign(pointerY - startY)) {
            const share = Math.max(-1, Math.min(1, past / edgePx));
            box.scrollTop += share * pxPerMs * elapsed;
            draw();
          }
        }
        frame = requestAnimationFrame(run);
      };

      const end = (isDropped: boolean) => {
        cancel.current = undefined;
        cancelAnimationFrame(frame);
        handle.removeEventListener("pointermove", move);
        handle.removeEventListener("pointerup", drop);
        handle.removeEventListener("pointercancel", giveUp);
        window.removeEventListener("keydown", escape, true);
        for (const name of ownDrags) window.removeEventListener(name, prevent, true);
        if (handle.hasPointerCapture(pointerId)) handle.releasePointerCapture(pointerId);
        for (const other of rows) {
          other.style.transition = "";
          other.style.transform = "";
        }
        row.removeAttribute("data-dragged");
        const place = isDropped ? to : from;
        const rest = by - wayTo(places, from, place, gap);
        if (place !== from) latest.current(from, place);
        if (window.matchMedia("(prefers-reduced-motion: reduce)").matches) return;
        // Once it is drawn in its new place, from where it was let go of.
        requestAnimationFrame(() =>
          row.animate([{ transform: `translateY(${rest}px)` }, { transform: "none" }], {
            duration: slideMs,
            easing: "ease-out",
          }),
        );
      };
      const giveUp = () => end(false);
      const drop = () => end(true);
      const move = (moved: globalThis.PointerEvent) => {
        if (moved.pointerId !== pointerId) return;
        pointerY = moved.clientY;
        draw();
      };
      const escape = (key: KeyboardEvent) => {
        if (key.key !== "Escape") return;
        key.preventDefault();
        key.stopPropagation();
        giveUp();
      };

      cancel.current = giveUp;
      handle.setPointerCapture(pointerId);
      row.setAttribute("data-dragged", "");
      handle.addEventListener("pointermove", move);
      handle.addEventListener("pointerup", drop);
      handle.addEventListener("pointercancel", giveUp);
      window.addEventListener("keydown", escape, true);
      for (const name of ownDrags) window.addEventListener(name, prevent, true);
      frame = requestAnimationFrame(run);
    },
    [area],
  );
  return {
    list,
    grab,
    /** Puts a row that is being dragged back, because the list has changed under it. */
    letGo: () => cancel.current?.(),
  };
}
